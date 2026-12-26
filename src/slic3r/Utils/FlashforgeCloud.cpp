#include "FlashforgeCloud.hpp"
#include "FlashNetwork.h"

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Utils.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include <wx/thread.h>

#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <boost/uuid/detail/md5.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <thread>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = boost::filesystem;

namespace Slic3r {

struct FlashforgeCloud::Api
{
#define FF_FN(name) decltype(&fnet_##name) name = nullptr;
    FF_FN(initlize) FF_FN(uninitlize) FF_FN(getVersion) FF_FN(setUserAgent)
    FF_FN(getTokenByPassword) FF_FN(refreshToken) FF_FN(freeToken) FF_FN(signOut)
    FF_FN(getUserProfile) FF_FN(freeUserProfile) FF_FN(bindAccountRelp) FF_FN(freeBindAccountRelpResult)
    FF_FN(getWanDevList) FF_FN(freeWanDevList) FF_FN(getWanDevProductDetail) FF_FN(freeDevProduct) FF_FN(freeDevDetail)
    FF_FN(wanDevSendGcodeClound) FF_FN(freeCloundGcodeData) FF_FN(wanDevAddCloundJob) FF_FN(freeAddCloudJobResults)
    FF_FN(getMqttConfig) FF_FN(freeMqttConfig) FF_FN(createConnection) FF_FN(freeConnection) FF_FN(connectionStop)
    FF_FN(connectionSend) FF_FN(connectionSendMulti) FF_FN(connectionSubscribe) FF_FN(freeWriteMultiResult)
    FF_FN(freeSyncLoginInfo) FF_FN(freeSyncBindInfo) FF_FN(freeSyncOnlineInfo) FF_FN(allocString) FF_FN(freeString)
#undef FF_FN
};

// AppConfig may only be saved on the main thread
static void persist(const std::vector<std::pair<std::string, std::string>> &kv)
{
    auto apply = [kv]() {
        AppConfig *app = GUI::wxGetApp().app_config;
        if (app == nullptr) return;
        for (const auto &p : kv) app->set(p.first, p.second);
        app->save();
    };
    if (wxThread::IsMain()) apply();
    else if (wxTheApp) wxTheApp->CallAfter(apply);
}

// Values Flash Studio uses for the Windows desktop client
static const long long FF_APP_ID  = 31;
static const long long FF_PLAT_ID = 14;
static const int       FF_TIMEOUT = 15000;

FlashforgeCloud &FlashforgeCloud::inst()
{
    static FlashforgeCloud s;
    return s;
}

// ---------------------------------------------------------------------------------------------
// finding and loading Flash Studio's FlashNetwork library
// ---------------------------------------------------------------------------------------------
static std::vector<fs::path> flash_studio_roots()
{
    std::vector<fs::path> roots;
    AppConfig *app = GUI::wxGetApp().app_config;
    if (app && !app->get("fusion_flashstudio_dir").empty())
        roots.emplace_back(app->get("fusion_flashstudio_dir"));
    for (const char *env : {"ProgramW6432", "ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"}) {
        if (const char *v = std::getenv(env)) {
            roots.emplace_back(fs::path(v) / "Flashforge");
            roots.emplace_back(fs::path(v) / "Programs" / "Flashforge");
            roots.emplace_back(fs::path(v) / "Flash Studio Desktop");
            roots.emplace_back(fs::path(v) / "Orca-Flashforge");
            roots.emplace_back(fs::path(v) / "Flash Studio");
            roots.emplace_back(fs::path(v) / "FlashStudio");
        }
    }
    roots.emplace_back("C:/Program Files/Flashforge");
    return roots;
}

static bool find_flashnetwork(fs::path &dll, fs::path &dat)
{
    boost::system::error_code ec;
    for (const fs::path &root : flash_studio_roots()) {
        if (!fs::is_directory(root, ec))
            continue;
        // the library sits next to the slicer's exe; look a few folders deep
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            if (it.depth() > 3) { it.disable_recursion_pending(); continue; }
            if (!fs::is_regular_file(it->path(), ec)) continue;
            if (boost::iequals(it->path().filename().string(), "FlashNetwork.dll")) {
                fs::path folder = it->path().parent_path();
                fs::path d      = folder / "resources" / "data" / "FLASHNETWORK7.DAT";
                if (!fs::exists(d, ec)) {
                    // older layouts keep the data file under another name
                    fs::path data_dir = folder / "resources" / "data";
                    if (fs::is_directory(data_dir, ec))
                        for (fs::directory_iterator f(data_dir, ec), e; !ec && f != e; f.increment(ec))
                            if (boost::istarts_with(f->path().filename().string(), "FLASHNETWORK") && boost::iends_with(f->path().string(), ".DAT")) {
                                d = f->path();
                                break;
                            }
                }
                dll = it->path();
                dat = d;
                return true;
            }
        }
    }
    return false;
}

