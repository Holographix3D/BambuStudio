#include "FusionCloudLogin.hpp"

#include "GUI_App.hpp"
#include "I18N.hpp"
#include "Widgets/WebView.hpp"
#include "libslic3r/AppConfig.hpp"
#include "slic3r/Utils/Http.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/log/trivial.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <mutex>
#include <sstream>
#include <wx/sizer.h>
#include <wx/uri.h>
#include <wx/webview.h>
#include <wx/thread.h>

namespace pt = boost::property_tree;

namespace Slic3r {
namespace GUI {

// Snapmaker ID only sends the token back to snapmaker.com or to this computer (localhost / 127.0.0.1)
static const char *SM_RETURN   = "http://127.0.0.1/solar3d-fusion-snapmaker";
static const char *SM_SIGN_IN  = "https://id.snapmaker.com/";
static const char *SM_API_MAIN = "https://id.snapmaker.com/api";
static const char *SM_API_ALT  = "https://api.snapmaker.com/api";

static std::string url_encode(const std::string &s)
{
    static const char *hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += char(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

static std::string url_decode(const std::string &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char) s[i + 1]) && isxdigit((unsigned char) s[i + 2])) {
            o += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else if (s[i] == '+') o += ' ';
        else o += s[i];
    }
    return o;
}

SnapmakerLoginDialog::SnapmakerLoginDialog(wxWindow *parent)
    : wxDialog(parent, wxID_ANY, _L("Sign in with Snapmaker"), wxDefaultPosition, wxSize(520, 760), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    const wxString url = wxString::FromUTF8((std::string(SM_SIGN_IN) + "?redirect=" + url_encode(SM_RETURN)).c_str());
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    m_browser   = WebView::CreateWebView(this, url, "SnapmakerSignIn");
    if (m_browser) {
        sizer->Add(m_browser, 1, wxEXPAND);
        // the page sends the browser to the return address once the user has signed in
        auto check = [this](wxWebViewEvent &e) {
            if (take_token(e.GetURL())) {
                e.Veto();
                CallAfter([this]() { EndModal(wxID_OK); });
                return;
            }
            e.Skip();
        };
        m_browser->Bind(wxEVT_WEBVIEW_NAVIGATING, check);
        m_browser->Bind(wxEVT_WEBVIEW_NEWWINDOW, [this](wxWebViewEvent &e) {
            if (take_token(e.GetURL())) { CallAfter([this]() { EndModal(wxID_OK); }); return; }
            m_browser->LoadURL(e.GetURL()); // keep "continue with Google" etc. in this window
        });
        auto late = [this](wxWebViewEvent &e) {
            if (m_token.empty() && take_token(e.GetURL()))
                CallAfter([this]() { EndModal(wxID_OK); });
            e.Skip();
        };
        m_browser->Bind(wxEVT_WEBVIEW_NAVIGATED, late);
        m_browser->Bind(wxEVT_WEBVIEW_ERROR, late);
    }
    SetSizer(sizer);
    SetMinSize(wxSize(420, 560));
    CenterOnParent();
}

bool SnapmakerLoginDialog::take_token(const wxString &wurl)
{
    const std::string url = wurl.ToUTF8().data();
    if (!boost::istarts_with(url, SM_RETURN) && !boost::istarts_with(url, "http://localhost/solar3d-fusion-snapmaker"))
        return false;
    size_t q = url.find('?');
    if (q == std::string::npos)
        return false;
    std::vector<std::string> parts;
    boost::split(parts, url.substr(q + 1), boost::is_any_of("&#"));
    for (const std::string &p : parts) {
        if (boost::starts_with(p, "token=")) {
            m_token = url_decode(p.substr(6));
            break;
        }
    }
    return !m_token.empty();
}

// ---------------------------------------------------------------------------------------------
namespace SnapmakerCloud {

static std::mutex  s_mutex, s_tok_mutex;
static std::string s_token, s_account;
static bool        s_loaded = false;

static void load_saved()
{
    // Fusion's settings are read on the main thread only
    if (!wxThread::IsMain()) return;
    std::lock_guard<std::mutex> lock(s_tok_mutex);
    if (s_loaded) return;
    s_loaded = true;
    if (AppConfig *app = wxGetApp().app_config) {
        s_token   = app->get("fusion_sm_token");
        s_account = app->get("fusion_sm_account");
    }
}

static std::string token()
{
    load_saved();
    std::lock_guard<std::mutex> lock(s_tok_mutex);
    return s_token;
}

bool signed_in() { return !token().empty(); }

std::string account_name()
{
    load_saved();
    std::lock_guard<std::mutex> lock(s_tok_mutex);
    return s_account;
}

void sign_out()
{
    {
        std::lock_guard<std::mutex> lock(s_tok_mutex);
        s_token.clear();
        s_account.clear();
        s_loaded = true;
    }
    if (AppConfig *app = wxGetApp().app_config) {
        app->set("fusion_sm_token", "");
        app->set("fusion_sm_account", "");
        app->save();
    }
}

// {"code":200,"data":...}; returns false with err filled for any other answer
static bool api_call(const std::string &path, const std::string &body, bool post, pt::ptree &data, std::string &err)
{
    const std::string tok = token();
    if (tok.empty()) { err = "Not signed in to Snapmaker."; return false; }
    for (const char *base : {SM_API_MAIN, SM_API_ALT}) {
        std::string reply, http_err;
        unsigned status = 0;
        bool ok = false;
        auto http = post ? Http::post(std::string(base) + path) : Http::get(std::string(base) + path);
        http.header("Authorization", "Bearer " + tok).header("Content-Type", "application/json").timeout_connect(8).timeout_max(20);
        if (post) http.set_post_body(body);
        http.on_complete([&](std::string b, unsigned s) { reply = b; status = s; ok = true; })
            .on_error([&](std::string b, std::string e, unsigned s) { reply = b; http_err = e; status = s; })
            .perform_sync();
        if (!ok && reply.empty()) { err = "Can't reach Snapmaker: " + http_err; continue; }
        try {
            std::stringstream ss(reply);
            pt::ptree t;
            pt::read_json(ss, t);
            const int code = t.get<int>("code", -1);
            if (code == 200 || code == 0) {
                if (auto d = t.get_child_optional("data")) data = *d;
                return true;
            }
            const std::string msg = t.get<std::string>("msg", t.get<std::string>("message", ""));
            if (code == 110002 || code == 401 || code == 110001 || status == 401) {
                err = "Your Snapmaker sign-in has expired. Sign in again.";
                return false;
            }
            err = msg.empty() ? "Snapmaker answered with code " + std::to_string(code) + "." : msg;
            return false;
        } catch (...) {
            err = "Snapmaker sent an answer Fusion doesn't understand (HTTP " + std::to_string(status) + ").";
        }
    }
    return false;
}

bool sign_in(wxWindow *parent, std::string &err)
{
    SnapmakerLoginDialog dlg(parent);
    if (dlg.ShowModal() != wxID_OK || dlg.token().empty()) {
        err = "Sign-in was closed before it finished.";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(s_tok_mutex);
        s_token  = dlg.token();
        s_loaded = true;
    }
    if (AppConfig *app = wxGetApp().app_config) {
        app->set("fusion_sm_token", dlg.token());
        app->save();
    }
    // the account's name for the setup page (not needed for anything else)
    pt::ptree me;
    std::string e2;
    if (api_call("/common/accounts/current", "", false, me, e2)) {
        std::string name = me.get<std::string>("nickname", me.get<std::string>("nickName", me.get<std::string>("email", me.get<std::string>("username", ""))));
        {
            std::lock_guard<std::mutex> lock(s_tok_mutex);
            s_account = name;
        }
        if (AppConfig *app = wxGetApp().app_config) {
            app->set("fusion_sm_account", name);
            app->save();
        }
    }
    return true;
}

static std::string first_of(const pt::ptree &t, std::initializer_list<const char *> keys)
{
    for (const char *k : keys) {
        auto v = t.get_optional<std::string>(k);
        if (v && !v->empty()) return *v;
    }
    return "";
}

bool list_devices(std::vector<SnapmakerDevice> &out, std::string &err)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    out.clear();
    pt::ptree data;
    if (!api_call("/user/device/list", "{\"name\":null,\"mac\":null,\"sn\":null,\"productName\":null,\"productCode\":null,\"pageIndex\":null,\"pageRows\":null}",
                  true, data, err))
        return false;
    // data is the list itself, or {list:[...]} / {records:[...]}
    const pt::ptree *items = &data;
    for (const char *k : {"list", "records", "rows", "items"})
        if (auto c = data.get_child_optional(k)) { items = &*c; break; }
    for (const auto &it : *items) {
        const pt::ptree &d = it.second;
        SnapmakerDevice dev;
        dev.id    = first_of(d, {"deviceId", "id"});
        dev.sn    = first_of(d, {"sn", "serialNumber"});
        dev.name  = first_of(d, {"name", "deviceName", "nickname", "nickName"});
        dev.model = first_of(d, {"productName", "productCode", "model", "machine_type"});
        dev.ip    = first_of(d, {"ip", "lanIp", "localIp", "ipAddress", "deviceIp", "txt_ip"});
        const std::string online = first_of(d, {"online", "onlineStatus", "status"});
        dev.online = online == "true" || online == "1" || boost::iequals(online, "online");
        if (dev.name.empty()) dev.name = dev.model.empty() ? "Snapmaker printer" : dev.model;
        if (!dev.id.empty() || !dev.sn.empty()) out.push_back(dev);
    }
    BOOST_LOG_TRIVIAL(info) << "Snapmaker account: " << out.size() << " printer(s)";
    return true;
}

} // namespace SnapmakerCloud
} // namespace GUI
} // namespace Slic3r
