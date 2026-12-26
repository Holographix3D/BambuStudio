#ifndef slic3r_GUI_WebView_hpp_
#define slic3r_GUI_WebView_hpp_

#include <optional>
#include <functional>
#include <string>
#include <vector>

#include <wx/webview.h>

#include "WebViewWatcher.hpp"

class WebView
{
public:
    // Creation.
    static wxWebView *CreateWebView(
        wxWindow *parent, wxString const &url, wxString const &name = wxEmptyString,
        Slic3r::GUI::WebViewProtectionMode mode = Slic3r::GUI::WebViewProtectionMode::DiagnosticsOnly);
    static std::optional<Slic3r::GUI::WebViewWatcher::Fault> CreationFault(wxWebView *webView);
    static bool ValidateLocalTarget(wxWebView *webView, const wxString &url);

    // Page operations.
    static void LoadUrl(wxWebView * webView, wxString const &url);
    static bool RunScript(wxWebView *webView, wxString const &msg, bool force_execute = false);

    // Ready watchdog.
    static void StartReadyWatchdog(wxWebView *webView);
    static void CancelReadyWatchdog(wxWebView *webView);
    static bool NotifyReady(wxWebView *webView);
    static void SetReadyWatchdogPaused(wxWebView *webView, bool paused);

    // Recovery.
    static void CancelRecovery(wxWebView *webView);
    static void RecreateAll();

    // Re-apply the "enable_webview_devtools" preference to every live webview,
    // so toggling it in Preferences takes effect without restarting Studio.
    static void ApplyDevToolsSetting();

    // Cookies.
    // Remove WebView cookies named "token" on domains containing "bambulab".
    // Windows: WebView2 CookieManager; macOS: WKHTTPCookieStore (default data store).
    static void ClearBambulabTokenCookies();
    // Solar3D Fusion: removes the cookies of these sites (and their subdomains), e.g. {"printables.com"}
    static void ClearSiteCookies(const std::vector<std::string> &domains);
    // Solar3D Fusion: sites that only sign in "until the browser closes" stay signed in: their session cookies
    // are kept for half a year (the site can still end the sign-in itself)
    static void KeepSiteSignIns(wxWebView *webView, const std::vector<std::string> &domains);

    // Backend setup.
    static wxString BuildEdgeUserDataPath();

    // Solar3D Fusion
    // lets the new copy started by a restart use this copy's web data folder (so sign-ins stay)
    static void ReleaseUserDataLock();
    // sign-in pop-ups (window.open with a size, an empty page, sign-in addresses) open as real pop-up windows
    static void AllowPopups(wxWebView *webView, bool allow);
    // true when the new-window request for this address was opened as a pop-up (the page owner then leaves it alone)
    static bool TookPopup(wxWebView *webView, const wxString &url);
    // downloads: redirect(suggested path) gives the path to save to, or "" for WebView2's own download;
    // done(path, ok) is called when a redirected download ends
    static void WatchDownloads(wxWebView *webView, std::function<wxString(const wxString &)> redirect,
                               std::function<void(const wxString &, bool)> done);
};

#endif // !slic3r_GUI_WebView_hpp_
