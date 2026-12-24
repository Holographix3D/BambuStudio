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
            CallAfter([this]() { poll_flashforge(); });
        e.Skip();
    });

    m_ff_busy = std::make_shared<std::atomic<bool>>(false);
    m_ff_timer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { poll_flashforge(); }, m_ff_timer.GetId());

 }

PrinterWebView::~PrinterWebView()
{
    BOOST_LOG_TRIVIAL(info) << "Start";
    m_ff_timer.Stop();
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

static wxString device_page(const std::string &params)
{
    return from_u8("file://" + resources_dir() + "/web/flashforge/device.html?" + params + PrinterWebView::theme_params());
}

void PrinterWebView::start_flashforge(const std::string& ip, const std::string& serial, const std::string& check_code)
{
    m_ff_kind = "ff";
    m_ff_ip = ip; m_ff_serial = serial; m_ff_code = check_code; m_ff_dev.clear();
    m_ff_active = true;
    load_url(device_page("kind=ff&ip=" + qenc(ip) + "&name=" + qenc(m_ff_name)));
    m_ff_timer.Start(2500);
}

void PrinterWebView::start_klipper(const std::string& host)
{
    m_ff_kind = "kl";
    m_ff_ip = host; m_ff_serial.clear(); m_ff_code.clear(); m_ff_dev.clear();
    m_ff_active = true;
    load_url(device_page("kind=kl&ip=" + qenc(FlashforgeHost::ip_of(host)) + "&name=" + qenc(m_ff_name)));
    m_ff_timer.Start(2500);
}

void PrinterWebView::start_ffcloud(const std::string& dev_id, const std::string& serial)
{
    m_ff_kind = "ffcloud";
    m_ff_ip.clear(); m_ff_serial = serial; m_ff_code.clear(); m_ff_dev = dev_id;
    m_ff_active = true;
    FlashforgeCloud::inst().load_saved_session();
    load_url(device_page("kind=ff&cloud=1&name=" + qenc(m_ff_name)));
    m_ff_timer.Start(4000); // the cloud is slower than the local network
}

void PrinterWebView::stop_flashforge()
{
    m_ff_timer.Stop();
    m_ff_active = false;
    m_ff_ip.clear();
    m_ff_dev.clear();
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
            load_url(from_u8(kl_base_url(host)));
        }
        return;
    }
}

} // GUI
} // Slic3r