static void *load_symbol(void *lib, const char *name)
{
#ifdef _WIN32
    return (void *) ::GetProcAddress((HMODULE) lib, name);
#else
    return ::dlsym(lib, name);
#endif
}

bool FlashforgeCloud::ensure_loaded(std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return load_locked(err);
}

bool FlashforgeCloud::load_locked(std::string &err)
{
    if (m_loaded) return true;
    // a library that was found but didn't work stays failed; "not found" is searched again (the folder may have been set since)
    if (m_load_tried && m_lib != nullptr) { err = m_load_error; return false; }
    m_load_tried = true;
#ifndef _WIN32
    m_load_error = "Flashforge cloud is only available on Windows in this build.";
    err = m_load_error;
    return false;
#else
    fs::path dll, dat;
    if (!find_flashnetwork(dll, dat)) {
        m_load_error = "Flash Studio isn't installed (or isn't in the usual folder). Flashforge cloud uses the network "
                       "library that comes with Flash Studio: install Flash Studio from flashforge.com, or pick its folder in the Fusion tab.";
        err = m_load_error;
        return false;
    }
    // LOAD_WITH_ALTERED_SEARCH_PATH: the library's own dependencies are found in Flash Studio's folder
    HMODULE h = ::LoadLibraryExW(dll.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (h == nullptr) {
        m_load_error = "Couldn't load " + dll.string() + " (Windows error " + std::to_string(::GetLastError()) + ").";
        err = m_load_error;
        return false;
    }
    m_lib = (void *) h;
    api   = new Api();
    bool missing = false;
#define FF_LOAD(name) api->name = (decltype(api->name)) load_symbol(m_lib, "fnet_" #name); if (!api->name) { missing = true; BOOST_LOG_TRIVIAL(error) << "FlashNetwork: missing fnet_" #name; }
    FF_LOAD(initlize) FF_LOAD(uninitlize) FF_LOAD(getVersion) FF_LOAD(setUserAgent)
    FF_LOAD(getTokenByPassword) FF_LOAD(refreshToken) FF_LOAD(freeToken) FF_LOAD(signOut)
    FF_LOAD(getUserProfile) FF_LOAD(freeUserProfile) FF_LOAD(bindAccountRelp) FF_LOAD(freeBindAccountRelpResult)
    FF_LOAD(getWanDevList) FF_LOAD(freeWanDevList) FF_LOAD(getWanDevProductDetail) FF_LOAD(freeDevProduct) FF_LOAD(freeDevDetail)
    FF_LOAD(wanDevSendGcodeClound) FF_LOAD(freeCloundGcodeData) FF_LOAD(wanDevAddCloundJob) FF_LOAD(freeAddCloudJobResults)
    FF_LOAD(getMqttConfig) FF_LOAD(freeMqttConfig) FF_LOAD(createConnection) FF_LOAD(freeConnection) FF_LOAD(connectionStop)
    FF_LOAD(connectionSend) FF_LOAD(connectionSendMulti) FF_LOAD(connectionSubscribe) FF_LOAD(freeWriteMultiResult)
    FF_LOAD(freeSyncLoginInfo) FF_LOAD(freeSyncBindInfo) FF_LOAD(freeSyncOnlineInfo) FF_LOAD(allocString) FF_LOAD(freeString)
#undef FF_LOAD
    if (missing) {
        m_load_error = "This Flash Studio version's network library is different from the one Fusion knows. Update Flash Studio, or tell me its version.";
        err = m_load_error;
        return false;
    }
    m_version = api->getVersion ? std::string(api->getVersion()) : "";
    if (!boost::starts_with(m_version, "3.")) {
        m_load_error = "Flash Studio's network library is version " + m_version + "; Fusion supports version 3.";
        err = m_load_error;
        return false;
    }
    std::string log_dir = (fs::path(data_dir()) / "FlashNetwork").string();
    boost::system::error_code dir_ec;
    fs::create_directories(log_dir, dir_ec);
    fnet_log_settings_t log;
    log.fileDir     = log_dir.c_str();
    log.expireHours = 72;
    log.level       = FNET_LOG_LEVEL_INFO;
    std::string dat_s = dat.string();
    int rc = api->initlize(dat_s.c_str(), &log);
    if (rc != FNET_OK) {
        m_load_error = "Flash Studio's network library didn't start (code " + std::to_string(rc) + ").";
        err = m_load_error;
        return false;
    }
    api->setUserAgent("Solar3D-Fusion/1.0 (PC; Windows)");
    m_lib_path = dll.string();
    m_loaded   = true;
    BOOST_LOG_TRIVIAL(info) << "FlashNetwork " << m_version << " loaded from " << m_lib_path;
    return true;
#endif
}

// ---------------------------------------------------------------------------------------------
// account
// ---------------------------------------------------------------------------------------------
std::string FlashforgeCloud::message_for(int code, const char *server_msg) const
{
    if (server_msg && *server_msg) return server_msg;
    switch (code) {
    case FNET_UNAUTHORIZED:       return "Your Flashforge sign-in has expired. Sign in again.";
    case FNET_INVALID_VALIDATION: return "Wrong email or password.";
    case FNET_DIVICE_IS_BUSY:     return "The printer is busy.";
    case FNET_CONN_SEND_ERROR:    return "Couldn't reach the printer through the Flashforge cloud.";
    default:                      return "Flashforge cloud error " + std::to_string(code) + ".";
    }
}

static std::string new_client_id()
{
    std::string id = boost::uuids::to_string(boost::uuids::random_generator()());
    id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
    return "pc_" + id;
}

bool FlashforgeCloud::sign_in(const std::string &email, const std::string &password, std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!load_locked(err)) return false;
    fnet_token_data_t *token = nullptr;
    char *msg = nullptr;
    int rc = api->getTokenByPassword(email.c_str(), password.c_str(), "en", &token, &msg, FF_TIMEOUT);
    if (rc != FNET_OK || token == nullptr) {
        err = message_for(rc, msg);
        if (msg) api->freeString(msg);
        if (token) api->freeToken(token);
        return false;
    }
    if (msg) api->freeString(msg);
    m_access  = token->accessToken ? token->accessToken : "";
    m_refresh = token->refreshToken ? token->refreshToken : "";
    api->freeToken(token);
    m_email = email;
    if (!after_token_locked(err)) {
        m_access.clear();
        return false;
    }
    save_tokens_locked();
    return true;
}

