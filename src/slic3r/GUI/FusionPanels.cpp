#include "FusionPanels.hpp"

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Plater.hpp"
#include "I18N.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/StateColor.hpp"
#include "Widgets/WebView.hpp"
#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Utils.hpp"
#include "slic3r/Utils/Http.hpp"

#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/checkbox.h>
#include <wx/colordlg.h>
#include <wx/dirdlg.h>
#include <wx/stdpaths.h>
#include <wx/dir.h>
#include <wx/filename.h>
#include <wx/uri.h>
#include <wx/weakref.h>
#include <boost/filesystem.hpp>
#include <boost/algorithm/string.hpp>
#include <boost/nowide/fstream.hpp>
#include <thread>
#include "MsgDialog.hpp"
#include "Tab.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "BitmapCache.hpp"
#include "slic3r/Utils/Process.hpp"
#include "libslic3r/Format/bbs_3mf.hpp"
#include <wx/frame.h>
#include <wx/statbmp.h>
#include <wx/timer.h>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/log/trivial.hpp>
#include <ctime>
#include <cstdlib>

namespace fs = boost::filesystem;

namespace Slic3r { namespace GUI {

static bool fusion_opt(const std::string &key, bool def)
{
    AppConfig *cfg = wxGetApp().app_config;
    if (cfg == nullptr || !cfg->has(key)) return def;
    return cfg->get(key) == "1";
}

static const char *MODEL_EXTS[] = {".3mf", ".stl", ".obj", ".step", ".stp", ".amf", ".oltp"};

// ======================================================================================
// Models tab
// ======================================================================================
FusionModelsPanel::FusionModelsPanel(wxWindow *parent)
    : wxPanel(parent, wxID_ANY)
{
    m_sites = {
        {"MakerWorld",    "https://makerworld.com"},
        {"Printables",    "https://www.printables.com"},
        {"Thingiverse",   "https://www.thingiverse.com"},
        {"Thangs",        "https://thangs.com"},
        {"Cults3D",       "https://cults3d.com/en"},
        {"MyMiniFactory", "https://www.myminifactory.com"},
        {"Nexprint",      "https://www.nexprint.com"},
    };
    AppConfig *cfg = wxGetApp().app_config;
    if (cfg && cfg->has("fusion_models_home")) {
        long v = 0;
        if (wxString(cfg->get("fusion_models_home")).ToLong(&v) && v >= 0 && v < (long) m_sites.size()) m_current = (size_t) v;
    }

    SetBackgroundColour(StateColor::darkModeColorFor(*wxWHITE));
    auto *top = new wxBoxSizer(wxVERTICAL);
    auto *bar = new wxBoxSizer(wxHORIZONTAL);
    for (size_t i = 0; i < m_sites.size(); ++i) {
        auto *b = new Button(this, m_sites[i].name);
        b->SetCornerRadius(FromDIP(14));
        b->SetPaddingSize(wxSize(FromDIP(14), FromDIP(5)));
        b->SetFont(Label::Body_13);
        b->Bind(wxEVT_BUTTON, [this, i](wxCommandEvent &) { open_site(i); });
        bar->Add(b, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
        m_site_buttons.push_back(b);
    }
    bar->AddStretchSpacer(1);
    m_status = new wxStaticText(this, wxID_ANY, "");
    m_status->SetFont(Label::Body_12);
    bar->Add(m_status, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
    auto *back = new Button(this, _L("Back"));
    back->SetCornerRadius(FromDIP(14));
    back->SetPaddingSize(wxSize(FromDIP(12), FromDIP(5)));
    back->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { if (m_browser && m_browser->CanGoBack()) m_browser->GoBack(); });
    bar->Add(back, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    auto *latest = new Button(this, _L("Open downloaded model"));
    latest->SetCornerRadius(FromDIP(14));
    latest->SetPaddingSize(wxSize(FromDIP(12), FromDIP(5)));
    latest->SetToolTip(_L("Opens the newest 3MF / STL / STEP file in your Downloads folder"));
    latest->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { open_latest_download(); });
    bar->Add(latest, 0, wxALIGN_CENTER_VERTICAL);
    top->Add(bar, 0, wxEXPAND | wxALL, FromDIP(8));
    SetSizer(top);
    style_buttons();

    // the page loads the first time the tab is shown, so start-up stays fast
    Bind(wxEVT_SHOW, [this](wxShowEvent &e) {
        e.Skip();
        if (e.IsShown() && !m_loaded) CallAfter([this]() { open_site(m_current); });
    });
}

void FusionModelsPanel::style_buttons()
{
    for (size_t i = 0; i < m_site_buttons.size(); ++i) {
        bool sel = i == m_current;
        m_site_buttons[i]->SetBackgroundColor(sel ? StateColor(std::pair{ThemeColor::BrandGreen, (int) StateColor::Normal})
                                                  : StateColor(std::pair{wxColour("#D9D9D9"), (int) StateColor::Hovered},
                                                               std::pair{wxColour("#F0F0F1"), (int) StateColor::Normal}));
        m_site_buttons[i]->SetBorderColor(StateColor(std::pair{sel ? ThemeColor::BrandGreen : wxColour("#F0F0F1"), (int) StateColor::Normal}));
        m_site_buttons[i]->SetTextColor(StateColor(std::pair{sel ? wxColour(255, 255, 254) : wxColour("#262E30"), (int) StateColor::Normal}));
        m_site_buttons[i]->Refresh();
    }
}

void FusionModelsPanel::ensure_browser()
{
    if (m_browser) return;
    m_browser = WebView::CreateWebView(this, "");
    if (m_browser == nullptr) return;
    GetSizer()->Add(m_browser, 1, wxEXPAND);
    Layout();
    m_browser->Bind(wxEVT_WEBVIEW_NAVIGATING, [this](wxWebViewEvent &e) {
        if (is_model_url(e.GetURL())) {
            e.Veto();
            download_and_open(e.GetURL());
        }
    });
    m_browser->Bind(wxEVT_WEBVIEW_NEWWINDOW, [this](wxWebViewEvent &e) {
        // links that open a new window stay in this tab
        if (is_model_url(e.GetURL()))
            download_and_open(e.GetURL());
        else if (!e.GetURL().IsEmpty())
            WebView::LoadUrl(m_browser, e.GetURL());
    });
    m_browser->Bind(wxEVT_WEBVIEW_LOADED, [this](wxWebViewEvent &) { if (m_status) m_status->SetLabel(""); });
}

void FusionModelsPanel::open_site(size_t index)
{
    if (index >= m_sites.size()) return;
    m_current = index;
    m_loaded  = true;
    style_buttons();
    ensure_browser();
    if (m_browser == nullptr) {
        m_status->SetLabel(_L("The web view couldn't start on this computer."));
        return;
    }
    m_status->SetLabel(_L("Loading…"));
    WebView::LoadUrl(m_browser, m_sites[index].url);
}

bool FusionModelsPanel::is_model_url(const wxString &url) const
{
    wxString path = url.Lower();
    int q = path.Find('?');
    if (q != wxNOT_FOUND) path = path.Left(q);
    int h = path.Find('#');
    if (h != wxNOT_FOUND) path = path.Left(h);
    for (const char *ext : MODEL_EXTS)
        if (path.EndsWith(ext)) return true;
    return false;
}

void FusionModelsPanel::download_and_open(const wxString &url)
{
    // file name from the link, kept to safe characters
    wxString name = url;
    int q = name.Find('?'); if (q != wxNOT_FOUND) name = name.Left(q);
    name = wxURI::Unescape(name.AfterLast('/'));
    wxString safe;
    for (wxUniChar c : name) safe += (wxIsalnum(c) || c == '.' || c == '-' || c == '_' || c == ' ') ? c : wxUniChar('_');
    if (safe.IsEmpty()) safe = "model.3mf";
    fs::path dir = fs::temp_directory_path() / "solar3d_fusion_models";
    boost::system::error_code ec;
    fs::create_directories(dir, ec);
    const std::string target = (dir / into_u8(safe)).string();
    m_status->SetLabel(wxString::Format(_L("Downloading %s…"), safe));

    wxWeakRef<FusionModelsPanel> self(this);
    const std::string link = into_u8(url);
    std::thread([self, link, target]() {
        bool ok = false;
        std::string err;
        auto http = Http::get(link);
        http.timeout_connect(10)
            .on_complete([&](std::string body, unsigned) {
                boost::nowide::ofstream f(target, std::ios::binary);
                f.write(body.data(), (std::streamsize) body.size());
                ok = f.good() && !body.empty();
            })
            .on_error([&](std::string, std::string e, unsigned status) { err = e + " (HTTP " + std::to_string(status) + ")"; })
            .perform_sync();
        wxTheApp->CallAfter([self, ok, err, target]() {
            if (!self) return;
            if (!ok) {
                self->m_status->SetLabel(_L("Download failed. Use the site's download button, then \"Open downloaded model\"."));
                return;
            }
            self->m_status->SetLabel("");
            if (wxGetApp().mainframe) wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
            wxGetApp().plater()->load_files(std::vector<std::string>{target}, LoadStrategy::LoadModel | LoadStrategy::LoadConfig, true);
        });
    }).detach();
}

void FusionModelsPanel::open_latest_download()
{
    wxString dir = wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir_Downloads);
    wxString best;
    time_t   best_time = 0;
    wxDir d(dir);
    if (d.IsOpened()) {
        wxString f;
        for (bool more = d.GetFirst(&f, wxEmptyString, wxDIR_FILES); more; more = d.GetNext(&f)) {
            wxString lower = f.Lower();
            bool is_model = false;
            for (const char *ext : MODEL_EXTS) if (lower.EndsWith(ext)) is_model = true;
            if (!is_model) continue;
            wxFileName fn(dir, f);
            time_t t = fn.GetModificationTime().GetTicks();
            if (t > best_time) { best_time = t; best = fn.GetFullPath(); }
        }
    }
    if (best.IsEmpty()) {
        m_status->SetLabel(_L("No 3MF / STL / STEP file in your Downloads folder yet."));
        return;
    }
    if (wxGetApp().mainframe) wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
    wxGetApp().plater()->load_files(std::vector<std::string>{into_u8(best)}, LoadStrategy::LoadModel | LoadStrategy::LoadConfig, true);
}

// ======================================================================================
// Fusion settings tab
// ======================================================================================
static bool s_accent_reset = false; // the last start with a custom colour didn't finish: back to Bambu green

void FusionSettingsPanel::apply_saved_accent()
{
    static bool checked = false;
    AppConfig  *cfg     = wxGetApp().app_config;
    if (cfg == nullptr)
        return;
    std::string hex = cfg->get("fusion_accent");
    try {
        if (!checked) {
            checked = true;
            // Self-heal: "fusion_accent_boot" is set while starting with a custom colour and cleared once the window is up.
            // If it is still set, the last start never finished, so this start uses the default colour.
            if (!hex.empty() && cfg->get("fusion_accent_boot") == "1") {
                BOOST_LOG_TRIVIAL(warning) << "Fusion: the last start with colour " << hex << " didn't finish; using the default colour";
                cfg->set("fusion_accent", "");
                cfg->set("fusion_accent_boot", "0");
                cfg->save();
                hex.clear();
                s_accent_reset = true;
            } else if (!hex.empty()) {
                cfg->set("fusion_accent_boot", "1");
                cfg->save();
            }
        }
        wxColour c;
        if (!hex.empty()) c = wxColour(wxString::FromUTF8(hex.c_str()));
        StateColor::SetAccent(c.IsOk() ? c : wxColour());
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "Fusion: couldn't apply the colour: " << e.what();
        StateColor::SetAccent(wxColour());
    }
}

static boost::filesystem::path restart_note_path() { return boost::filesystem::path(data_dir()) / "fusion_restart.json"; }

void FusionSettingsPanel::on_startup_finished()
{
    AppConfig *cfg = wxGetApp().app_config;
    if (cfg == nullptr)
        return;
    if (cfg->get("fusion_accent_boot") == "1") {
        cfg->set("fusion_accent_boot", "0");
        cfg->save();
    }
    if (s_accent_reset) {
        s_accent_reset = false;
        wxGetApp().CallAfter([]() {
            MessageDialog(wxGetApp().mainframe,
                          _L("Fusion didn't finish starting last time with your interface colour, so it's back to the default green. You can pick a colour again on the Fusion tab."),
                          _L("Interface colour"), wxOK | wxICON_INFORMATION).ShowModal();
        });
    }

    // after "Restart": reopen the project and go back to the Fusion tab
    boost::system::error_code ec;
    const boost::filesystem::path note = restart_note_path();
    if (!boost::filesystem::exists(note, ec))
        return;
    std::string file, orig, single;
    bool restore = false;
    try {
        boost::property_tree::ptree t;
        boost::nowide::ifstream f(note.string());
        boost::property_tree::read_json(f, t);
        file    = t.get<std::string>("file", "");
        orig    = t.get<std::string>("orig", "");
        restore = t.get<bool>("restore", false);
        single  = t.get<std::string>("single_instance", "");
        const long long when = t.get<long long>("time", 0);
        if (std::abs((long long) std::time(nullptr) - when) > 600) file.clear(); // an old note: ignore it
    } catch (...) {}
    boost::filesystem::remove(note, ec);
    if (!single.empty()) {
        cfg->set("single_instance", single);
        cfg->save();
    }
    wxGetApp().CallAfter([file, orig, restore]() {
        MainFrame *mf = wxGetApp().mainframe;
        Plater    *pl = wxGetApp().plater();
        if (pl && !file.empty() && wxFileExists(from_u8(file))) {
            if (restore)
                pl->load_project(from_u8(file), from_u8(orig)); // keeps the original name and the unsaved changes
            else
                pl->load_project(from_u8(file));
        }
        if (mf) mf->fusion_select_settings_tab();
    });
}

void FusionSettingsPanel::restart_fusion()
{
    MainFrame *mf = wxGetApp().mainframe;
    Plater    *pl = wxGetApp().plater();
    AppConfig *cfg = wxGetApp().app_config;
    if (mf == nullptr || pl == nullptr || cfg == nullptr)
        return;

    // the "Restarting" screen
    auto *scr = new wxFrame(nullptr, wxID_ANY, "Solar3D Fusion", wxDefaultPosition, wxSize(mf->FromDIP(380), mf->FromDIP(240)),
                            wxFRAME_NO_TASKBAR | wxSTAY_ON_TOP | wxBORDER_NONE);
    scr->SetBackgroundColour(StateColor::darkModeColorFor(*wxWHITE));
    auto *box = new wxBoxSizer(wxVERTICAL);
    BitmapCache cache;
    if (wxBitmap *logo = cache.load_svg("splash_logo", mf->FromDIP(96), mf->FromDIP(96)))
        box->Add(new wxStaticBitmap(scr, wxID_ANY, *logo), 0, wxALIGN_CENTER | wxTOP, mf->FromDIP(30));
    auto *txt = new wxStaticText(scr, wxID_ANY, _L("Restarting Solar3D Fusion…"));
    txt->SetFont(Label::Head_16);
    txt->SetForegroundColour(StateColor::darkModeColorFor(wxColour("#262E30")));
    box->Add(txt, 0, wxALIGN_CENTER | wxTOP, mf->FromDIP(18));
    scr->SetSizer(box);
    scr->CenterOnScreen();
    scr->Show();
    scr->Refresh();
    scr->Update();

    // the project: reopened as it is; unsaved changes go through a temporary copy
    std::string file, orig;
    bool        restore = false;
    if (!pl->model().objects.empty()) {
        const wxString proj = pl->get_project_filename(".3mf");
        if (!proj.empty() && wxFileExists(proj) && !pl->is_project_dirty()) {
            file = into_u8(proj);
        } else {
            boost::filesystem::path tmp = boost::filesystem::temp_directory_path() / "solar3d_fusion_restart.3mf";
            if (pl->export_3mf(tmp, SaveStrategy::Silence) >= 0) {
                file    = tmp.string();
                orig    = into_u8(proj);
                restore = true;
            }
        }
    }

    // a note for the new copy (a separate file, so this copy saving its settings on exit can't undo it)
    const std::string single = cfg->get("single_instance");
    try {
        boost::property_tree::ptree t;
        t.put("file", file);
        t.put("orig", orig);
        t.put("restore", restore);
        t.put("time", (long long) std::time(nullptr));
        if (single == "true") t.put("single_instance", "true");
        boost::nowide::ofstream f(restart_note_path().string());
        boost::property_tree::write_json(f, t);
    } catch (...) {}
    if (single == "true") {
        // with "one window only" on, the new copy would hand over to this one and quit; the new copy turns it back on
        cfg->set("single_instance", "false");
        cfg->save();
    }

    start_new_slicer(nullptr, false);
    // Close this copy without the "save changes?" questions: the project, its changes and the modified
    // settings are all in the copy the new Fusion opens.
    if (restore || file.empty()) {
        pl->reset_project_dirty_after_save();
        const PrinterTechnology tech = wxGetApp().preset_bundle->printers.get_edited_preset().printer_technology();
        for (Tab *tab : wxGetApp().tabs_list)
            if (tab && tab->supports_printer_technology(tech) && tab->current_preset_is_dirty())
                tab->m_presets->discard_current_changes();
    }
    // give the new copy a moment to show its start-up screen, then close this one
    auto *timer = new wxTimer();
    timer->Bind(wxEVT_TIMER, [timer, scr](wxTimerEvent &) {
        timer->Stop();
        if (MainFrame *m = wxGetApp().mainframe) m->Close(true);
        scr->Destroy();
        wxGetApp().CallAfter([timer]() { delete timer; });
    });
    timer->StartOnce(2500);
}

wxCheckBox *FusionSettingsPanel::add_option(wxWindow *parent, wxBoxSizer *sizer, const wxString &label, const wxString &help,
                                            const std::string &key, bool def)
{
    auto *cb = new wxCheckBox(parent, wxID_ANY, label);
    cb->SetFont(Label::Body_14);
    cb->SetValue(fusion_opt(key, def));
    cb->Bind(wxEVT_CHECKBOX, [key, cb](wxCommandEvent &) {
        if (AppConfig *cfg = wxGetApp().app_config) { cfg->set(key, cb->GetValue() ? "1" : "0"); cfg->save(); }
    });
    sizer->Add(cb, 0, wxTOP, FromDIP(12));
    if (!help.IsEmpty()) {
        auto *h = new wxStaticText(parent, wxID_ANY, help);
        h->SetFont(Label::Body_12);
        h->SetForegroundColour(wxColour("#6B6B6B"));
        sizer->Add(h, 0, wxLEFT | wxTOP, FromDIP(22) / 4 * 4);
    }
    return cb;
}

FusionSettingsPanel::FusionSettingsPanel(wxWindow *parent)
    : wxScrolledWindow(parent, wxID_ANY)
{
    SetScrollRate(0, FromDIP(10));
    SetBackgroundColour(StateColor::darkModeColorFor(*wxWHITE));
    auto *outer = new wxBoxSizer(wxVERTICAL);
    auto *col   = new wxBoxSizer(wxVERTICAL);

    auto heading = [this, col](const wxString &t) {
        auto *s = new wxStaticText(this, wxID_ANY, t);
        s->SetFont(Label::Head_16);
        col->Add(s, 0, wxTOP, FromDIP(24));
    };

    auto *title = new wxStaticText(this, wxID_ANY, _L("Solar3D Fusion settings"));
    title->SetFont(Label::Head_20);
    col->Add(title, 0, wxTOP, FromDIP(8));

    // ---- interface colour ----
    heading(_L("Interface colour"));
    auto *note = new wxStaticText(this, wxID_ANY, _L("Colour for buttons, tabs, switches and highlights."));
    note->SetFont(Label::Body_13);
    col->Add(note, 0, wxTOP, FromDIP(4));
    auto *sw = new wxBoxSizer(wxHORIZONTAL);
    const std::vector<std::pair<wxString, wxString>> swatches = {
        {"Bambu green", "#00AE42"}, {"Solar orange", "#FF7A00"}, {"Sun gold", "#F2B705"}, {"Sky blue", "#1E88E5"},
        {"Purple", "#8E44EC"},      {"Pink", "#E83E8C"},         {"Red", "#E53935"},      {"Teal", "#00A6A6"}};
    for (const auto &s : swatches) {
        auto *b = new Button(this, "");
        b->SetMinSize(wxSize(FromDIP(34), FromDIP(34)));
        b->SetCornerRadius(FromDIP(17));
        wxColour c(s.second);
        if (c == wxColour("#00AE42")) c = wxColour("#00AE43"); // looks the same, but isn't swapped for the accent
        b->SetBackgroundColor(StateColor(std::pair{c, (int) StateColor::Normal}));
        b->SetBorderColor(StateColor(std::pair{wxColour("#262E30"), (int) StateColor::Hovered}, std::pair{c, (int) StateColor::Normal}));
        b->SetToolTip(s.first);
        const wxString hex = s.second;
        b->Bind(wxEVT_BUTTON, [this, hex](wxCommandEvent &) { set_accent(hex); });
        sw->Add(b, 0, wxRIGHT, FromDIP(8));
    }
    auto *custom = new Button(this, _L("Custom…"));
    custom->SetCornerRadius(FromDIP(14));
    custom->SetPaddingSize(wxSize(FromDIP(12), FromDIP(5)));
    custom->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        wxColourData data;
        AppConfig *cfg = wxGetApp().app_config;
        data.SetColour(wxColour(wxString::FromUTF8(cfg && cfg->has("fusion_accent") ? cfg->get("fusion_accent").c_str() : "#00AE42")));
        wxColourDialog dlg(this, &data);
        if (dlg.ShowModal() == wxID_OK) set_accent(dlg.GetColourData().GetColour().GetAsString(wxC2S_HTML_SYNTAX));
    });
    sw->Add(custom, 0, wxALIGN_CENTER_VERTICAL);
    col->Add(sw, 0, wxTOP, FromDIP(10));
    m_accent_note = new wxStaticText(this, wxID_ANY, "");
    m_accent_note->SetFont(Label::Body_12);
    col->Add(m_accent_note, 0, wxTOP, FromDIP(6));

