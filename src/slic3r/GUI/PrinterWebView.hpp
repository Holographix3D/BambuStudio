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
#include <wx/stattext.h>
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
    // the printer's picture next to its name (a file in resources/images, as on the Prepare tab)
    void set_device_picture(const std::string &file) { m_ff_picture = file; }
    void run_js(const std::string &script);
    void on_fusion_message(const std::string &json);

private:

    wxWebView* m_browser;
    long m_zoomFactor;
    bool m_health_monitoring_available{false};

    wxTimer     m_ff_timer;
    std::string m_ff_ip, m_ff_serial, m_ff_code, m_ff_dev;
    std::string m_ff_kind{"ff"}, m_ff_name;
    std::string m_ff_picture;
    bool        m_ff_active{false};
    std::shared_ptr<std::atomic<bool>> m_ff_busy;
    void poll_flashforge();
    std::string page_params() const;

    // the bar above the printer's own web page, to get back to the device page
    wxPanel      *m_webui_bar{nullptr};
    wxStaticText *m_webui_label{nullptr};
    wxString      m_webui_url;
    void show_webui_bar(bool show);

    // the printer's camera on the device page (Klipper printers: Moonraker's webcams, the Snapmaker U1's own camera)
    wxTimer     m_cam_timer;
    int         m_cam_gen{0};
    std::string m_cam_mode;   // "" (looking), "stream", "frames", "none"
    std::string m_cam_url, m_cam_pw, m_cam_salt, m_cam_sn, m_cam_base, m_cam_ip;
    int         m_cam_iterations{0};
    bool        m_cam_monitor{false}; // the U1's camera, turned on with camera.start_monitor
    long long   m_cam_started{0};
    int         m_cam_fails{0};
    std::shared_ptr<std::atomic<bool>> m_cam_busy;
    void start_camera();
    void stop_camera();
    void poll_camera();
    void send_camera_state();

    // DECLARE_EVENT_TABLE()
};

} // GUI
} // Slic3r

#endif /* slic3r_Tab_hpp_ */