void FlashforgeCloud::load_saved_session()
{
    // main thread only (reads Fusion's settings). Uses its own small lock, so it never waits for an upload.
    if (!wxThread::IsMain()) return;
    std::lock_guard<std::mutex> lock(m_saved_mutex);
    if (m_session_loaded) return;
    m_session_loaded = true;
    if (AppConfig *app = GUI::wxGetApp().app_config) {
        m_saved_refresh = app->get("fusion_ff_refresh");
        m_saved_email   = app->get("fusion_ff_email");
    }
}

bool FlashforgeCloud::signed_in() const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return !m_access.empty();
}

std::string FlashforgeCloud::account_name() const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_nick.empty() ? m_email : m_nick;
}

bool FlashforgeCloud::restore_session(std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (signed_in()) return true;
    load_saved_session();
    {
        std::lock_guard<std::mutex> saved(m_saved_mutex);
        if (m_refresh.empty()) m_refresh = m_saved_refresh;
        if (m_email.empty()) m_email = m_saved_email;
    }
    if (m_refresh.empty()) { err = "Not signed in to Flashforge."; return false; }
    if (!load_locked(err)) return false;
    if (!refresh_locked(err)) return false;
    if (!after_token_locked(err)) { m_access.clear(); return false; }
    save_tokens_locked();
    return true;
}

bool FlashforgeCloud::refresh_locked(std::string &err)
{
    fnet_token_data_t *token = nullptr;
    char *msg = nullptr;
    int rc = api->refreshToken(m_refresh.c_str(), "en", &token, &msg, FF_TIMEOUT);
    if (rc != FNET_OK || token == nullptr) {
        err = message_for(rc == FNET_OK ? FNET_UNAUTHORIZED : rc, msg);
        if (msg) api->freeString(msg);
        if (token) api->freeToken(token);
        return false;
    }
    if (msg) api->freeString(msg);
    m_access = token->accessToken ? token->accessToken : "";
    if (token->refreshToken && *token->refreshToken) m_refresh = token->refreshToken;
    api->freeToken(token);
    return true;
}

void FlashforgeCloud::save_tokens_locked()
{
    {
        std::lock_guard<std::mutex> saved(m_saved_mutex);
        m_saved_refresh  = m_refresh;
        m_saved_email    = m_email;
        m_session_loaded = true;
    }
    persist({{"fusion_ff_refresh", m_refresh}, {"fusion_ff_email", m_email}});
}

