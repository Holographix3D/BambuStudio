#include "PrinterWebView.hpp"

#include "I18N.hpp"
#include "slic3r/GUI/wxExtensions.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/MainFrame.hpp"
#include "libslic3r_version.h"

#include <wx/sizer.h>
#include <wx/toolbar.h>
#include <wx/textdlg.h>

#include <slic3r/GUI/Widgets/WebView.hpp>
#include "DeviceWeb/DeviceWebHealth.hpp"
#include "Widgets/WebViewTraceLogger.hpp"
#include "libslic3r/Log.hpp"
#include "libslic3r/Utils.hpp"
#include "slic3r/Utils/Http.hpp"
#include "slic3r/Utils/FlashforgeHost.hpp"
#include "slic3r/Utils/FlashforgeCloud.hpp"
#include "slic3r/Utils/FusionConnections.hpp"
#include "FusionCloudLogin.hpp"
#include "PhysicalPrinterDialog.hpp"
#include "Tab.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include <boost/algorithm/string.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <sstream>
#include <thread>
#include <wx/weakref.h>
#include <wx/thread.h>
#include <algorithm>
#include <chrono>
#include <mutex>
#include <map>
#include <openssl/evp.h>
#include "Widgets/Button.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/StateColor.hpp"

namespace pt = boost::property_tree;

namespace Slic3r {
namespace GUI {

PrinterWebView::PrinterWebView(wxWindow *parent, const wxString &view_name, WebViewProtectionMode mode)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize)
 {

    wxBoxSizer* topsizer = new wxBoxSizer(wxVERTICAL);

      // Create the webview
    m_browser = WebView::CreateWebView(this, "", view_name, mode);
    if (m_browser == nullptr) {
        wxLogError("Could not init m_browser");
        return;
    }
    if (mode == WebViewProtectionMode::DeviceHost) {
        m_health_monitoring_available =
            m_browser->AddUserScript(wxString::FromUTF8(DeviceWebHealth::DiagnosticShim()),
                                     wxWEBVIEW_INJECT_AT_DOCUMENT_START);
        if (!m_health_monitoring_available) {
            WebViewTraceLogger::Emit(WebViewTraceLogger::Stage::L4_READY, m_browser->GetName(),
                                     "shim_injection_failed", WebViewTraceLogger::Fields(),
                                     WebViewTraceLogger::Severity::Warning);
        }
    }

    SetSizer(topsizer);

    // Solar3D Fusion: a bar above the printer's own web page, with the way back to the device page
    m_webui_bar = new wxPanel(this);
    m_webui_bar->SetBackgroundColour(StateColor::darkModeColorFor(wxColour("#F7F7F7")));
    {
        auto *bs = new wxBoxSizer(wxHORIZONTAL);
        auto *back = new Button(m_webui_bar, _L("Back to the device page"));
        back->SetCornerRadius(FromDIP(14));
        back->SetPaddingSize(wxSize(FromDIP(14), FromDIP(5)));
        back->SetFont(Label::Body_13);
        back->SetBackgroundColor(StateColor(std::pair{ThemeColor::BrandGreenHovered, (int) StateColor::Hovered},
                                            std::pair{ThemeColor::BrandGreen, (int) StateColor::Normal}));
        back->SetBorderColor(StateColor(std::pair{ThemeColor::BrandGreen, (int) StateColor::Normal}));
        back->SetTextColor(StateColor(std::pair{wxColour(255, 255, 254), (int) StateColor::Normal}));
        back->Bind(wxEVT_BUTTON, [](wxCommandEvent &) {
            if (MainFrame *m = wxGetApp().mainframe) m->fusion_show_device_page(true);
        });
        m_webui_label = new wxStaticText(m_webui_bar, wxID_ANY, "");
        m_webui_label->SetFont(Label::Body_12);
        m_webui_label->SetForegroundColour(StateColor::darkModeColorFor(wxColour("#6B6B6B")));
        auto *open = new Button(m_webui_bar, _L("Open in browser"));
        open->SetCornerRadius(FromDIP(14));
        open->SetPaddingSize(wxSize(FromDIP(14), FromDIP(5)));
        open->SetFont(Label::Body_13);
        open->SetBackgroundColor(StateColor(std::pair{wxColour("#D9D9D9"), (int) StateColor::Hovered},
                                            std::pair{wxColour("#EEEEEE"), (int) StateColor::Normal}));
        open->SetBorderColor(StateColor(std::pair{wxColour("#EEEEEE"), (int) StateColor::Normal}));
        open->SetTextColor(StateColor(std::pair{wxColour("#262E30"), (int) StateColor::Normal}));
        open->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { if (!m_webui_url.empty()) wxLaunchDefaultBrowser(m_webui_url); });
        bs->Add(back, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxTOP | wxBOTTOM, FromDIP(8));
        bs->Add(m_webui_label, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(12));
        bs->Add(open, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
        m_webui_bar->SetSizer(bs);
    }
    topsizer->Add(m_webui_bar, 0, wxEXPAND);
    m_webui_bar->Hide();

    topsizer->Add(m_browser, wxSizerFlags().Expand().Proportion(1));

    // Log backend information
    /* m_browser->GetUserAgent() may lead crash
    if (wxGetApp().get_mode() == comDevelop) {
        wxLogMessage(wxWebView::GetBackendVersionInfo().ToString());
        wxLogMessage("Backend: %s Version: %s", m_browser->GetClassInfo()->GetClassName(),
            wxWebView::GetBackendVersionInfo().ToString());
        wxLogMessage("User Agent: %s", m_browser->GetUserAgent());
    }
    */

    //Zoom
    m_zoomFactor = 100;

    //Connect the idle events
    Bind(wxEVT_CLOSE_WINDOW, &PrinterWebView::OnClose, this);

    // Solar3D Fusion: buttons on the Fusion setup and device pages
    m_browser->Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, [this](wxWebViewEvent &e) {
        if (e.GetString().Contains("\"fusion_")) {
            const std::string msg = e.GetString().ToUTF8().data();
            CallAfter([this, msg]() { on_fusion_message(msg); }); // never inside the browser's own callback
            return;
        }
        e.Skip();
    });
    // fill the device page as soon as it has loaded
    m_browser->Bind(wxEVT_WEBVIEW_LOADED, [this](wxWebViewEvent &e) {
        if (m_ff_active)
            CallAfter([this]() { poll_flashforge(); send_camera_state(); });
        e.Skip();
    });