    // ---- restart ----
    heading(_L("Restart"));
    auto *rnote = new wxStaticText(this, wxID_ANY, _L("Restarts Fusion and opens the same project again (unsaved changes included), back on this tab."));
    rnote->SetFont(Label::Body_13);
    col->Add(rnote, 0, wxTOP, FromDIP(4));
    auto *restart = new Button(this, _L("Restart Fusion"));
    restart->SetCornerRadius(FromDIP(14));
    restart->SetPaddingSize(wxSize(FromDIP(14), FromDIP(6)));
    restart->SetBackgroundColor(StateColor(std::pair{wxColour("#1B8844"), (int) StateColor::Pressed},
                                           std::pair{wxColour("#3DCB73"), (int) StateColor::Hovered},
                                           std::pair{wxColour("#00AE42"), (int) StateColor::Normal}));
    restart->SetBorderColor(StateColor(std::pair{wxColour("#00AE42"), (int) StateColor::Normal}));
    restart->SetTextColor(StateColor(std::pair{wxColour("#FFFFFE"), (int) StateColor::Normal}));
    restart->Bind(wxEVT_BUTTON, [](wxCommandEvent &) { wxGetApp().CallAfter([]() { FusionSettingsPanel::restart_fusion(); }); });
    col->Add(restart, 0, wxTOP, FromDIP(10));