bool FlashforgeCloud::after_token_locked(std::string &err)
{
    if (m_client_id.empty()) m_client_id = new_client_id();
    fnet_user_profile_t *profile = nullptr;
    int rc = api->getUserProfile(m_access.c_str(), &profile, FF_TIMEOUT);
    if (rc != FNET_OK || profile == nullptr) { err = message_for(rc, nullptr); return false; }
    m_uid  = profile->uid ? profile->uid : "";
    m_nick = profile->nickname ? profile->nickname : "";
    if (profile->email && *profile->email) m_email = profile->email;
    api->freeUserProfile(profile);
    // Flash Studio registers the client with the account before using the printers
    fnet_bind_account_relp_result_t *bind = nullptr;
    rc = api->bindAccountRelp(m_client_id.c_str(), m_access.c_str(), m_email.c_str(), &bind, FF_TIMEOUT);
    if (bind) api->freeBindAccountRelpResult(bind);
    if (rc != FNET_OK) BOOST_LOG_TRIVIAL(warning) << "FlashNetwork: bindAccountRelp returned " << rc;
    fnet_mqtt_config_t *mqtt = nullptr;
    rc = api->getMqttConfig(m_client_id.c_str(), m_access.c_str(), &mqtt, FF_TIMEOUT);
    if (rc == FNET_OK && mqtt) {
        m_user_topic = mqtt->userTopic ? mqtt->userTopic : "";
        m_common_topics.clear();
        for (int i = 0; i < mqtt->commonTopicCnt; ++i)
            if (mqtt->commonTopics && mqtt->commonTopics[i]) m_common_topics.emplace_back(mqtt->commonTopics[i]);
        api->freeMqttConfig(mqtt);
    } else {
        BOOST_LOG_TRIVIAL(warning) << "FlashNetwork: getMqttConfig returned " << rc;
    }
    return true;
}

void FlashforgeCloud::sign_out()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_loaded && api) {
        if (m_conn) { api->connectionStop(m_conn); api->freeConnection(m_conn); m_conn = nullptr; }
        if (!m_access.empty()) api->signOut(m_access.c_str(), 5000);
    }
    m_access.clear(); m_refresh.clear(); m_uid.clear(); m_nick.clear();
    m_devices.clear();
    m_job_ids.clear();
    {
        std::lock_guard<std::mutex> saved(m_saved_mutex);
        m_saved_refresh.clear();
        m_session_loaded = true;
    }
    persist({{"fusion_ff_refresh", ""}});
}

// ---------------------------------------------------------------------------------------------
// printers
// ---------------------------------------------------------------------------------------------
bool FlashforgeCloud::list_devices(std::vector<Device> &out, std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    out.clear();
    if (!signed_in() && !restore_session(err)) return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        fnet_wan_dev_info_t *infos = nullptr;
        int cnt = 0;
        int rc = api->getWanDevList(m_client_id.c_str(), m_access.c_str(), FF_APP_ID, FF_PLAT_ID, &infos, &cnt, FF_TIMEOUT);
        if (rc == FNET_UNAUTHORIZED && attempt == 0 && refresh_locked(err)) continue;
        if (rc != FNET_OK) { err = message_for(rc, nullptr); return false; }
        m_devices.clear();
        for (int i = 0; i < cnt; ++i) {
            Device d;
            auto s = [](const char *p) { return std::string(p ? p : ""); };
            d.id = s(infos[i].devId); d.name = s(infos[i].name); d.model = s(infos[i].model);
            d.status = s(infos[i].status); d.serial = s(infos[i].serialNumber); d.topic = s(infos[i].devTopic);
            m_devices[d.id] = d;
            out.push_back(d);
        }
        api->freeWanDevList(infos, cnt);
        return true;
    }
    return false;
}

bool FlashforgeCloud::device_by_id_locked(const std::string &dev_id, Device &out, std::string &err)
{
    auto it = m_devices.find(dev_id);
    if (it == m_devices.end()) {
        std::vector<Device> all;
        if (!list_devices(all, err)) return false;
        it = m_devices.find(dev_id);
        if (it == m_devices.end()) { err = "That printer isn't on your Flashforge account any more."; return false; }
    }
    out = it->second;
    return true;
}

static std::string jstr(const char *s)
{
    std::string in = s ? s : "", o = "\"";
    for (char c : in) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if ((unsigned char) c >= 0x20) o += c;
    }
    return o + "\"";
}

static std::string jnum(double v)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.3f", v);
    return buf;
}

