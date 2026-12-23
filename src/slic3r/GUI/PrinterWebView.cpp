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
#include "PhysicalPrinterDialog.hpp"
#include "Tab.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include <boost/algorithm/string.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <sstream>
#include <thread>
#include <wx/weakref.h>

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

    // Solar3D Fusion: the setup page's "Set up connection" button
    m_browser->Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, [this](wxWebViewEvent &e) {
        if (e.GetString().Contains("\"fusion_") && !e.GetString().Contains("fusion_open_connection")) {
            on_fusion_message(e.GetString().ToUTF8().data());
            return;
        }
        if (e.GetString().Contains("fusion_open_connection")) {
            CallAfter([]() {
                PhysicalPrinterDialog dlg(wxGetApp().mainframe);
                dlg.ShowModal();
                if (wxGetApp().mainframe)
                    wxGetApp().mainframe->fusion_show_device_page(true);
            });
            return;
        }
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

void PrinterWebView::start_flashforge(const std::string& ip, const std::string& serial, const std::string& check_code)
{
    m_ff_kind = "ff";
    m_ff_ip = ip; m_ff_serial = serial; m_ff_code = check_code;
    wxString page = wxString::Format("file://%s/web/flashforge/device.html?kind=ff&ip=%s&name=%s&dark=%d", from_u8(resources_dir()), from_u8(ip),
                                     from_u8(m_ff_name), GUI_App::dark_mode() ? 1 : 0);
    load_url(page);
    m_ff_timer.Start(2500);
    poll_flashforge();
}

void PrinterWebView::start_klipper(const std::string& host)
{
    m_ff_kind = "kl";
    m_ff_ip = host; m_ff_serial.clear(); m_ff_code.clear();
    wxString page = wxString::Format("file://%s/web/flashforge/device.html?kind=kl&ip=%s&name=%s&dark=%d", from_u8(resources_dir()),
                                     from_u8(FlashforgeHost::ip_of(host)), from_u8(m_ff_name), GUI_App::dark_mode() ? 1 : 0);
    load_url(page);
    m_ff_timer.Start(2500);
    poll_flashforge();
}

void PrinterWebView::stop_flashforge()
{
    m_ff_timer.Stop();
    m_ff_ip.clear();
}

void PrinterWebView::run_js(const std::string &script)
{
    if (m_browser) m_browser->RunScript(wxString::FromUTF8(script.c_str()));
}

void PrinterWebView::poll_flashforge()
{
    if (m_ff_ip.empty() || m_browser == nullptr || !IsShownOnScreen()) return;
    if (m_ff_busy->exchange(true)) return; // previous request still running
    std::shared_ptr<std::atomic<bool>> busy = m_ff_busy;
    const std::string kind = m_ff_kind, host = m_ff_ip, serial = m_ff_serial, code = m_ff_code;
    wxWeakRef<PrinterWebView> self(this);
    std::thread([self, busy, kind, host, serial, code]() {
        std::string script, reply, err;
        bool ok = false;
        if (kind == "kl") {
            std::string url = kl_base_url(host) + "/printer/objects/query?webhooks&print_stats&display_status&virtual_sdcard&heater_bed"
                              "&extruder&extruder1&extruder2&extruder3&toolhead";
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

// Buttons on the device page (pause / resume / stop / light) and on the setup page (find printers / connect)
void PrinterWebView::on_fusion_message(const std::string &json)
{
    pt::ptree msg;
    try {
        std::stringstream ss(json);
        pt::read_json(ss, msg);
    } catch (...) { return; }
    const std::string cmd = msg.get<std::string>("command", "");
    wxWeakRef<PrinterWebView> self(this);

    if (cmd == "fusion_ctrl") {
        const std::string action = msg.get<std::string>("action", "");
        const std::string kind = m_ff_kind, host = m_ff_ip, serial = m_ff_serial, code = m_ff_code;
        std::thread([self, action, kind, host, serial, code]() {
            bool ok = false;
            wxString err;
            if (kind == "ff") {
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
            std::string script = "window.fusionCtrlDone && window.fusionCtrlDone(" + std::string(ok ? "true" : "false") + "," + ff_js_string(err) + ")";
            wxTheApp->CallAfter([self, script]() { if (self) self->run_js(script); });
        }).detach();
        return;
    }
    if (cmd == "fusion_ff_discover") {
        std::thread([self]() {
            auto found = FlashforgeHost::discover(2500);
            std::string arr = "[";
            for (const auto &f : found) {
                if (arr.size() > 1) arr += ",";
                arr += "{\"ip\":" + ff_js_string(wxString::FromUTF8(f.ip.c_str())) + ",\"name\":" + ff_js_string(wxString::FromUTF8(f.name.c_str())) +
                       ",\"serial\":" + ff_js_string(wxString::FromUTF8(f.serial.c_str())) + "}";
            }
            arr += "]";
            wxTheApp->CallAfter([self, arr]() { if (self) self->run_js("window.fusionFound && window.fusionFound(" + arr + ")"); });
        }).detach();
        return;
    }
    if (cmd == "fusion_connect") {
        const std::string kind   = msg.get<std::string>("kind", "ff");
        const std::string ip     = boost::trim_copy(msg.get<std::string>("ip", ""));
        const std::string serial = boost::trim_copy(msg.get<std::string>("serial", ""));
        const std::string code   = boost::trim_copy(msg.get<std::string>("code", ""));
        std::thread([self, kind, ip, serial, code]() {
            bool ok = false;
            wxString err;
            if (kind == "ff") {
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
            wxTheApp->CallAfter([self, ok, err, kind, ip, serial, code]() {
                if (!self) return;
                if (!ok) { self->run_js("window.fusionConnectFailed && window.fusionConnectFailed(" + ff_js_string(err) + ")"); return; }
                // save the connection into the printer, then show the live page
                PresetBundle *bundle = wxGetApp().preset_bundle;
                if (bundle) {
                    DynamicPrintConfig &cfg = bundle->printers.get_edited_preset().config;
                    cfg.set_key_value("host_type", new ConfigOptionEnum<PrintHostType>(kind == "ff" ? htFlashforge : htMoonraker));
                    cfg.set_key_value("print_host", new ConfigOptionString(ip));
                    cfg.set_key_value("printhost_user", new ConfigOptionString(kind == "ff" ? serial : ""));
                    cfg.set_key_value("printhost_apikey", new ConfigOptionString(kind == "ff" ? code : ""));
                    const Preset &edited = bundle->printers.get_edited_preset();
                    std::string name = edited.name;
                    if (edited.is_system || edited.is_default) {
                        name = edited.name + " - My printer";
                        for (const char *bad : { "<", ">", "[", "]", ":", "/", "\\", "|", "?", "*", "\"" }) boost::replace_all(name, bad, " ");
                    }
                    if (Tab *tab = wxGetApp().get_tab(Preset::TYPE_PRINTER))
                        tab->save_preset("", false, false, true, name);
                }
                self->run_js("window.fusionConnected && window.fusionConnected()");
                if (wxGetApp().mainframe) wxGetApp().mainframe->fusion_show_device_page(true);
            });
        }).detach();
        return;
    }
    if (cmd == "fusion_open_webui") {
        if (!m_ff_ip.empty()) {
            stop_flashforge();
            load_url(from_u8(kl_base_url(m_ff_ip)));
        }
        return;
    }
}

} // GUI
} // Slic3r