    m_ff_busy = std::make_shared<std::atomic<bool>>(false);
    m_ff_timer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { poll_flashforge(); }, m_ff_timer.GetId());
    m_cam_busy = std::make_shared<std::atomic<bool>>(false);
    m_cam_timer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { poll_camera(); }, m_cam_timer.GetId());

 }

PrinterWebView::~PrinterWebView()
{
    BOOST_LOG_TRIVIAL(info) << "Start";
    m_ff_timer.Stop();
    m_cam_timer.Stop(); // the U1 turns its camera off by itself; no network calls while closing
    ++m_cam_gen;
    SetEvtHandlerEnabled(false);

    BOOST_LOG_TRIVIAL(info) << "End";
}


void PrinterWebView::load_url(const wxString& url)
{
//    this->Show();
//    this->Raise();
    if (m_browser == nullptr)
        return;

    WebView::LoadUrl(m_browser, url);
    //m_browser->SetFocus();
    UpdateState();
}
/**
 * Method that retrieves the current state from the web control and updates the
 * GUI the reflect this current state.
 */
void PrinterWebView::UpdateState() {
  // SetTitle(m_browser->GetCurrentTitle());

}

void PrinterWebView::OnClose(wxCloseEvent& evt)
{
    this->Hide();
}

// ---------- Solar3D Fusion: live device page for Flashforge AD5X / 5M and Klipper (Snapmaker U1) ----------
static std::string ff_js_string(const wxString& s)
{
    std::string in = s.ToUTF8().data(), out = "\"";
    for (char c : in) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else if ((unsigned char)c >= 0x20) out += c;
    }
    return out + "\"";
}

static std::string kl_base_url(const std::string &host)
{
    std::string h = boost::trim_copy(host);
    if (!boost::istarts_with(h, "http://") && !boost::istarts_with(h, "https://"))
        h = "http://" + h;
    while (!h.empty() && h.back() == '/') h.pop_back();
    return h;
}

static std::string qenc(const std::string &v)
{
    static const char *hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : v) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += char(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

std::string PrinterWebView::theme_params()
{
    std::string p = std::string("&dark=") + (GUI_App::dark_mode() ? "1" : "0");
    if (AppConfig *app = wxGetApp().app_config) {
        std::string a = app->get("fusion_accent");
        if (!a.empty() && a[0] == '#') a = a.substr(1);
        if (a.size() == 6 && std::all_of(a.begin(), a.end(), [](char c) { return isxdigit((unsigned char) c) != 0; }))
            p += "&accent=" + a;
    }
    return p;
}

std::string PrinterWebView::page_params() const
{
    std::string p = "&name=" + qenc(m_ff_name);
    if (!m_ff_picture.empty()) p += "&pimg=" + qenc(m_ff_picture);
    return p + theme_params();
}

static wxString device_page(const std::string &params)
{
    return from_u8("file://" + resources_dir() + "/web/flashforge/device.html?" + params);
}

void PrinterWebView::start_flashforge(const std::string& ip, const std::string& serial, const std::string& check_code)
{
    stop_camera();
    show_webui_bar(false);
    m_ff_kind = "ff";
    m_ff_ip = ip; m_ff_serial = serial; m_ff_code = check_code; m_ff_dev.clear();
    m_ff_active = true;
    load_url(device_page("kind=ff&ip=" + qenc(ip) + page_params()));
    m_ff_timer.Start(2500);
}

void PrinterWebView::start_klipper(const std::string& host)
{
    show_webui_bar(false);
    m_ff_kind = "kl";
    m_ff_ip = host; m_ff_serial.clear(); m_ff_code.clear(); m_ff_dev.clear();
    m_ff_active = true;
    load_url(device_page("kind=kl&ip=" + qenc(FlashforgeHost::ip_of(host)) + page_params()));
    m_ff_timer.Start(2500);
    start_camera();
}

void PrinterWebView::start_ffcloud(const std::string& dev_id, const std::string& serial)
{
    stop_camera();
    show_webui_bar(false);
    m_ff_kind = "ffcloud";
    m_ff_ip.clear(); m_ff_serial = serial; m_ff_code.clear(); m_ff_dev = dev_id;
    m_ff_active = true;
    FlashforgeCloud::inst().load_saved_session();
    load_url(device_page("kind=ff&cloud=1" + page_params()));
    m_ff_timer.Start(4000); // the cloud is slower than the local network
}

void PrinterWebView::stop_flashforge()
{
    m_ff_timer.Stop();
    stop_camera();
    show_webui_bar(false);
    m_ff_active = false;
    m_ff_ip.clear();
    m_ff_dev.clear();
}

void PrinterWebView::show_webui_bar(bool show)
{
    if (m_webui_bar == nullptr || m_webui_bar->IsShown() == show) return;
    m_webui_bar->Show(show);
    Layout();
}

// ---------- the printer's camera ----------
namespace {

struct FusionCam
{
    std::string mode;   // "stream" (an MJPEG address the page shows itself), "frames" (pictures fetched here), "none"
    std::string url, pw, salt;
    std::string sn;     // the printer's serial number (part of the U1's picture key)
    int         iterations{0};
    bool        monitor{false};
};

long long now_seconds() { return (long long) std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool is_picture(const std::string &b)
{
    return (b.size() > 3 && (unsigned char) b[0] == 0xFF && (unsigned char) b[1] == 0xD8 && (unsigned char) b[2] == 0xFF) ||
           (b.size() > 8 && (unsigned char) b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G');
}

std::string base64(const std::string &in)
{
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const unsigned n = ((unsigned char) in[i] << 16) | ((unsigned char) in[i + 1] << 8) | (unsigned char) in[i + 2];
        out += t[(n >> 18) & 63]; out += t[(n >> 12) & 63]; out += t[(n >> 6) & 63]; out += t[n & 63];
    }
    if (i + 1 == in.size()) {
        const unsigned n = (unsigned char) in[i] << 16;
        out += t[(n >> 18) & 63]; out += t[(n >> 12) & 63]; out += "==";
    } else if (i + 2 == in.size()) {
        const unsigned n = ((unsigned char) in[i] << 16) | ((unsigned char) in[i + 1] << 8);
        out += t[(n >> 18) & 63]; out += t[(n >> 12) & 63]; out += t[(n >> 6) & 63]; out += '=';
    }
    return out;
}

std::string data_url(const std::string &picture)
{
    const bool png = picture.size() > 3 && (unsigned char) picture[0] == 0x89;
    return std::string(png ? "data:image/png;base64," : "data:image/jpeg;base64,") + base64(picture);
}

std::string json_str(const std::string &s)
{
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char) c >= 0x20) o += c;
    }
    return o + "\"";
}