bool FlashforgeCloud::device_detail_json(const std::string &dev_id, std::string &json, std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!signed_in() && !restore_session(err)) return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        fnet_dev_product_t *product = nullptr;
        fnet_dev_detail_t  *d       = nullptr;
        int rc = api->getWanDevProductDetail(m_client_id.c_str(), m_access.c_str(), dev_id.c_str(), &product, &d, FF_TIMEOUT);
        if (rc == FNET_UNAUTHORIZED && attempt == 0 && refresh_locked(err)) continue;
        if (rc != FNET_OK || d == nullptr) {
            err = message_for(rc, nullptr);
            if (product) api->freeDevProduct(product);
            if (d) api->freeDevDetail(d);
            return false;
        }
        std::string slots = "[";
        for (int i = 0; d->matlStationInfo.slotInfos && i < d->matlStationInfo.slotCnt; ++i) {
            const auto &s = d->matlStationInfo.slotInfos[i];
            if (slots.size() > 1) slots += ",";
            slots += "{\"slotId\":" + std::to_string(s.slotId) + ",\"hasFilament\":" + (s.hasFilament ? "true" : "false") +
                     ",\"materialName\":" + jstr(s.materialName) + ",\"materialColor\":" + jstr(s.materialColor) + "}";
        }
        slots += "]";
        json = std::string("{\"code\":0,\"detail\":{") +
               "\"name\":" + jstr(d->name) + ",\"status\":" + jstr(d->status) + ",\"model\":\"\"" +
               ",\"firmwareVersion\":" + jstr(d->firmwareVersion) + ",\"ipAddr\":" + jstr(d->ipAddr) +
               ",\"printFileName\":" + jstr(d->printFileName) + ",\"printFileThumbUrl\":" + jstr(d->printFileThumbUrl) +
               ",\"printProgress\":" + jnum(d->printProgress) + ",\"printLayer\":" + std::to_string(d->printLayer) +
               ",\"targetPrintLayer\":" + std::to_string(d->targetPrintLayer) + ",\"estimatedTime\":" + jnum(d->estimatedTime) +
               ",\"printDuration\":" + jnum(d->printDuration) + ",\"currentPrintSpeed\":" + jnum(d->currentPrintSpeed) +
               ",\"rightTemp\":" + jnum(d->rightTemp) + ",\"rightTargetTemp\":" + jnum(d->rightTargetTemp) +
               ",\"platTemp\":" + jnum(d->platTemp) + ",\"platTargetTemp\":" + jnum(d->platTargetTemp) +
               ",\"chamberTemp\":" + jnum(d->chamberTemp) + ",\"lightStatus\":" + jstr(d->lightStatus) +
               ",\"cameraStreamUrl\":" + jstr(d->cameraStreamUrl) + ",\"rightFilamentType\":" + jstr(d->rightFilamentType) +
               ",\"hasMatlStation\":" + (d->hasMatlStation ? "true" : "false") +
               ",\"matlStationInfo\":{\"currentSlot\":" + std::to_string(d->matlStationInfo.currentSlot) +
               ",\"slotCnt\":" + std::to_string(d->matlStationInfo.slotCnt) + ",\"slotInfos\":" + slots + "}" +
               ",\"cloud\":true}}";
        m_job_ids[dev_id] = d->jobId ? d->jobId : "";
        if (product) api->freeDevProduct(product);
        api->freeDevDetail(d);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// the live connection (MQTT, inside the library): needed to start cloud prints and for controls
// ---------------------------------------------------------------------------------------------
static void ff_status_cb(fnet_conn_status_t status, void *data)
{
    static_cast<FlashforgeCloud *>(data)->on_conn_status(status == FNET_CONN_STATUS_CONNECTED ? 0 : 1);
}

static int ff_update_cb(const char **client_id, void *data)
{
    auto *self = static_cast<FlashforgeCloud *>(data);
    if (!self->api || !self->api->getMqttConfig) return 1;
    fnet_mqtt_config_t *mqtt = nullptr;
    std::string id = self->client_id(), tok = self->access_token();
    if (self->api->getMqttConfig(id.c_str(), tok.c_str(), &mqtt, FF_TIMEOUT) != FNET_OK) return 1;
    if (mqtt) self->api->freeMqttConfig(mqtt);
    *client_id = self->api->allocString(id.c_str(), (int) id.size());
    return *client_id ? 0 : 1;
}

static void ff_read_cb(fnet_conn_read_data_t *rd, void *data)
{
    auto *self = static_cast<FlashforgeCloud *>(data);
    if (!rd || !self->api) return;
    // nothing is kept from these pushes (status is read on demand); free what the library handed over
    switch (rd->type) {
    case FNET_CONN_READ_SYS_NOTIFY:
    case FNET_CONN_READ_DEVICE_KEEP_ALIVE: if (rd->data) self->api->freeString((const char *) rd->data); break;
    case FNET_CONN_READ_SYNC_LOGIN: if (rd->data) self->api->freeSyncLoginInfo((const fnet_sync_login_info_t *) rd->data); break;
    case FNET_CONN_READ_SYNC_BIND_DEVICE:
    case FNET_CONN_READ_SYNC_UNBIND_DEVICE: if (rd->data) self->api->freeSyncBindInfo((const fnet_sync_bind_info_t *) rd->data); break;
    case FNET_CONN_READ_SYNC_ONLINE:
    case FNET_CONN_READ_SYNC_OFFLINE: if (rd->data) self->api->freeSyncOnlineInfo((const fnet_sync_online_info_t *) rd->data); break;
    case FNET_CONN_READ_DEVICE_DETAIL: if (rd->data) self->api->freeDevDetail((const fnet_dev_detail_t *) rd->data); break;
    default: break;
    }
    if (rd->topic) self->api->freeString(rd->topic);
}