    // ---- plates ----
    heading(_L("Plates"));
    add_option(this, col, _L("Ask which printer when adding a plate"),
               _L("Clicking + shows your printers so each plate can be for a different one."), "fusion_ask_plate_printer", true);
    add_option(this, col, _L("Sidebar follows the selected plate"),
               _L("Clicking a plate switches the sidebar to that plate's printer."), "fusion_sync_sidebar", true);
    add_option(this, col, _L("Show empty plates in the preview's plate list"),
               _L("Off: the list next to the preview only shows plates that have parts on them."), "fusion_preview_empty_plates", false);

    // ---- devices ----
    heading(_L("Devices"));
    add_option(this, col, _L("Look for Flashforge printers on the network automatically"),
               _L("The setup page searches as soon as it opens."), "fusion_auto_discover", true);
    add_option(this, col, _L("Klipper printers: show the printer's own web page"),
               _L("Off: the Fusion device page (camera, progress, temperatures). On: Fluidd / Mainsail."), "fusion_kl_webui", false);

    // where Flash Studio is (its network library is used for the Flashforge cloud)
    {
        auto *row = new wxBoxSizer(wxHORIZONTAL);
        auto *lbl = new wxStaticText(this, wxID_ANY, _L("Flash Studio folder (for the Flashforge cloud):"));
        lbl->SetFont(Label::Body_13);
        row->Add(lbl, 0, wxALIGN_CENTER_VERTICAL);
        AppConfig *cfg = wxGetApp().app_config;
        const wxString cur = cfg && !cfg->get("fusion_flashstudio_dir").empty() ? from_u8(cfg->get("fusion_flashstudio_dir")) : _L("found automatically");
        auto *val = new wxStaticText(this, wxID_ANY, cur);
        val->SetFont(Label::Body_13);
        val->SetForegroundColour(wxColour("#6B6B6B"));
        row->Add(val, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
        auto *pick = new Button(this, _L("Choose…"));
        pick->SetCornerRadius(FromDIP(12));
        pick->SetPaddingSize(wxSize(FromDIP(10), FromDIP(4)));
        pick->Bind(wxEVT_BUTTON, [this, val](wxCommandEvent &) {
            wxDirDialog dlg(this, _L("Choose the folder Flash Studio is installed in"), "C:\\Program Files\\Flashforge", wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
            if (dlg.ShowModal() != wxID_OK) return;
            if (AppConfig *c = wxGetApp().app_config) { c->set("fusion_flashstudio_dir", into_u8(dlg.GetPath())); c->save(); }
            val->SetLabel(dlg.GetPath());
            Layout();
        });
        row->Add(pick, 0, wxLEFT, FromDIP(8));
        col->Add(row, 0, wxEXPAND | wxTOP, FromDIP(12));
    }

    // ---- models ----
    heading(_L("Models tab"));
    auto *home_lbl = new wxStaticText(this, wxID_ANY, _L("Site to open first:"));
    home_lbl->SetFont(Label::Body_13);
    col->Add(home_lbl, 0, wxTOP, FromDIP(10));
    auto *home = new wxChoice(this, wxID_ANY);
    for (const char *n : {"MakerWorld", "Printables", "Thingiverse", "Thangs", "Cults3D", "MyMiniFactory", "Nexprint"}) home->Append(n);
    {
        long v = 0;
        AppConfig *cfg = wxGetApp().app_config;
        if (cfg && cfg->has("fusion_models_home")) wxString(cfg->get("fusion_models_home")).ToLong(&v);
        home->SetSelection((int) std::max(0L, std::min(v, 6L)));
    }
    home->Bind(wxEVT_CHOICE, [home](wxCommandEvent &) {
        if (AppConfig *cfg = wxGetApp().app_config) { cfg->set("fusion_models_home", std::to_string(home->GetSelection())); cfg->save(); }
    });
    col->Add(home, 0, wxTOP, FromDIP(4));

    auto *about = new wxStaticText(this, wxID_ANY, _L("Solar3D Fusion is based on Bambu Studio by Bambu Lab (AGPL-3.0)."));
    about->SetFont(Label::Body_12);
    about->SetForegroundColour(wxColour("#6B6B6B"));
    col->Add(about, 0, wxTOP | wxBOTTOM, FromDIP(28));

    outer->Add(col, 0, wxLEFT | wxRIGHT, FromDIP(40));
    SetSizer(outer);
    FitInside();
}

void FusionSettingsPanel::set_accent(const wxString &hex)
{
    wxColour c(hex);
    if (!c.IsOk())
        return;
    const bool is_default = c == wxColour("#00AE42");
    if (AppConfig *cfg = wxGetApp().app_config) {
        cfg->set("fusion_accent", is_default ? "" : into_u8(c.GetAsString(wxC2S_HTML_SYNTAX)));
        cfg->set("fusion_accent_boot", "0");
        cfg->save();
    }
    try {
        StateColor::SetAccent(is_default ? wxColour() : c);
    } catch (...) {
        StateColor::SetAccent(wxColour());
    }
    // repaint later, outside this button's click
    wxGetApp().CallAfter([]() {
        if (wxGetApp().mainframe) wxGetApp().mainframe->Refresh(true);
    });
    if (m_accent_note)
        m_accent_note->SetLabel(_L("Saved. Most of the window updates now; click Restart Fusion to update everything, including the start-up logo."));
}

}} // namespace Slic3r::GUI
