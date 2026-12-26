#ifndef slic3r_FusionPanels_hpp_
#define slic3r_FusionPanels_hpp_

// Solar3D Fusion: the "Models" tab (model sites in one place, downloads open in Fusion)
// and the "Fusion" settings tab (interface colour and Fusion options).

#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/webview.h>
#include <wx/timer.h>
#include <wx/bmpbuttn.h>
#include <vector>
#include <string>
#include <functional>

class wxBoxSizer;
class wxStaticText;
class wxCheckBox;
class Button;

namespace Slic3r { namespace GUI {

class FusionNavItem;

class FusionModelsPanel : public wxPanel
{
public:
    explicit FusionModelsPanel(wxWindow *parent);
    ~FusionModelsPanel() override;
    void open_site(size_t index);
    // the site list and options changed on the Fusion tab
    void reload_settings();
    // light / dark mode changed
    void refresh_theme();

    struct SiteInfo { std::string id; wxString name; wxString url; wxColour colour; };
    static const std::vector<SiteInfo> &all_sites();
    static std::string  home_site_id();             // the site the tab opens with
    static bool         site_shown(const std::string &id);
    static std::string  download_folder();          // where models from the sites go
    static void         clear_site_sign_ins();      // forgets the sites' sign-ins (cookies) for every site

private:
    std::vector<SiteInfo>        m_sites;          // the sites shown in the list
    std::vector<FusionNavItem *> m_items;
    std::vector<wxWebView *>     m_views;          // one per site in m_sites, made when the site is first opened
    std::vector<size_t>          m_recent;         // most recently used first (the oldest views are closed)
    wxPanel        *m_nav{nullptr};
    wxPanel        *m_line{nullptr};
    wxBoxSizer     *m_nav_sizer{nullptr};
    wxPanel        *m_content{nullptr};
    wxBoxSizer     *m_content_sizer{nullptr};
    wxPanel        *m_toolbar{nullptr};
    wxBitmapButton *m_back{nullptr}, *m_forward{nullptr}, *m_reload{nullptr}, *m_browser_btn{nullptr};
    wxStaticText   *m_title{nullptr};
    wxStaticText   *m_status{nullptr};
    wxTimer         m_login_timer;
    int             m_mw_tries{0};    // failed automatic MakerWorld sign-ins in a row
    int             m_ticks{0};
    int             m_dark{-1};       // the mode the tab was drawn for
    int             m_mw_login{-1};   // MakerWorld: signed in to the Bambu account when the page was loaded (-1: not loaded)
    bool            m_loaded{false};
    size_t          m_current{0};

    void       build_nav();
    void       fetch_site_icons();
    wxWebView *ensure_view(size_t index);
    void       show_view(size_t index);
    void       update_toolbar();
    void       load_makerworld(wxWebView *view, bool login);
    bool       is_model_url(const wxString &url) const;
    void       download_and_open(const wxString &url);
    void       open_downloaded(const std::string &path);
    void       open_latest_download();
    void       set_status(const wxString &text);
    wxWebView *current_view() const;
};

class FusionSettingsPanel : public wxScrolledWindow
{
public:
    explicit FusionSettingsPanel(wxWindow *parent);
    // read the saved accent colour and apply it (called at start-up)
    static void apply_saved_accent();
    // called once the main window is up: the start with the saved colour worked; reopens the project after a restart
    static void on_startup_finished();
    // saves the project for the restart, starts a new Fusion and closes this one
    static void restart_fusion();
    // light / dark mode changed: draws the page again in the right colours
    void refresh_theme();

private:
    int  m_dark{-1};
    void build();
    wxStaticText *m_accent_note{nullptr};
    void set_accent(const wxString &hex);
    // a card (rounded box) with a heading; its content goes in the returned sizer
    wxBoxSizer *add_card(wxBoxSizer *column, const wxString &title, const wxString &subtitle, wxWindow **card_out);
    // a row with a label, a short help line and an on/off switch saved under key
    void add_option(wxWindow *card, wxBoxSizer *sizer, const wxString &label, const wxString &help, const std::string &key, bool def,
                    std::function<void(bool)> on_change = nullptr);
    void models_changed();
};

}} // namespace Slic3r::GUI

#endif