bool FlashforgeCloud::ensure_connection_locked(std::string &err)
{
    if (m_conn && m_conn_status == 0) return true;
    if (!m_conn) {
        fnet_conn_settings_t s;
        s.clientId           = m_client_id.c_str();
        s.statusCallback     = ff_status_cb;
        s.statusCallbackData = this;
        s.updateCallback     = ff_update_cb;
        s.updateCallbackData = this;
        s.readCallback       = ff_read_cb;
        s.readCallbackData   = this;
        int rc = api->createConnection(&m_conn, &s);
        if (rc != FNET_OK || !m_conn) { m_conn = nullptr; err = message_for(rc, nullptr); return false; }
        std::vector<const char *> topics;
        if (!m_user_topic.empty()) topics.push_back(m_user_topic.c_str());
        for (const auto &t : m_common_topics) topics.push_back(t.c_str());
        if (!topics.empty()) {
            fnet_conn_subscribe_data_t sub;
            sub.topics   = topics.data();
            sub.topicCnt = (int) topics.size();
            api->connectionSubscribe(m_conn, &sub);
        }
        if (!m_user_topic.empty()) {
            fnet_conn_write_data_t w;
            w.type  = FNET_CONN_WRITE_SYNC_LOGIN;
            w.data  = m_client_id.c_str();
            w.topic = m_user_topic.c_str();
            w.qos   = 1;
            api->connectionSend(m_conn, &w);
        }
    }
    // the library connects in the background; give it a few seconds
    for (int i = 0; i < 50 && m_conn_status != 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    if (m_conn_status != 0) { err = "Couldn't connect to the Flashforge cloud. Check your internet connection."; return false; }
    return true;
}

bool FlashforgeCloud::job_control(const std::string &dev_id, const std::string &action, std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!signed_in() && !restore_session(err)) return false;
    Device d;
    if (!device_by_id_locked(dev_id, d, err)) return false;
    std::string status_json; // refreshes the current job id
    if (!device_detail_json(dev_id, status_json, err)) return false;
    const std::string job_id = m_job_ids[dev_id];
    if (!ensure_connection_locked(err)) return false;
    fnet_job_ctrl_t ctrl;
    ctrl.jobId  = job_id.c_str();
    ctrl.action = action.c_str();
    fnet_conn_write_data_t w;
    w.type  = FNET_CONN_WRITE_JOB_CTRL;
    w.data  = &ctrl;
    w.topic = d.topic.c_str();
    w.qos   = 1;
    int rc = api->connectionSend(m_conn, &w);
    if (rc != FNET_OK) { err = message_for(rc, nullptr); return false; }
    return true;
}

bool FlashforgeCloud::light(const std::string &dev_id, bool on, std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!signed_in() && !restore_session(err)) return false;
    Device d;
    if (!device_by_id_locked(dev_id, d, err) || !ensure_connection_locked(err)) return false;
    fnet_light_ctrl_t ctrl;
    ctrl.lightStatus = on ? "open" : "close";
    fnet_conn_write_data_t w;
    w.type  = FNET_CONN_WRITE_LIGHT_CTRL;
    w.data  = &ctrl;
    w.topic = d.topic.c_str();
    w.qos   = 1;
    int rc = api->connectionSend(m_conn, &w);
    if (rc != FNET_OK) { err = message_for(rc, nullptr); return false; }
    return true;
}

bool FlashforgeCloud::state_control(const std::string &dev_id, const std::string &action, std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!signed_in() && !restore_session(err)) return false;
    Device d;
    if (!device_by_id_locked(dev_id, d, err) || !ensure_connection_locked(err)) return false;
    fnet_state_ctrl_t ctrl;
    ctrl.action = action.c_str();
    fnet_conn_write_data_t w;
    w.type  = FNET_CONN_WRITE_STATE_CTRL;
    w.data  = &ctrl;
    w.topic = d.topic.c_str();
    w.qos   = 1;
    int rc = api->connectionSend(m_conn, &w);
    if (rc != FNET_OK) { err = message_for(rc, nullptr); return false; }
    return true;
}

// ---------------------------------------------------------------------------------------------
// printing over the cloud
// ---------------------------------------------------------------------------------------------
static std::string file_md5(const std::string &path)
{
    boost::nowide::ifstream f(path, std::ios::binary);
    if (!f) return "";
    boost::uuids::detail::md5 h;
    std::vector<char> buf(1 << 16);
    while (f) {
        f.read(buf.data(), (std::streamsize) buf.size());
        if (f.gcount() > 0) h.process_bytes(buf.data(), (size_t) f.gcount());
    }
    boost::uuids::detail::md5::digest_type dg;
    h.get_digest(dg);
    std::string out;
    char hex[3];
    using elem = std::remove_extent_t<boost::uuids::detail::md5::digest_type>;
    if constexpr (sizeof(elem) == 1) {
        const unsigned char *b = reinterpret_cast<const unsigned char *>(&dg);
        for (size_t i = 0; i < 16; ++i) { std::snprintf(hex, sizeof(hex), "%02x", b[i]); out += hex; }
    } else {
        for (int i = 0; i < 4; ++i) {
            unsigned int w = (unsigned int) dg[i];
            for (int sh = 24; sh >= 0; sh -= 8) { std::snprintf(hex, sizeof(hex), "%02x", (w >> sh) & 0xff); out += hex; }
        }
    }
    return out;
}

