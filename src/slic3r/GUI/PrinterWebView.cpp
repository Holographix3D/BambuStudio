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

// ---------- Solar3D Fusion: Flashforge AD5X / 5M live status ----------
void PrinterWebView::start_flashforge(const std::string& ip, const std::string& serial, const std::string& check_code)
{
    m_ff_ip = ip; m_ff_serial = serial; m_ff_code = check_code;
    wxString page = wxString::Format("file://%s/web/flashforge/index.html?ip=%s", from_u8(resources_dir()), from_u8(ip));
    load_url(page);
    m_ff_timer.Start(3000);
    poll_flashforge();
}

void PrinterWebView::stop_flashforge()
{
    m_ff_timer.Stop();
    m_ff_ip.clear();
}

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

void PrinterWebView::poll_flashforge()
{
    if (m_ff_ip.empty() || m_browser == nullptr || !IsShownOnScreen()) return;
    if (m_ff_busy->exchange(true)) return; // previous request still running
    std::shared_ptr<std::atomic<bool>> busy = m_ff_busy;
    std::string url  = FlashforgeHost::detail_url(m_ff_ip);
    std::string body = FlashforgeHost::detail_body(m_ff_serial, m_ff_code);
    bool missing = m_ff_serial.empty() || m_ff_code.empty();
    wxWeakRef<PrinterWebView> self(this);
    std::thread([self, busy, url, body, missing]() {
        std::string script;
        if (missing) {
            script = "window.ffError && window.ffError(" + ff_js_string(_L("Add the printer's serial number and check code in the printer connection settings.")) + ")";
        } else {
            std::string reply; std::string err; bool ok = false;
            auto http = Http::post(url);
            http.header("Content-Type", "application/json")
                .set_post_body(body)
                .timeout_connect(4)
                .timeout_max(8)
                .on_complete([&](std::string b, unsigned) { reply = b; ok = true; })
                .on_error([&](std::string b, std::string e, unsigned) { err = e; })
                .perform_sync();
            wxString msg;
            if (ok && FlashforgeHost::reply_ok(reply, msg))
                script = "window.ffUpdate && window.ffUpdate(" + reply + ")";
            else
                script = "window.ffError && window.ffError(" + ff_js_string(ok ? msg : wxString::FromUTF8(("Can't reach the printer: " + err).c_str())) + ")";
        }
        wxTheApp->CallAfter([self, busy, script]() {
            busy->store(false);
            if (self && self->m_browser) self->m_browser->RunScript(wxString::FromUTF8(script.c_str()));
        });
    }).detach();
}

} // GUI
} // Slic3r