// "a b/c d.png" -> "a%20b/c%20d.png"
std::string path_enc(const std::string &path)
{
    std::string o, part;
    for (char c : path) {
        if (c == '/') { o += qenc(part) + "/"; part.clear(); }
        else part += c;
    }
    return o + qenc(part);
}

bool http_get(const std::string &url, std::string &body, int timeout = 8)
{
    bool ok = false;
    auto http = Http::get(url);
    http.header("Cache-Control", "no-cache").timeout_connect(std::min(timeout, 4)).timeout_max(timeout)
        .on_complete([&](std::string b, unsigned) { body = std::move(b); ok = true; })
        .on_error([&](std::string, std::string, unsigned) {})
        .perform_sync();
    return ok;
}

bool http_post_json(const std::string &url, const std::string &json, std::string &body, int timeout = 8)
{
    bool ok = false;
    auto http = Http::post(url);
    http.header("Content-Type", "application/json").set_post_body(json).timeout_connect(std::min(timeout, 4)).timeout_max(timeout)
        .on_complete([&](std::string b, unsigned) { body = std::move(b); ok = true; })
        .on_error([&](std::string, std::string, unsigned) {})
        .perform_sync();
    return ok;
}

std::string no_null(const std::string &v) { return v == "null" ? std::string() : v; }

// Moonraker's camera list (Klipper printers with a webcam set up, the U1's extended firmware)
bool moonraker_webcam(const std::string &base, const std::string &ip, FusionCam &cam)
{
    std::string body;
    if (!http_get(base + "/server/webcams/list", body)) return false;
    try {
        pt::ptree t;
        std::stringstream ss(body);
        pt::read_json(ss, t);
        auto list = t.get_child_optional("result.webcams");
        if (!list) return false;
        auto absolute = [&ip](const std::string &u) {
            if (u.empty() || boost::istarts_with(u, "http://") || boost::istarts_with(u, "https://")) return u;
            return "http://" + ip + (u[0] == '/' ? "" : "/") + u; // the web server's port, not Moonraker's
        };
        for (const auto &w : *list) {
            const pt::ptree &c = w.second;
            if (c.get<std::string>("enabled", "true") == "false") continue;
            const std::string service  = c.get<std::string>("service", "");
            const std::string stream   = no_null(c.get<std::string>("stream_url", ""));
            const std::string snapshot = no_null(c.get<std::string>("snapshot_url", ""));
            if (boost::istarts_with(service, "mjpegstreamer") && service != "mjpegstreamer-adaptive" && !stream.empty()) {
                cam.mode = "stream"; cam.url = absolute(stream);
                return true;
            }
            if (!snapshot.empty()) {
                cam.mode = "frames"; cam.url = absolute(snapshot);
                return true;
            }
            if (!stream.empty() && service.find("webrtc") == std::string::npos) {
                cam.mode = "stream"; cam.url = absolute(stream);
                return true;
            }
        }
    } catch (...) {}
    return false;
}

// the printer's serial number, as Snapmaker's app reads it (machine.system_info -> product_info)
std::string snapmaker_serial(const std::string &base)
{
    std::string body;
    if (!http_get(base + "/machine/system_info", body)) return "";
    try {
        pt::ptree t;
        std::stringstream ss(body);
        pt::read_json(ss, t);
        return no_null(t.get<std::string>("result.system_info.product_info.serial_number", ""));
    } catch (...) {
        return "";
    }
}

// The Snapmaker U1's own camera: turned on with camera.start_monitor, then a picture at /server/files/camera/...
bool snapmaker_monitor(const std::string &base, const std::string &ip, FusionCam &cam)
{
    static std::atomic<int> rpc_id{1};
    const std::string params = "{\"domain\":\"lan\",\"interval\":0,\"expect_pw\":true}";
    const std::string moon   = "http://" + ip + ":7125";
    struct Try { std::string url; bool rpc; };
    std::vector<Try> tries = {{base + "/server/jsonrpc", true}, {base + "/camera/start_monitor", false}};
    if (base != moon) {
        tries.push_back({moon + "/server/jsonrpc", true});
        tries.push_back({moon + "/camera/start_monitor", false});
    }
    for (const Try &t : tries) {
        std::string body;
        const std::string req = t.rpc ? "{\"jsonrpc\":\"2.0\",\"method\":\"camera.start_monitor\",\"params\":" + params + ",\"id\":" +
                                            std::to_string(rpc_id++) + "}" : params;
        if (!http_post_json(t.url, req, body)) continue;
        try {
            pt::ptree tree;
            std::stringstream ss(body);
            pt::read_json(ss, tree);
            auto r = tree.get_child_optional("result");
            if (!r || r->get<std::string>("state", "") != "success") continue;
            std::string url = no_null(r->get<std::string>("url", ""));
            if (url.empty()) continue;
            if (!boost::istarts_with(url, "http://") && !boost::istarts_with(url, "https://")) {
                if (url[0] != '/') url = "/" + url;
                url = "http://" + ip + (boost::starts_with(url, "/server/") ? "" : "/server") + url;
            }
            cam.mode       = "frames";
            cam.url        = url;
            cam.monitor    = true;
            cam.pw         = no_null(r->get<std::string>("pw", ""));
            cam.salt       = no_null(r->get<std::string>("salt", ""));
            cam.iterations = r->get<int>("iterations", 0);
            if (cam.sn.empty()) cam.sn = snapmaker_serial(base);
            return true;
        } catch (...) {}
    }
    return false;
}