// the first PNG thumbnail inside the G-code (Fusion writes one); a tiny placeholder if there is none
static std::string write_thumbnail(const std::string &gcode_path)
{
    fs::path out = fs::temp_directory_path() / "solar3d_fusion_cloud_thumb.png";
    std::string b64;
    {
        boost::nowide::ifstream f(gcode_path, std::ios::binary);
        std::string line;
        bool in = false;
        int lines = 0;
        while (std::getline(f, line) && lines < 200000) {
            ++lines;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!in && (boost::starts_with(line, "; thumbnail begin") || boost::starts_with(line, "; thumbnail_png begin"))) { in = true; continue; }
            if (in) {
                if (boost::starts_with(line, "; thumbnail end") || boost::starts_with(line, "; thumbnail_png end")) break;
                if (boost::starts_with(line, "; ")) b64 += line.substr(2);
            }
        }
    }
    std::string png;
    if (!b64.empty()) {
        static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        int val = 0, bits = -8;
        for (unsigned char c : b64) {
            size_t p = chars.find(c);
            if (p == std::string::npos) continue;
            val = (val << 6) + (int) p;
            bits += 6;
            if (bits >= 0) { png.push_back(char((val >> bits) & 0xFF)); bits -= 8; }
        }
    }
    if (png.size() < 8) {
        static const unsigned char tiny[] = {0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A,0x00,0x00,0x00,0x0D,0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x01,
                                             0x00,0x00,0x00,0x01,0x08,0x06,0x00,0x00,0x00,0x1F,0x15,0xC4,0x89,0x00,0x00,0x00,0x0D,0x49,0x44,0x41,
                                             0x54,0x78,0x9C,0x63,0x60,0x60,0x60,0xF8,0x0F,0x00,0x01,0x04,0x01,0x00,0x5F,0xE5,0xC3,0x4B,0x00,0x00,
                                             0x00,0x00,0x49,0x45,0x4E,0x44,0xAE,0x42,0x60,0x82};
        png.assign((const char *) tiny, sizeof(tiny));
    }
    boost::nowide::ofstream o(out.string(), std::ios::binary);
    o.write(png.data(), (std::streamsize) png.size());
    return out.string();
}

struct FFProgress { const std::function<bool(double)> *fn; };
static int ff_progress_cb(long long now, long long total, void *data)
{
    auto *p = static_cast<FFProgress *>(data);
    if (p && p->fn && *p->fn && total > 0)
        return (*p->fn)(double(now) / double(total)) ? 0 : 1; // non-zero aborts
    return 0;
}

