#ifndef slic3r_PrinterWebView_hpp_
#define slic3r_PrinterWebView_hpp_


#include "wx/artprov.h"
#include "wx/cmdline.h"
#include "wx/notifmsg.h"
#include "wx/settings.h"
#include "wx/webview.h"

#if wxUSE_WEBVIEW_EDGE
#include "wx/msw/webview_edge.h"
#endif

#include "wx/webviewarchivehandler.h"
#include "wx/webviewfshandler.h"
#include "wx/numdlg.h"
#include "wx/infobar.h"
#include "wx/filesys.h"
#include "wx/fs_arc.h"
#include "wx/timer.h"
#include <atomic>
#include <memory>
#include <string>
#include "wx/fs_mem.h"
#include "wx/stdpaths.h"
#include <wx/panel.h>
#include <wx/tbarbase.h>
#include "wx/textctrl.h"
#include <wx/timer.h>

#include "Widgets/WebViewWatcher.hpp"

namespace Slic3r {
namespace GUI {


class PrinterWebView : public wxPanel {
public:
    PrinterWebView(wxWindow *parent, const wxString &view_name = "DevicePage",
                   WebViewProtectionMode mode = WebViewProtectionMode::DiagnosticsOnly);
    virtual ~PrinterWebView();

    void load_url(const wxString& url);
    wxWebView* GetWebView() const { return m_browser; }
    bool IsHealthMonitoringAvailable() const { return m_health_monitoring_available; }
    void UpdateState();
    void OnClose(wxCloseEvent& evt);

    // Solar3D Fusion: built-in Device page for Flashforge AD5X / 5M (stock firmware has no web page)
    void start_flashforge(const std::string& ip, const std::string& serial, const std::string& check_code);
    void start_klipper(const std::string& host); // Snapmaker U1 and other Klipper printers
    void start_ffcloud(const std::string& dev_id, const std::string& serial); // Flashforge through the cloud
    void stop_flashforge();
    // the page's address parameters for the colour theme: "&dark=1&accent=00AE42"
    static std::string theme_params();
    void set_device_name(const std::string &name) { m_ff_name = name; }
    void run_js(const std::string &script);
    void on_fusion_message(const std::string &json);

private:

    wxWebView* m_browser;
    long m_zoomFactor;
    bool m_health_monitoring_available{false};

    wxTimer     m_ff_timer;
    std::string m_ff_ip, m_ff_serial, m_ff_code, m_ff_dev;
    std::string m_ff_kind{"ff"}, m_ff_name;
    bool        m_ff_active{false};
    std::shared_ptr<std::atomic<bool>> m_ff_busy;
    void poll_flashforge();

    // DECLARE_EVENT_TABLE()
};

} // GUI
} // Slic3r

#endif /* slic3r_Tab_hpp_ */