void snapmaker_monitor_stop(const std::string &base, const std::string &ip)
{
    std::string body;
    if (!http_post_json(base + "/server/jsonrpc", "{\"jsonrpc\":\"2.0\",\"method\":\"camera.stop_monitor\",\"params\":{\"domain\":\"lan\"},\"id\":1}", body, 4) ||
        body.find("\"result\"") == std::string::npos)
        http_post_json("http://" + ip + ":7125/camera/stop_monitor", "{\"domain\":\"lan\"}", body, 4);
}

// The U1 may send its pictures encrypted, as Snapmaker's app expects: AES-256-CBC after a 16-byte header, with the key
// and IV (48 bytes) from PBKDF2-HMAC-SHA256. Newer firmware: password = serial number + the "pw" the printer gave out,
// salt = its "salt" (hex), its "iterations". Older firmware: password = serial number + a fixed text, fixed salt, 983 rounds.
bool aes_picture(const std::string &data, const std::string &password, const std::vector<unsigned char> &salt, int iterations, std::string &out)
{
    if (data.size() <= 16 || password.empty() || salt.empty() || iterations <= 0) return false;
    static std::mutex                                        key_mutex;
    static std::map<std::string, std::vector<unsigned char>> keys;
    const std::string id = password + "|" + std::string(salt.begin(), salt.end()) + "|" + std::to_string(iterations);
    std::vector<unsigned char> kiv;
    {
        std::lock_guard<std::mutex> lock(key_mutex);
        auto it = keys.find(id);
        if (it != keys.end()) kiv = it->second;
    }
    if (kiv.empty()) {
        kiv.resize(48);
        if (PKCS5_PBKDF2_HMAC(password.data(), (int) password.size(), salt.data(), (int) salt.size(), iterations, EVP_sha256(), 48, kiv.data()) != 1)
            return false;
        std::lock_guard<std::mutex> lock(key_mutex);
        if (keys.size() > 8) keys.clear();
        keys[id] = kiv;
    }
    const int len = (int) ((data.size() - 16) / 16 * 16);
    if (len <= 0) return false;
    out.assign((size_t) len + 32, '\0');
    int n1 = 0, n2 = 0;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (ctx == nullptr) return false;
    const bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_cbc(), nullptr, kiv.data(), kiv.data() + 32) == 1 &&
                    EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
                    EVP_DecryptUpdate(ctx, (unsigned char *) &out[0], &n1, (const unsigned char *) data.data() + 16, len) == 1 &&
                    EVP_DecryptFinal_ex(ctx, (unsigned char *) &out[0] + n1, &n2) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) return false;
    out.resize((size_t) (n1 + n2));
    if (!out.empty()) { // PKCS#7 padding
        const unsigned char pad = (unsigned char) out.back();
        if (pad > 0 && pad <= 16 && pad <= out.size()) {
            bool valid = true;
            for (size_t i = out.size() - pad; i < out.size(); ++i)
                if ((unsigned char) out[i] != pad) { valid = false; break; }
            if (valid) out.resize(out.size() - pad);
        }
    }
    return is_picture(out);
}

std::vector<unsigned char> hex_bytes(const std::string &text)
{
    std::string hex;
    std::string t = text;
    if (boost::istarts_with(t, "0x")) t = t.substr(2);
    for (char c : t) if (isxdigit((unsigned char) c)) hex += c;
    if (hex.size() % 2) hex = "0" + hex;
    std::vector<unsigned char> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back((unsigned char) std::stoi(hex.substr(i, 2), nullptr, 16));
    return out;
}

bool snapmaker_decrypt(const std::string &data, const FusionCam &cam, std::string &out)
{
    // newer firmware: the printer's own password and salt
    if (!cam.pw.empty() && !cam.salt.empty() && cam.iterations > 0) {
        const std::vector<unsigned char> salt = hex_bytes(cam.salt);
        if (!cam.sn.empty() && aes_picture(data, cam.sn + cam.pw, salt, cam.iterations, out)) return true;
        if (aes_picture(data, cam.pw, salt, cam.iterations, out)) return true;
    }
    // older firmware
    if (!cam.sn.empty()) {
        static const std::vector<unsigned char> old_salt = {149, 92, 52, 243, 91, 38, 72, 68};
        if (aes_picture(data, cam.sn + "kN2C6si0OK98p7IibGmJ1bQxY9PLWRQi94mPCxqUVgSr5w6YGGXGBaF5bKb", old_salt, 983, out)) return true;
    }
    return false;
}

bool fetch_frame(const FusionCam &cam, std::string &picture)
{
    static std::atomic<unsigned> counter{0};
    const std::string url = cam.url + (cam.url.find('?') == std::string::npos ? "?" : "&") + "_nocache=" +
                            std::to_string((long long) std::time(nullptr)) + "_" + std::to_string(counter++);
    std::string body;
    if (!http_get(url, body, 6) || body.size() < 4) return false;
    if (is_picture(body)) { picture = std::move(body); return true; }
    std::string out;
    if (snapmaker_decrypt(body, cam, out)) { picture = std::move(out); return true; }
    return false;
}