bool FlashforgeCloud::send_print(const std::string &dev_id, const std::string &gcode_path, const std::string &dst_name, bool start,
                                 const std::vector<ToolMap> &mapping, bool level_bed, bool flow_calibration,
                                 const std::function<bool(double)> &progress, std::string &err)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!signed_in() && !restore_session(err)) return false;
    Device dev;
    if (!device_by_id_locked(dev_id, dev, err)) return false;

    const std::string thumb = write_thumbnail(gcode_path);
    std::vector<fnet_material_mapping_t> maps;
    for (const auto &m : mapping) {
        fnet_material_mapping_t x;
        x.toolId            = m.tool;
        x.slotId            = m.slot;
        x.materialName      = m.material.c_str();
        x.toolMaterialColor = m.colour.c_str();
        x.slotMaterialColor = m.slot_colour.empty() ? m.colour.c_str() : m.slot_colour.c_str();
        maps.push_back(x);
    }
    FFProgress prog{&progress};
    fnet_send_gcode_data_t sd;
    sd.gcodeFilePath        = gcode_path.c_str();
    sd.thumbFilePath        = thumb.c_str();
    sd.gcodeDstName         = dst_name.c_str();
    sd.printNow             = start ? 1 : 0;
    sd.levelingBeforePrint  = level_bed ? 1 : 0;
    sd.flowCalibration      = flow_calibration ? 1 : 0;
    sd.firstLayerInspection = 0;
    sd.timeLapseVideo       = 0;
    sd.useMatlStation       = maps.empty() ? 0 : 1;
    sd.gcodeToolCnt         = (int) maps.size();
    sd.materialMappings     = maps.empty() ? nullptr : maps.data();
    sd.callback             = ff_progress_cb;
    sd.callbackData         = &prog;

    // 1) upload the file to Flashforge's cloud storage
    fnet_clound_gcode_data_t *stored = nullptr;
    int rc = api->wanDevSendGcodeClound(m_client_id.c_str(), m_access.c_str(), &sd, &stored, 10 * 60 * 1000);
    if (rc == FNET_UNAUTHORIZED && refresh_locked(err))
        rc = api->wanDevSendGcodeClound(m_client_id.c_str(), m_access.c_str(), &sd, &stored, 10 * 60 * 1000);
    if (rc != FNET_OK || !stored) {
        err = rc == FNET_ABORTED_BY_CALLBACK ? "Upload cancelled." : message_for(rc, nullptr);
        if (stored) api->freeCloundGcodeData(stored);
        return false;
    }

    // 2) create the cloud job for this printer
    fs::path gp(gcode_path), dp(dst_name), tp(thumb);
    std::string gtype = gp.extension().string();
    if (!gtype.empty() && gtype[0] == '.') gtype = gtype.substr(1);
    if (gtype.empty()) gtype = "gcode";
    std::string ttype = "png";
    std::string gmd5 = file_md5(gcode_path), tmd5 = file_md5(thumb);
    std::string tname = dp.replace_extension(".").string() + gtype; // the same naming Flash Studio uses
    boost::system::error_code ec;
    const char *ids[1]     = {dev.id.c_str()};
    fnet_clound_job_data_t job;
    job.devIds               = ids;
    job.devSerialNumbers     = nullptr;
    job.jobIds               = nullptr;
    job.devCnt               = 1;
    job.gcodeName            = dst_name.c_str();
    job.gcodeType            = gtype.c_str();
    job.gcodeMd5             = gmd5.c_str();
    job.gcodeSize            = (long long) fs::file_size(gcode_path, ec);
    job.thumbName            = tname.c_str();
    job.thumbType            = ttype.c_str();
    job.thumbMd5             = tmd5.c_str();
    job.thumbSize            = (long long) fs::file_size(thumb, ec);
    job.bucketName           = stored->bucketName;
    job.endpoint             = stored->endpoint;
    job.gcodeStorageKey      = stored->gcodeStorageKey;
    job.gcodeStorageUrl      = stored->gcodeStorageUrl;
    job.thumbStorageKey      = stored->thumbStorageKey;
    job.thumbStorageUrl      = stored->thumbStorageUrl;
    job.printNow             = sd.printNow;
    job.levelingBeforePrint  = sd.levelingBeforePrint;
    job.flowCalibration      = sd.flowCalibration;
    job.firstLayerInspection = 0;
    job.timeLapseVideo       = 0;
    job.useMatlStation       = sd.useMatlStation;
    job.gcodeToolCnt         = sd.gcodeToolCnt;
    job.materialMappings     = sd.materialMappings;
    fnet_add_clound_job_result_t *results = nullptr;
    int cnt = 0;
    rc = api->wanDevAddCloundJob(m_client_id.c_str(), m_access.c_str(), &job, &results, &cnt, FF_TIMEOUT);
    if (rc != FNET_OK || cnt < 1 || !results) {
        err = message_for(rc, nullptr);
        if (results) api->freeAddCloudJobResults(results, cnt);
        api->freeCloundGcodeData(stored);
        return false;
    }
    if (results[0].error != FNET_ADD_CLOUND_JOB_OK) {
        err = results[0].error == FNET_ADD_CLOUND_JOB_DEVICE_BUSY ? "The printer is busy." :
              results[0].error == FNET_ADD_CLOUND_JOB_DEVICE_NOT_FOUND ? "The printer wasn't found on your account." :
                                                                         "The Flashforge cloud couldn't create the print job.";
        api->freeAddCloudJobResults(results, cnt);
        api->freeCloundGcodeData(stored);
        return false;
    }
    std::string job_id = results[0].jobId ? results[0].jobId : "";
    api->freeAddCloudJobResults(results, cnt);

    // 3) tell the printer to start it, over the live connection
    bool ok = ensure_connection_locked(err);
    if (ok) {
        const char *serials[1] = {dev.serial.c_str()};
        const char *jobs[1]    = {job_id.c_str()};
        job.devSerialNumbers   = serials;
        job.jobIds             = jobs;
        const void *datas[1]   = {&job};
        const char *topics[1]  = {dev.topic.c_str()};
        fnet_conn_write_multi_data_t w;
        w.type     = FNET_CONN_WRITE_START_CLOUND_JOB;
        w.datas    = datas;
        w.topics   = topics;
        w.dataCnt  = 1;
        w.topicCnt = 1;
        w.qos      = 1;
        fnet_conn_write_multi_result_t *wr = nullptr;
        rc = api->connectionSendMulti(m_conn, &w, &wr);
        if (rc != FNET_OK || (wr && wr->failedCnt > 0)) {
            ok  = false;
            err = "The file is on the Flashforge cloud, but the printer didn't get the start message. Start it from the printer's screen.";
        }
        if (wr) api->freeWriteMultiResult(wr);
    }
    api->freeCloundGcodeData(stored);
    return ok;
}

} // namespace Slic3r
