#ifndef slic3r_FusionPanels_hpp_
#define slic3r_FusionPanels_hpp_

// Solar3D Fusion: the "Models" tab (model sites in one place, downloads open in Fusion)
// and the "Fusion" settings tab (interface colour and Fusion options).

#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/webview.h>
#include <vector>
#include <string>

class wxBoxSizer;
class wxStaticText;
class wxCheckBox;
class Button;

namespace Slic3r { namespace GUI {

class FusionModelsPanel : public wxPanel
{
public:
    explicit FusionModelsPanel(wxWindow *parent);
    void open_site(size_t index);

private:
    struct Site { wxString name; wxString url; };
    std::vector<Site>    m_sites;
    std::vector<Button*> m_site_buttons;
    wxWebView           *m_browser{nullptr};
    wxStaticText        *m_status{nullptr};
    bool                 m_loaded{false};
    size_t               m_current{0};

    void ensure_browser();
    bool is_model_url(const wxString &url) const;
    void download_and_open(const wxString &url);
    void open_latest_download();
    void style_buttons();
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

private:
    wxStaticText *m_accent_note{nullptr};
    void set_accent(const wxString &hex);
    wxCheckBox *add_option(wxWindow *parent, wxBoxSizer *sizer, const wxString &label, const wxString &help, const std::string &key, bool def);
};

}} // namespace Slic3r::GUI

#endif