// ---------- the picture of the file being printed ----------
// Klipper (Moonraker): the file's metadata lists its thumbnails, kept next to it in .thumbs/
std::string klipper_thumbnail(const std::string &host, const std::string &file)
{
    const std::string base = kl_base_url(host);
    std::string body;
    if (file.empty() || !http_get(base + "/server/files/metadata?filename=" + qenc(file), body)) return "";
    try {
        pt::ptree t;
        std::stringstream ss(body);
        pt::read_json(ss, t);
        auto list = t.get_child_optional("result.thumbnails");
        if (!list) return "";
        std::string best;
        int         best_w = -1;
        for (const auto &c : *list) {
            const int         w   = c.second.get<int>("width", 0);
            const std::string rel = no_null(c.second.get<std::string>("relative_path", ""));
            if (rel.empty()) continue;
            // the biggest one up to 400 px wide (else the smallest of the bigger ones)
            if (best_w < 0 || (w <= 400 && (w > best_w || best_w > 400)) || (best_w > 400 && w < best_w)) { best = rel; best_w = w; }
        }
        if (best.empty()) return "";
        const size_t      slash = file.rfind('/');
        const std::string dir   = slash == std::string::npos ? std::string() : file.substr(0, slash + 1);
        std::string png;
        if (!http_get(base + "/server/files/gcodes/" + path_enc(dir + best), png) || !is_picture(png)) return "";
        return data_url(png);
    } catch (...) {
        return "";
    }
}

// Flashforge (local network): /gcodeThumb gives the file's picture as base64
std::string flashforge_thumbnail(const std::string &host, const std::string &serial, const std::string &code, const std::string &file)
{
    if (file.empty() || serial.empty() || code.empty()) return "";
    std::string body;
    const std::string req = "{\"serialNumber\":" + json_str(serial) + ",\"checkCode\":" + json_str(code) + ",\"fileName\":" + json_str(file) + "}";
    if (!http_post_json("http://" + FlashforgeHost::ip_of(host) + ":8898/gcodeThumb", req, body)) return "";
    try {
        pt::ptree t;
        std::stringstream ss(body);
        pt::read_json(ss, t);
        if (t.get<int>("code", -1) != 0) return "";
        std::string img;
        for (char c : t.get<std::string>("imageData", ""))
            if (isalnum((unsigned char) c) || c == '+' || c == '/' || c == '=') img += c;
        if (img.size() < 16) return "";
        return "data:image/png;base64," + img;
    } catch (...) {
        return "";
    }
}

} // namespace

void PrinterWebView::send_camera_state()
{
    if (!m_ff_active) return;
    if (m_ff_kind != "kl") return; // Flashforge printers: the page shows the camera from the printer's details
    if (m_cam_mode == "stream")
        run_js("window.fusionCamera && window.fusionCamera({mode:'stream',url:" + ff_js_string(from_u8(m_cam_url)) + "})");
    else if (m_cam_mode == "frames")
        run_js("window.fusionCamera && window.fusionCamera({mode:'frames'})");
    else if (m_cam_mode == "none")
        run_js("window.fusionCamera && window.fusionCamera({mode:'none'})");
    else
        run_js("window.fusionCamera && window.fusionCamera({mode:'looking'})");
}

void PrinterWebView::start_camera()
{
    stop_camera();
    const int         gen  = ++m_cam_gen;
    const std::string base = kl_base_url(m_ff_ip), ip = FlashforgeHost::ip_of(m_ff_ip);
    m_cam_base = base;
    m_cam_ip   = ip;
    wxWeakRef<PrinterWebView> self(this);
    std::thread([self, gen, base, ip]() {
        FusionCam cam;
        if (!moonraker_webcam(base, ip, cam) && !snapmaker_monitor(base, ip, cam))
            cam.mode = "none";
        wxTheApp->CallAfter([self, gen, cam]() {
            if (!self || gen != self->m_cam_gen) return;
            self->m_cam_mode       = cam.mode;
            self->m_cam_url        = cam.url;
            self->m_cam_pw         = cam.pw;
            self->m_cam_salt       = cam.salt;
            self->m_cam_sn         = cam.sn;
            self->m_cam_iterations = cam.iterations;
            self->m_cam_monitor    = cam.monitor;
            self->m_cam_started    = now_seconds();
            self->m_cam_fails      = 0;
            self->send_camera_state();
            if (cam.mode == "frames") {
                self->m_cam_timer.Start(1000);
                self->poll_camera();
            }
        });
    }).detach();
}

void PrinterWebView::stop_camera()
{
    m_cam_timer.Stop();
    ++m_cam_gen;
    if (m_cam_monitor && !m_cam_base.empty()) {
        const std::string base = m_cam_base, ip = m_cam_ip;
        std::thread([base, ip]() { snapmaker_monitor_stop(base, ip); }).detach();
    }
    m_cam_mode.clear();
    m_cam_url.clear();
    m_cam_pw.clear();
    m_cam_salt.clear();
    m_cam_sn.clear();
    m_cam_iterations = 0;
    m_cam_monitor    = false;
    m_cam_fails      = 0;
}

void PrinterWebView::poll_camera()
{
    if (m_cam_mode != "frames" || m_browser == nullptr || !IsShownOnScreen()) return;
    if (m_cam_busy->exchange(true)) return; // the last picture is still on its way
    FusionCam cam;
    cam.mode = m_cam_mode; cam.url = m_cam_url; cam.pw = m_cam_pw; cam.salt = m_cam_salt; cam.sn = m_cam_sn;
    cam.iterations = m_cam_iterations; cam.monitor = m_cam_monitor;
    // the U1 turns its camera off again unless it's asked to keep it on
    const bool        refresh = m_cam_monitor && now_seconds() - m_cam_started > 45;
    const int         gen     = m_cam_gen;
    const std::string base = m_cam_base, ip = m_cam_ip;
    std::shared_ptr<std::atomic<bool>> busy = m_cam_busy;
    wxWeakRef<PrinterWebView> self(this);
    std::thread([self, busy, gen, cam, refresh, base, ip]() {
        FusionCam use = cam;
        bool refreshed = false;
        if (refresh) {
            FusionCam fresh;
            fresh.sn = cam.sn;
            if (snapmaker_monitor(base, ip, fresh)) { use = fresh; refreshed = true; }
        }
        std::string picture;
        const bool ok = fetch_frame(use, picture);
        std::string script = ok ? "window.fusionFrame && window.fusionFrame('" + data_url(picture) + "')" : std::string();
        wxTheApp->CallAfter([self, busy, gen, use, refresh, refreshed, ok, script]() {
            busy->store(false);
            if (!self || gen != self->m_cam_gen) return;
            if (refreshed) {
                self->m_cam_url = use.url; self->m_cam_pw = use.pw; self->m_cam_salt = use.salt; self->m_cam_iterations = use.iterations;
                self->m_cam_sn  = use.sn;
            }
            if (refresh) self->m_cam_started = now_seconds(); // tried; the next try in 45 s
            if (ok) {
                self->m_cam_fails = 0;
                self->run_js(script);
            } else if (++self->m_cam_fails == 6) {
                self->run_js("window.fusionCamera && window.fusionCamera({mode:'none',reason:'nopicture'})");
                self->m_cam_started = 0; // ask the printer to turn the camera on again
            }
        });
    }).detach();
}

void PrinterWebView::run_js(const std::string &script)
{
    // Bambu's helper runs the script without waiting for an answer (wx's own RunScript waits, and can stall
    // the page while it is still loading)
    if (m_browser) WebView::RunScript(m_browser, wxString::FromUTF8(script.c_str()));
}

void PrinterWebView::poll_flashforge()
{
    if (!m_ff_active || m_browser == nullptr || !IsShownOnScreen()) return;
    if (m_ff_busy->exchange(true)) return; // previous request still running
    std::shared_ptr<std::atomic<bool>> busy = m_ff_busy;
    const std::string kind = m_ff_kind, host = m_ff_ip, serial = m_ff_serial, code = m_ff_code, dev = m_ff_dev;
    wxWeakRef<PrinterWebView> self(this);
    std::thread([self, busy, kind, host, serial, code, dev]() {
        std::string script, reply, err;
        bool ok = false;
        if (kind == "ffcloud") {
            std::string json;
            if (FlashforgeCloud::inst().device_detail_json(dev, json, err))
                script = "window.fusionUpdate && window.fusionUpdate('ff'," + json + ")";
            else
                script = "window.fusionError && window.fusionError(" + ff_js_string(wxString::FromUTF8(err.c_str())) + ")";
        } else if (kind == "kl") {
            std::string url = kl_base_url(host) + "/printer/objects/query?webhooks&print_stats&display_status&virtual_sdcard&heater_bed"
                              "&extruder&extruder1&extruder2&extruder3&toolhead&print_task_config";
            auto http = Http::get(url);
            http.timeout_connect(4).timeout_max(8)
                .on_complete([&](std::string b, unsigned) { reply = b; ok = true; })
                .on_error([&](std::string b, std::string e, unsigned) { err = e; })
                .perform_sync();
            script = ok ? "window.fusionUpdate && window.fusionUpdate('kl'," + reply + ")"
                        : "window.fusionError && window.fusionError(" + ff_js_string(wxString::FromUTF8(("Can't reach the printer: " + err).c_str())) + ")";
        } else if (serial.empty() || code.empty()) {
            script = "window.fusionError && window.fusionError(" + ff_js_string(_L("The serial number or check code is missing. Click Reconnect.")) + ")";
        } else {
            auto http = Http::post(FlashforgeHost::detail_url(host));
            http.header("Content-Type", "application/json")
                .set_post_body(FlashforgeHost::detail_body(serial, code))
                .timeout_connect(4).timeout_max(8)
                .on_complete([&](std::string b, unsigned) { reply = b; ok = true; })
                .on_error([&](std::string b, std::string e, unsigned) { err = e; })
                .perform_sync();
            wxString msg;
            if (ok && FlashforgeHost::reply_ok(reply, msg))
                script = "window.fusionUpdate && window.fusionUpdate('ff'," + reply + ")";
            else
                script = "window.fusionError && window.fusionError(" + ff_js_string(ok ? msg : wxString::FromUTF8(("Can't reach the printer: " + err).c_str())) + ")";
        }
        wxTheApp->CallAfter([self, busy, script]() {
            busy->store(false);
            if (self) self->run_js(script);
        });
    }).detach();
}

static std::string js_bool(bool b) { return b ? "true" : "false"; }
static std::string js_u8(const std::string &s) { return ff_js_string(wxString::FromUTF8(s.c_str())); }

// Buttons on the device page (pause / resume / stop / light) and on the setup page (find printers, connect,
// Flashforge and Snapmaker accounts). Runs on the main thread; slow work goes to a worker thread.
void PrinterWebView::on_fusion_message(const std::string &json)
{
    pt::ptree msg;
    try {
        std::stringstream ss(json);
        pt::read_json(ss, msg);
    } catch (...) { return; }
    const std::string cmd = msg.get<std::string>("command", "");
    wxWeakRef<PrinterWebView> self(this);
    auto reply = [self](const std::string &script) {
        if (wxThread::IsMain()) { if (self) self->run_js(script); return; }
        wxTheApp->CallAfter([self, script]() { if (self) self->run_js(script); });
    };
    PresetBundle *bundle = wxGetApp().preset_bundle;
    MainFrame    *mf     = wxGetApp().mainframe;

    if (cmd == "fusion_ctrl") {
        const std::string action = msg.get<std::string>("action", "");
        const std::string kind = m_ff_kind, host = m_ff_ip, serial = m_ff_serial, code = m_ff_code, dev = m_ff_dev;
        std::thread([reply, action, kind, host, serial, code, dev]() {
            bool ok = false;
            wxString err;
            if (kind == "ffcloud") {
                std::string e;
                FlashforgeCloud &cloud = FlashforgeCloud::inst();
                if (action == "pause" || action == "resume" || action == "cancel")
                    ok = cloud.job_control(dev, action == "resume" ? "continue" : action, e);
                else if (action == "light_on" || action == "light_off")
                    ok = cloud.light(dev, action == "light_on", e);
                else if (action == "clear_plate")
                    ok = cloud.state_control(dev, "setClearPlatform", e);
                err = wxString::FromUTF8(e.c_str());
            } else if (kind == "ff") {
                if (action == "pause" || action == "resume" || action == "cancel")
                    ok = FlashforgeHost::control(host, serial, code, "jobCtl_cmd",
                                                 "{\"jobID\":\"\",\"action\":\"" + std::string(action == "resume" ? "continue" : action) + "\"}", err);
                else if (action == "light_on" || action == "light_off")
                    ok = FlashforgeHost::control(host, serial, code, "lightControl_cmd",
                                                 std::string("{\"status\":\"") + (action == "light_on" ? "open" : "close") + "\"}", err);
                else if (action == "clear_plate")
                    ok = FlashforgeHost::control(host, serial, code, "stateCtrl_cmd", "{\"action\":\"setClearPlatform\"}", err);
            } else {
                std::string path = action == "pause" ? "/printer/print/pause" : action == "resume" ? "/printer/print/resume" :
                                   action == "cancel" ? "/printer/print/cancel" : "";
                if (!path.empty()) {
                    auto http = Http::post(kl_base_url(host) + path);
                    http.timeout_connect(4).on_complete([&](std::string, unsigned) { ok = true; })
                        .on_error([&](std::string, std::string e, unsigned) { err = wxString::FromUTF8(e.c_str()); }).perform_sync();
                }
            }
            reply("window.fusionCtrlDone && window.fusionCtrlDone(" + js_bool(ok) + "," + ff_js_string(err) + ")");
        }).detach();
        return;
    }
    if (cmd == "fusion_thumb") {
        // the picture of the file being printed, as a data: address (the page can't reach the printer itself)
        const std::string file = msg.get<std::string>("file", "");
        const std::string kind = m_ff_kind, host = m_ff_ip, serial = m_ff_serial, code = m_ff_code;
        std::thread([reply, kind, host, serial, code, file]() {
            std::string url;
            if (kind == "kl") url = klipper_thumbnail(host, file);
            else if (kind == "ff") url = flashforge_thumbnail(host, serial, code, file);
            reply("window.fusionThumb && window.fusionThumb(" + js_u8(file) + "," + js_u8(url) + ")");
        }).detach();
        return;
    }
    if (cmd == "fusion_ff_discover") {
        std::thread([reply]() {
            auto found = FlashforgeHost::discover(2500);
            std::string arr = "[";
            for (const auto &f : found) {
                if (arr.size() > 1) arr += ",";
                arr += "{\"ip\":" + js_u8(f.ip) + ",\"name\":" + js_u8(f.name) + ",\"serial\":" + js_u8(f.serial) + "}";
            }
            arr += "]";
            reply("window.fusionFound && window.fusionFound(" + arr + ")");
        }).detach();
        return;
    }
    if (cmd == "fusion_connect") {
        const std::string kind   = msg.get<std::string>("kind", "ff");
        const std::string ip     = boost::trim_copy(msg.get<std::string>("ip", ""));
        const std::string serial = boost::trim_copy(msg.get<std::string>("serial", ""));
        const std::string code   = boost::trim_copy(msg.get<std::string>("code", ""));
        const std::string dev_id = boost::trim_copy(msg.get<std::string>("dev_id", ""));
        const std::string name   = boost::trim_copy(msg.get<std::string>("name", ""));
        if (kind == "ffcloud") FlashforgeCloud::inst().load_saved_session();
        std::thread([self, kind, ip, serial, code, dev_id, name]() {
            bool ok = false;
            wxString err;
            if (kind == "ffcloud") {
                std::string detail, e;
                ok = FlashforgeCloud::inst().device_detail_json(dev_id, detail, e);
                if (!ok) err = wxString::FromUTF8(e.c_str());
            } else if (kind == "ff") {
                auto http = Http::post(FlashforgeHost::detail_url(ip));
                http.header("Content-Type", "application/json")
                    .set_post_body(FlashforgeHost::detail_body(serial, code)).timeout_connect(5).timeout_max(10)
                    .on_complete([&](std::string b, unsigned) { ok = FlashforgeHost::reply_ok(b, err); })
                    .on_error([&](std::string, std::string e, unsigned) { err = wxString::FromUTF8(("Can't reach " + ip + ": " + e).c_str()); })
                    .perform_sync();
            } else {
                auto http = Http::get(kl_base_url(ip) + "/server/info");
                http.timeout_connect(5).timeout_max(10)
                    .on_complete([&](std::string b, unsigned) { ok = b.find("\"result\"") != std::string::npos; if (!ok) err = _L("That address answered, but it isn't a Klipper (Moonraker) printer."); })
                    .on_error([&](std::string, std::string e, unsigned) { err = wxString::FromUTF8(("Can't reach " + ip + ": " + e).c_str()); })
                    .perform_sync();
            }
            wxTheApp->CallAfter([self, ok, err, kind, ip, serial, code, dev_id, name]() {
                if (!self) return;
                if (!ok) { self->run_js("window.fusionConnectFailed && window.fusionConnectFailed(" + ff_js_string(err) + ")"); return; }
                // Kept in Fusion's settings for this printer model: the printer profile itself is not changed,
                // so no new profile is made and nothing asks to save changes.
                if (PresetBundle *b = wxGetApp().preset_bundle) {
                    FusionConnection c;
                    c.kind = kind; c.host = ip; c.serial = serial; c.code = code; c.dev_id = dev_id; c.name = name;
                    fusion_set_connection(b->printers.get_edited_preset().config, c);
                }
                self->run_js("window.fusionConnected && window.fusionConnected()");
                if (MainFrame *m = wxGetApp().mainframe) m->fusion_show_device_page(true);
            });
        }).detach();
        return;
    }
    if (cmd == "fusion_cloud_status") {
        const std::string kind = msg.get<std::string>("kind", "ff");
        if (kind == "sm") {
            reply("window.fusionCloud && window.fusionCloud({kind:'sm',available:true,signedIn:" + js_bool(SnapmakerCloud::signed_in()) +
                  ",account:" + js_u8(SnapmakerCloud::account_name()) + "})");
            return;
        }
        FlashforgeCloud::inst().load_saved_session();
        std::thread([reply]() {
            FlashforgeCloud &cloud = FlashforgeCloud::inst();
            std::string err, e2;
            const bool avail = cloud.ensure_loaded(err);
            const bool in    = avail && (cloud.signed_in() || cloud.restore_session(e2));
            reply("window.fusionCloud && window.fusionCloud({kind:'ff',available:" + js_bool(avail) + ",signedIn:" + js_bool(in) +
                  ",account:" + js_u8(cloud.account_name()) + ",error:" + js_u8(avail ? "" : err) + "})");
        }).detach();
        return;
    }
    if (cmd == "fusion_ff_login") {
        const std::string email = boost::trim_copy(msg.get<std::string>("email", ""));
        const std::string pw    = msg.get<std::string>("password", "");
        std::thread([reply, email, pw]() {
            FlashforgeCloud &cloud = FlashforgeCloud::inst();
            std::string err;
            if (cloud.sign_in(email, pw, err))
                reply("window.fusionCloud && window.fusionCloud({kind:'ff',available:true,signedIn:true,account:" + js_u8(cloud.account_name()) + "})");
            else
                reply("window.fusionCloudError && window.fusionCloudError('ff'," + js_u8(err) + ")");
        }).detach();
        return;
    }
    if (cmd == "fusion_cloud_devices") {
        const std::string kind = msg.get<std::string>("kind", "ff") == "sm" ? "sm" : "ff";
        if (kind == "sm") SnapmakerCloud::signed_in(); // reads the saved sign-in here, on the main thread
        else FlashforgeCloud::inst().load_saved_session();
        std::thread([self, reply, kind]() {
            std::string err, arr = "[";
            bool ok = false;
            if (kind == "ff") {
                std::vector<FlashforgeCloud::Device> devs;
                ok = FlashforgeCloud::inst().list_devices(devs, err);
                for (const auto &d : devs) {
                    if (arr.size() > 1) arr += ",";
                    arr += "{\"id\":" + js_u8(d.id) + ",\"name\":" + js_u8(d.name) + ",\"model\":" + js_u8(d.model) + ",\"status\":" + js_u8(d.status) +
                           ",\"serial\":" + js_u8(d.serial) + "}";
                }
            } else {
                std::vector<SnapmakerDevice> devs;
                ok = SnapmakerCloud::list_devices(devs, err);
                for (const auto &d : devs) {
                    if (arr.size() > 1) arr += ",";
                    arr += "{\"id\":" + js_u8(d.id) + ",\"sn\":" + js_u8(d.sn) + ",\"name\":" + js_u8(d.name) + ",\"model\":" + js_u8(d.model) +
                           ",\"ip\":" + js_u8(d.ip) + ",\"online\":" + js_bool(d.online) + "}";
                }
            }
            arr += "]";
            if (ok) {
                reply("window.fusionCloudDevices && window.fusionCloudDevices('" + kind + "'," + arr + ")");
            } else if (kind == "sm" && err.find("expired") != std::string::npos) {
                wxTheApp->CallAfter([self, err]() {
                    SnapmakerCloud::sign_out();
                    if (self) self->run_js("window.fusionCloud && window.fusionCloud({kind:'sm',available:true,signedIn:false,error:" + js_u8(err) + "})");
                });
            } else {
                reply("window.fusionCloudError && window.fusionCloudError('" + kind + "'," + js_u8(err) + ")");
            }
        }).detach();
        return;
    }
    if (cmd == "fusion_cloud_logout") {
        if (msg.get<std::string>("kind", "ff") == "sm") {
            SnapmakerCloud::sign_out();
            reply("window.fusionCloud && window.fusionCloud({kind:'sm',available:true,signedIn:false})");
            return;
        }
        std::thread([reply]() {
            FlashforgeCloud::inst().sign_out();
            reply("window.fusionCloud && window.fusionCloud({kind:'ff',available:true,signedIn:false})");
        }).detach();
        return;
    }
    if (cmd == "fusion_sm_login") {
        // Snapmaker's own sign-in page, in a window (modal; this runs on the main thread, outside the browser callback)
        std::string err;
        if (SnapmakerCloud::sign_in(mf, err))
            reply("window.fusionCloud && window.fusionCloud({kind:'sm',available:true,signedIn:true,account:" + js_u8(SnapmakerCloud::account_name()) + "})");
        else
            reply("window.fusionCloudError && window.fusionCloudError('sm'," + js_u8(err) + ")");
        return;
    }
    if (cmd == "fusion_disconnect") {
        if (bundle) fusion_clear_connection(bundle->printers.get_edited_preset().config);
        if (mf) mf->fusion_show_device_page(true);
        return;
    }
    if (cmd == "fusion_show_device") {
        if (mf) mf->fusion_show_device_page(true);
        return;
    }
    if (cmd == "fusion_setup") {
        if (mf) mf->fusion_show_setup_page();
        return;
    }
    if (cmd == "fusion_open_connection") {
        // Bambu's full connection window; whatever address it saves replaces the Fusion connection
        std::string before = bundle && bundle->printers.get_edited_preset().config.has("print_host") ?
                                 bundle->printers.get_edited_preset().config.opt_string("print_host") : "";
        fusion_set_patch_paused(true);
        {
            PhysicalPrinterDialog dlg(mf);
            dlg.ShowModal();
        }
        fusion_set_patch_paused(false);
        if (bundle) {
            const DynamicPrintConfig &cfg = bundle->printers.get_edited_preset().config;
            std::string after = cfg.has("print_host") ? cfg.opt_string("print_host") : "";
            if (!after.empty() && after != before) fusion_clear_connection(cfg);
        }
        if (mf) mf->fusion_show_device_page(true);
        return;
    }
    if (cmd == "fusion_open_webui") {
        if (!m_ff_ip.empty()) {
            const std::string host = m_ff_ip;
            stop_flashforge();
            // the printer's own page, with a bar above it to come back
            m_webui_url = from_u8(kl_base_url(host));
            if (m_webui_label)
                m_webui_label->SetLabel(wxString::Format(_L("%s's own page  •  %s"), from_u8(m_ff_name), m_webui_url));
            show_webui_bar(true);
            load_url(m_webui_url);
        }
        return;
    }
}

} // GUI
} // Slic3r
