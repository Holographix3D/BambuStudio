#include "FusionPanels.hpp"

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Plater.hpp"
#include "I18N.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/CheckBox.hpp"
#include "Widgets/ComboBox.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/StateColor.hpp"
#include "Widgets/StaticBox.hpp"
#include "Widgets/SwitchButton.hpp"
#include "Widgets/WebView.hpp"
#include "libslic3r/AppConfig.hpp"
#include "libslic3r_version.h"
#include "GLCanvas3D.hpp"
#include "Notebook.hpp"
#include "libslic3r/Utils.hpp"
#include "slic3r/Utils/Http.hpp"

#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/wrapsizer.h>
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
#include <functional>
#include <algorithm>
#include <map>
#include <wx/dcbuffer.h>
#include <wx/bmpbuttn.h>
#include "wxExtensions.hpp"
#include "WebViewSecurity.hpp"
#include "slic3r/Utils/NetworkAgent.hpp"
#include "libslic3r/miniz_extension.hpp"

namespace fs = boost::filesystem;

namespace Slic3r { namespace GUI {

static bool fusion_opt(const std::string &key, bool def)
{
    AppConfig *cfg = wxGetApp().app_config;
    if (cfg == nullptr || !cfg->has(key)) return def;
    return cfg->get(key) == "1";
}

static const char *MODEL_EXTS[] = {".3mf", ".stl", ".obj", ".step", ".stp", ".amf", ".oltp"};

// The colours of the Models and Fusion tabs. They are deliberately not in StateColor's light/dark tables: the app's
// recolouring pass swaps the colours it knows, which turned light text black in dark mode. The tabs redraw themselves.
static wxColour fusion_page_bg() { return wxGetApp().dark_mode() ? wxColour("#2B2B2F") : wxColour("#F2F3F5"); }
static wxColour fusion_card_bg() { return wxGetApp().dark_mode() ? wxColour("#37373D") : wxColour("#FEFEFE"); }
static wxColour fusion_nav_bg() { return wxGetApp().dark_mode() ? wxColour("#2B2B2F") : wxColour("#FEFEFE"); }
static wxColour fusion_line() { return wxGetApp().dark_mode() ? wxColour("#4A4A52") : wxColour("#E3E5E9"); }
static wxColour fusion_text() { return wxGetApp().dark_mode() ? wxColour("#F3F3F5") : wxColour("#252D2F"); }
static wxColour fusion_muted() { return wxGetApp().dark_mode() ? wxColour("#B9BCC0") : wxColour("#666A6D"); }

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

// ======================================================================================
// Models tab
// ======================================================================================

const std::vector<FusionModelsPanel::SiteInfo> &FusionModelsPanel::all_sites()
{
    static const std::vector<SiteInfo> sites = {
        {"makerworld",    "MakerWorld",    "", wxColour("#00AE42")}, // Bambu's own MakerWorld page, as on the Home tab
        {"printables",    "Printables",    "https://www.printables.com", wxColour("#FA6831")},
        {"thingiverse",   "Thingiverse",   "https://www.thingiverse.com", wxColour("#248BFB")},
        {"thangs",        "Thangs",        "https://thangs.com", wxColour("#6B5BFF")},
        {"cults3d",       "Cults3D",       "https://cults3d.com/en", wxColour("#9B59B6")},
        {"myminifactory", "MyMiniFactory", "https://www.myminifactory.com", wxColour("#34495E")},
        {"nexprint",      "Nexprint",      "https://www.nexprint.com", wxColour("#E91E63")},
    };
    return sites;
}

std::string FusionModelsPanel::home_site_id()
{
    AppConfig *cfg = wxGetApp().app_config;
    std::string v  = cfg ? cfg->get("fusion_models_home") : "";
    // older settings kept the site's place in the list
    if (!v.empty() && std::all_of(v.begin(), v.end(), [](char c) { return isdigit((unsigned char) c) != 0; })) {
        const size_t i = (size_t) std::atoi(v.c_str());
        v = i < all_sites().size() ? all_sites()[i].id : "";
    }
    return v.empty() ? "makerworld" : v;
}

bool FusionModelsPanel::site_shown(const std::string &id)
{
    AppConfig *cfg = wxGetApp().app_config;
    if (cfg == nullptr || !cfg->has("fusion_models_hidden")) return true;
    std::vector<std::string> hidden;
    boost::split(hidden, cfg->get("fusion_models_hidden"), boost::is_any_of(","));
    return std::find(hidden.begin(), hidden.end(), id) == hidden.end();
}

std::string FusionModelsPanel::download_folder()
{
    AppConfig  *cfg = wxGetApp().app_config;
    std::string dir = cfg ? cfg->get("fusion_models_folder") : "";
    if (dir.empty())
        dir = into_u8(wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir_Downloads)) + "/Solar3D Fusion models";
    boost::system::error_code ec;
    fs::create_directories(fs::path(dir), ec);
    return dir;
}

static const std::vector<std::string> &site_domains()
{
    static const std::vector<std::string> d = {"printables.com", "prusa3d.com", "thingiverse.com", "makerbot.com", "ultimaker.com", "thangs.com",
                                               "cults3d.com", "myminifactory.com", "nexprint.com", "elegoo.com"};
    return d;
}

void FusionModelsPanel::clear_site_sign_ins()
{
    // the Models tab's sites (MakerWorld keeps the Bambu account sign-in, which the Home tab manages)
    if (MainFrame *mf = wxGetApp().mainframe)
        if (mf->m_fusion_models)
            for (wxWebView *v : mf->m_fusion_models->m_views)
                if (v) WebView::RunScript(v, "try{localStorage.clear();sessionStorage.clear();}catch(e){}");
    WebView::ClearSiteCookies(site_domains());
}

// ---- the sites' own logos: the icon each site publishes for browser tabs and bookmarks, saved after the first time ----
static fs::path site_icon_path(const std::string &id) { return fs::path(data_dir()) / "fusion_site_icons" / (id + ".png"); }

static const wxImage &site_icon(const std::string &id)
{
    static std::map<std::string, wxImage> cache;
    auto it = cache.find(id);
    if (it != cache.end() && it->second.IsOk()) return it->second;
    wxImage    &img  = cache[id];
    const wxString file = from_u8(site_icon_path(id).string());
    if (wxFileExists(file)) {
        wxLogNull quiet;
        img.LoadFile(file, wxBITMAP_TYPE_PNG);
        if (img.IsOk() && !img.HasAlpha()) img.InitAlpha();
    }
    return img;
}

// one entry of the site list on the left, drawn like the Home tab's menu
class FusionNavItem : public wxPanel
{
public:
    FusionNavItem(wxWindow *parent, const wxString &label, const wxColour &badge, const wxString &icon_name, std::function<void()> on_click,
                  const std::string &site_id = "")
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxBORDER_NONE)
        , m_label(label), m_badge(badge), m_icon_name(icon_name), m_site(site_id), m_click(std::move(on_click))
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, FromDIP(44)));
        SetCursor(wxCursor(wxCURSOR_HAND));
        Bind(wxEVT_PAINT, &FusionNavItem::on_paint, this);
        Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent &) { m_hover = true; Refresh(); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent &) { m_hover = false; Refresh(); });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent &) { if (m_click) m_click(); });
    }
    void set_selected(bool sel) { if (m_sel != sel) { m_sel = sel; Refresh(); } }
    // the width the row needs for its whole label (in bold, as when it's selected)
    int full_width()
    {
        int w = 0, h = 0;
        GetTextExtent(m_label, &w, &h, nullptr, nullptr, &Label::Head_14);
        return FromDIP(8 + 12 + 24 + 12) + w + FromDIP(12 + 8);
    }

private:
    wxString              m_label;
    wxColour              m_badge;
    wxString              m_icon_name;
    std::string           m_site;
    std::function<void()> m_click;
    bool                  m_sel{false}, m_hover{false};
    wxBitmap              m_logo;

    static wxColour mix(const wxColour &a, const wxColour &b, double t)
    {
        return wxColour((unsigned char) (a.Red() + (b.Red() - a.Red()) * t), (unsigned char) (a.Green() + (b.Green() - a.Green()) * t),
                        (unsigned char) (a.Blue() + (b.Blue() - a.Blue()) * t));
    }

    void on_paint(wxPaintEvent &)
    {
        wxAutoBufferedPaintDC dc(this);
        const bool     dark   = wxGetApp().dark_mode();
        const wxColour bg     = GetParent()->GetBackgroundColour();
        const wxColour accent = StateColor::CurrentAccent().IsOk() ? StateColor::CurrentAccent() : ThemeColor::BrandGreen;
        dc.SetBackground(wxBrush(bg));
        dc.Clear();
        const wxSize sz = GetClientSize();
        const int    pad = FromDIP(8);
        if (m_sel || m_hover) {
            const wxColour fill = m_sel ? mix(accent, bg, dark ? 0.72 : 0.86) : (dark ? wxColour("#3E3E45") : wxColour("#F2F3F5"));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(fill));
            dc.DrawRoundedRectangle(pad, FromDIP(2), sz.x - 2 * pad, sz.y - FromDIP(4), FromDIP(8));
        }
        int x = pad + FromDIP(12);
        const int icon = FromDIP(24);
        const int y0   = (sz.y - icon) / 2;
        if (!m_icon_name.empty()) {
            const wxBitmap bmp = create_scaled_bitmap(into_u8(m_icon_name), this, 20, false,
                                                      into_u8((m_sel ? accent : fusion_text()).GetAsString(wxC2S_HTML_SYNTAX)));
            dc.DrawBitmap(bmp, x + (icon - bmp.GetWidth()) / 2, (sz.y - bmp.GetHeight()) / 2, true);
        } else if (!m_site.empty() && site_icon(m_site).IsOk()) {
            // the site's logo; one with see-through edges gets a white tile, so dark logos show in dark mode too
            const wxImage &logo = site_icon(m_site);
            const bool     full = !logo.HasAlpha() || logo.GetAlpha(logo.GetWidth() / 2, 1) > 200;
            const int      px   = full ? icon : icon - FromDIP(4);
            if (!full) {
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(*wxWHITE_BRUSH);
                dc.DrawRoundedRectangle(x, y0, icon, icon, FromDIP(6));
            }
            if (!m_logo.IsOk() || m_logo.GetWidth() != px) m_logo = wxBitmap(logo.Scale(px, px, wxIMAGE_QUALITY_HIGH));
            dc.DrawBitmap(m_logo, x + (icon - px) / 2, y0 + (icon - px) / 2, true);
        } else {
            // a coloured badge with the site's first letter
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(m_badge));
            dc.DrawRoundedRectangle(x, y0, icon, icon, FromDIP(6));
            wxFont f = Label::Head_13;
            dc.SetFont(f);
            dc.SetTextForeground(*wxWHITE);
            const wxString letter = m_label.Left(1).Upper();
            const wxSize   ts     = dc.GetTextExtent(letter);
            dc.DrawText(letter, x + (icon - ts.x) / 2, y0 + (icon - ts.y) / 2);
        }
        x += icon + FromDIP(12);
        dc.SetFont(m_sel ? Label::Head_14 : Label::Body_14);
        dc.SetTextForeground(m_sel ? (dark ? mix(accent, *wxWHITE, 0.35) : mix(accent, *wxBLACK, 0.15)) : fusion_text());
        const wxString text = wxControl::Ellipsize(m_label, dc, wxELLIPSIZE_END, std::max(FromDIP(20), sz.x - x - FromDIP(12)));
        const wxSize ts = dc.GetTextExtent(text);
        dc.DrawText(text, x, (sz.y - ts.y) / 2);
    }
};

void FusionModelsPanel::fetch_site_icons()
{
    std::vector<std::pair<std::string, std::string>> want; // id, address of the site
    for (const SiteInfo &s : all_sites())
        if (!site_icon(s.id).IsOk()) want.emplace_back(s.id, s.id == "makerworld" ? "makerworld.com" : into_u8(s.url.AfterFirst('/').AfterFirst('/').BeforeFirst('/')));
    if (want.empty()) return;
    boost::system::error_code ec;
    fs::create_directories(site_icon_path("x").parent_path(), ec);
    wxWeakRef<FusionModelsPanel> self(this);
    std::thread([self, want]() {
        bool any = false;
        for (const auto &w : want) {
            std::string body;
            auto        http = Http::get("https://www.google.com/s2/favicons?domain=" + w.second + "&sz=128");
            http.timeout_connect(8).timeout_max(15)
                .on_complete([&](std::string b, unsigned status) { if (status == 200) body = std::move(b); })
                .on_error([](std::string, std::string, unsigned) {})
                .perform_sync();
            if (body.size() < 100 || body.compare(0, 4, "\x89PNG") != 0) continue;
            boost::nowide::ofstream f(site_icon_path(w.first).string(), std::ios::binary);
            f.write(body.data(), (std::streamsize) body.size());
            any = any || f.good();
        }
        if (any)
            wxTheApp->CallAfter([self]() {
                if (self && self->m_nav) self->m_nav->Refresh(true);
                if (self) for (FusionNavItem *i : self->m_items) i->Refresh();
            });
    }).detach();
}

FusionModelsPanel::FusionModelsPanel(wxWindow *parent)
    : wxPanel(parent, wxID_ANY)
{
    const wxColour bg = fusion_nav_bg();
    SetBackgroundColour(bg);
    auto *top = new wxBoxSizer(wxHORIZONTAL);

    // ---- the site list on the left, like the Home tab's menu ----
    m_nav = new wxPanel(this);
    m_nav->SetBackgroundColour(bg);
    m_nav->SetMinSize(wxSize(FromDIP(210), -1));
    m_nav_sizer = new wxBoxSizer(wxVERTICAL);
    m_nav->SetSizer(m_nav_sizer);
    top->Add(m_nav, 0, wxEXPAND);
    m_line = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(1, -1));
    top->Add(m_line, 0, wxEXPAND);

    // ---- the site, with a slim toolbar above it ----
    m_content = new wxPanel(this);
    m_content->SetBackgroundColour(bg);
    m_content_sizer = new wxBoxSizer(wxVERTICAL);
    m_content->SetSizer(m_content_sizer);
    m_toolbar = new wxPanel(m_content);
    m_toolbar->SetBackgroundColour(bg);
    auto *tb = new wxBoxSizer(wxHORIZONTAL);
    auto make_btn = [this](const std::string &icon, const wxString &tip) {
        auto *b = new wxBitmapButton(m_toolbar, wxID_ANY, create_scaled_bitmap(icon, this, 16), wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
        b->SetToolTip(tip);
        b->SetMinSize(wxSize(FromDIP(28), FromDIP(28)));
        return b;
    };
    m_back        = make_btn("mall_control_back", _L("Back"));
    m_forward     = make_btn("mall_control_forward", _L("Forward"));
    m_reload      = make_btn("mall_control_refresh", _L("Reload"));
    m_browser_btn = make_btn("open_in_browser", _L("Open this page in your browser"));
    m_back->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { if (wxWebView *v = current_view()) if (v->CanGoBack()) v->GoBack(); });
    m_forward->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { if (wxWebView *v = current_view()) if (v->CanGoForward()) v->GoForward(); });
    m_reload->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { if (wxWebView *v = current_view()) v->Reload(); });
    m_browser_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        if (wxWebView *v = current_view()) {
            const wxString url = v->GetCurrentURL();
            if (url.StartsWith("http")) wxLaunchDefaultBrowser(url);
        }
    });
    m_title = new wxStaticText(m_toolbar, wxID_ANY, "");
    m_title->SetFont(Label::Head_14);
    m_status = new wxStaticText(m_toolbar, wxID_ANY, "");
    m_status->SetFont(Label::Body_12);
    tb->Add(m_back, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
    tb->Add(m_forward, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    tb->Add(m_reload, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    tb->Add(m_title, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
    tb->Add(m_status, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(12));
    tb->Add(m_browser_btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
    m_toolbar->SetSizer(tb);
    m_content_sizer->Add(m_toolbar, 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));
    top->Add(m_content, 1, wxEXPAND);
    SetSizer(top);

    refresh_theme();
    update_toolbar();

    // MakerWorld: when the Bambu account signs in or out, the page follows (as on the Home tab)
    m_login_timer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        // every 20 s while the tab is open: the sites' sign-ins are kept for the next start
        if (IsShownOnScreen() && ++m_ticks % 10 == 0 && m_current < m_sites.size() && m_sites[m_current].id != "makerworld")
            WebView::KeepSiteSignIns(current_view(), site_domains());
        if (!IsShownOnScreen() || m_current >= m_sites.size() || m_sites[m_current].id != "makerworld" || m_mw_login < 0) return;
        NetworkAgent *agent = wxGetApp().getAgent();
        const int     now   = agent && agent->is_user_login() ? 1 : 0;
        if (now != m_mw_login && m_mw_tries < 3)
            if (wxWebView *v = m_current < m_views.size() ? m_views[m_current] : nullptr) load_makerworld(v, now == 1);
    }, m_login_timer.GetId());
    m_login_timer.Start(2000);

    // the first site loads when the tab is first shown, so start-up stays fast
    Bind(wxEVT_SHOW, [this](wxShowEvent &e) {
        e.Skip();
        if (!e.IsShown()) return;
        CallAfter([this]() {
            refresh_theme();
            m_mw_tries = 0;
            if (!m_loaded) open_site(m_current);
        });
    });
}

FusionModelsPanel::~FusionModelsPanel() { m_login_timer.Stop(); }

void FusionModelsPanel::refresh_theme()
{
    const int dark = wxGetApp().dark_mode() ? 1 : 0;
    if (dark == m_dark) return;
    m_dark = dark;
    const wxColour bg = fusion_nav_bg();
    for (wxWindow *w : {(wxWindow *) this, (wxWindow *) m_nav, (wxWindow *) m_content, (wxWindow *) m_toolbar, (wxWindow *) m_title, (wxWindow *) m_status})
        w->SetBackgroundColour(bg);
    m_line->SetBackgroundColour(fusion_line());
    m_title->SetForegroundColour(fusion_text());
    m_status->SetForegroundColour(fusion_muted());
    const std::string on  = into_u8(fusion_text().GetAsString(wxC2S_HTML_SYNTAX));
    const std::string off = dark ? "#6A6A72" : "#C4C6CA";
    const std::pair<wxBitmapButton *, const char *> btns[] = {
        {m_back, "mall_control_back"}, {m_forward, "mall_control_forward"}, {m_reload, "mall_control_refresh"}, {m_browser_btn, "open_in_browser"}};
    for (const auto &b : btns) {
        b.first->SetBackgroundColour(bg);
        b.first->SetBitmap(create_scaled_bitmap(b.second, this, 16, false, on));
        b.first->SetBitmapDisabled(create_scaled_bitmap(b.second, this, 16, false, off));
    }
    build_nav();
    Layout();
    Refresh(true);
}

void FusionModelsPanel::build_nav()
{
    // the shown sites, with the views already made kept for the same sites
    std::vector<wxWebView *> old_views = m_views;
    std::vector<SiteInfo>    old_sites = m_sites;
    const std::string        current   = m_current < m_sites.size() ? m_sites[m_current].id : home_site_id();
    m_sites.clear();
    for (const SiteInfo &s : all_sites())
        if (site_shown(s.id)) m_sites.push_back(s);
    if (m_sites.empty()) m_sites.push_back(all_sites().front());
    m_views.assign(m_sites.size(), nullptr);
    for (size_t i = 0; i < old_sites.size(); ++i) {
        size_t j = 0;
        while (j < m_sites.size() && m_sites[j].id != old_sites[i].id) ++j;
        if (j < m_sites.size()) m_views[j] = old_views[i];
        else if (old_views[i]) { m_content_sizer->Detach(old_views[i]); old_views[i]->Destroy(); }
    }
    m_recent.clear();
    for (size_t i = 0; i < m_views.size(); ++i)
        if (m_views[i]) m_recent.push_back(i);
    m_current = 0;
    for (size_t i = 0; i < m_sites.size(); ++i)
        if (m_sites[i].id == current) m_current = i;

    m_nav->Freeze();
    m_nav_sizer->Clear(true);
    m_items.clear();
    auto *head = new wxStaticText(m_nav, wxID_ANY, _L("Model sites"));
    head->SetFont(Label::Head_16);
    head->SetForegroundColour(fusion_text());
    head->SetBackgroundColour(m_nav->GetBackgroundColour());
    m_nav_sizer->Add(head, 0, wxLEFT | wxTOP | wxBOTTOM, FromDIP(18));
    for (size_t i = 0; i < m_sites.size(); ++i) {
        auto *item = new FusionNavItem(m_nav, m_sites[i].name, m_sites[i].colour, wxEmptyString, [this, i]() { open_site(i); }, m_sites[i].id);
        m_nav_sizer->Add(item, 0, wxEXPAND);
        m_items.push_back(item);
    }
    m_nav_sizer->AddStretchSpacer(1);
    auto *sep = new wxPanel(m_nav, wxID_ANY, wxDefaultPosition, wxSize(-1, 1));
    sep->SetBackgroundColour(fusion_line());
    m_nav_sizer->Add(sep, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(14));
    auto *latest = new FusionNavItem(m_nav, _L("Open downloaded model"), wxColour("#7A7F87"), "fusion_nav_download", [this]() { open_latest_download(); });
    latest->SetToolTip(_L("Opens the newest model you downloaded from a site (or from your Downloads folder)"));
    m_nav_sizer->Add(latest, 0, wxEXPAND | wxTOP, FromDIP(6));
    auto *opts = new FusionNavItem(m_nav, _L("Models settings"), wxColour("#7A7F87"), "fusion_nav_settings", []() {
        if (MainFrame *mf = wxGetApp().mainframe) mf->fusion_select_settings_tab();
    });
    m_nav_sizer->Add(opts, 0, wxEXPAND | wxBOTTOM, FromDIP(10));
    for (size_t i = 0; i < m_items.size(); ++i) m_items[i]->set_selected(i == m_current);
    // wide enough for the longest entry
    int width = std::max(FromDIP(210), std::max(latest->full_width(), opts->full_width()));
    for (FusionNavItem *i : m_items) width = std::max(width, i->full_width());
    m_nav->SetMinSize(wxSize(std::min(width, FromDIP(340)), -1));
    m_nav->Layout();
    m_nav->Thaw();
}

void FusionModelsPanel::reload_settings()
{
    build_nav();
    if (m_loaded) open_site(m_current);
    Layout();
}

wxWebView *FusionModelsPanel::current_view() const { return m_current < m_views.size() ? m_views[m_current] : nullptr; }

wxWebView *FusionModelsPanel::ensure_view(size_t index)
{
    if (index >= m_sites.size()) return nullptr;
    if (m_views[index]) return m_views[index];
    // keep a few sites open; the least recently used one closes
    std::vector<size_t> open;
    for (size_t i : m_recent) if (i != index && m_views[i]) open.push_back(i);
    if (open.size() >= 3) {
        const size_t oldest = open.back();
        m_content_sizer->Detach(m_views[oldest]);
        m_views[oldest]->Destroy();
        m_views[oldest] = nullptr;
    }
    const bool mw   = m_sites[index].id == "makerworld";
    wxWebView *view = WebView::CreateWebView(m_content, "", mw ? "FusionMakerWorld" : "FusionModels");
    if (view == nullptr) return nullptr;
    m_views[index] = view;
    m_content_sizer->Add(view, 1, wxEXPAND);
    view->Hide();
    WebView::AllowPopups(view, true);
    WebView::WatchDownloads(view,
        [](const wxString &suggested) -> wxString {
            // models (and zips of models) go to the Models folder and open in Fusion
            wxFileName fn(suggested);
            wxString   ext = fn.GetExt().Lower();
            bool       model = ext == "zip";
            for (const char *e : MODEL_EXTS) if (("." + ext) == e) model = true;
            if (!model || fn.GetFullName().IsEmpty()) return wxEmptyString;
            wxFileName target(from_u8(download_folder()), fn.GetFullName());
            for (int n = 2; target.FileExists() && n < 100; ++n)
                target.SetName(wxString::Format("%s (%d)", fn.GetName(), n));
            return target.GetFullPath();
        },
        [this](const wxString &path, bool ok) {
            wxWeakRef<FusionModelsPanel> self(this);
            const std::string p = into_u8(path);
            wxGetApp().CallAfter([self, p, ok]() {
                if (!self) return;
                if (!ok) { self->set_status(_L("The download didn't finish.")); return; }
                self->open_downloaded(p);
            });
        });

    view->Bind(wxEVT_WEBVIEW_NAVIGATING, [this](wxWebViewEvent &e) {
        if (is_model_url(e.GetURL())) {
            e.Veto();
            download_and_open(e.GetURL());
        }
    });
    view->Bind(wxEVT_WEBVIEW_NEWWINDOW, [this, view](wxWebViewEvent &e) {
        const wxString url = e.GetURL();
        // sign-in windows open as real pop-ups (decided by the web view right after this); other links stay in this tab
        wxWeakRef<wxWebView> weak(view);
        CallAfter([this, weak, url]() {
            wxWebView *view = weak.get();
            if (view == nullptr || WebView::TookPopup(view, url)) return;
            if (is_model_url(url)) download_and_open(url);
            else if (!url.IsEmpty() && url != "about:blank") WebView::LoadUrl(view, url);
        });
    });
    view->Bind(wxEVT_WEBVIEW_NAVIGATED, [this](wxWebViewEvent &) { update_toolbar(); });
    view->Bind(wxEVT_WEBVIEW_LOADED, [this, view, mw](wxWebViewEvent &) {
        set_status("");
        update_toolbar();
        if (!mw) WebView::KeepSiteSignIns(view, site_domains());
    });
    view->Bind(wxEVT_WEBVIEW_TITLE_CHANGED, [this](wxWebViewEvent &) { update_toolbar(); });
    if (mw) {
        // the MakerWorld page talks to Fusion as it does on the Home tab: "open in slicer", sign in, ...
        view->Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, [view](wxWebViewEvent &e) {
            wxString page = e.GetURL();
            if (page.empty()) page = view->GetCurrentURL();
            const wxString trusted = wxString::FromUTF8(wxGetApp().get_model_http_url(wxGetApp().app_config->get_country_code()));
            if (!WebViewSecurity::IsTrustedHttpsOrigin(page, trusted)) return;
            const std::string msg = e.GetString().ToUTF8().data();
            wxWeakRef<wxWebView> v(view);
            wxGetApp().CallAfter([v, msg]() {
                std::string response = wxGetApp().handle_web_request(msg, WebRequestSource::MakerWorld);
                response.erase(std::remove(response.begin(), response.end(), '\n'), response.end());
                if (v && !response.empty()) WebView::RunScript(v, wxString::Format("window.postMessage('%s')", from_u8(response)));
            });
        });
    }
    return view;
}

void FusionModelsPanel::load_makerworld(wxWebView *view, bool login)
{
    const std::string host = wxGetApp().get_model_http_url(wxGetApp().app_config->get_country_code());
    const std::string lang = into_u8(wxGetApp().current_language_code_safe().BeforeFirst('_'));
    const std::string page = host + lang + "/studio/webview?from=bambustudio";
    std::string       url  = page;
    NetworkAgent     *agent = wxGetApp().getAgent();
    if (login && agent) {
        std::string ticket;
        if (agent->request_bind_ticket(&ticket) == 0 && !ticket.empty()) {
            m_mw_tries = 0;
            url = host + "api/sign-in/ticket?to=" + qenc(page) + "&ticket=" + ticket;
        } else {
            ++m_mw_tries; // tried again a few times, then left alone until the tab is opened again
            login = false;
        }
    } else if (m_mw_login == 1) {
        url = host + "api/sign-out?to=" + qenc(page); // signed out since the page was loaded
    }
    m_mw_login = login ? 1 : 0;
    WebView::LoadUrl(view, from_u8(url));
}

void FusionModelsPanel::show_view(size_t index)
{
    m_content->Freeze();
    for (size_t i = 0; i < m_views.size(); ++i)
        if (m_views[i]) m_views[i]->Show(i == index);
    m_content->Layout();
    m_content->Thaw();
}

void FusionModelsPanel::open_site(size_t index)
{
    if (index >= m_sites.size()) return;
    const bool was_open = m_views[index] != nullptr;
    m_current = index;
    if (!m_loaded) fetch_site_icons();
    m_loaded  = true;
    for (size_t i = 0; i < m_items.size(); ++i) m_items[i]->set_selected(i == index);
    m_recent.erase(std::remove(m_recent.begin(), m_recent.end(), index), m_recent.end());
    m_recent.insert(m_recent.begin(), index);
    wxWebView *view = ensure_view(index);
    if (view == nullptr) {
        set_status(_L("The web view couldn't start on this computer."));
        return;
    }
    show_view(index);
    if (!was_open) {
        set_status(_L("Loading…"));
        if (m_sites[index].id == "makerworld") {
            NetworkAgent *agent = wxGetApp().getAgent();
            m_mw_login = -1;
            load_makerworld(view, agent && agent->is_user_login());
        } else {
            WebView::LoadUrl(view, m_sites[index].url);
        }
    }
    update_toolbar();
}

void FusionModelsPanel::update_toolbar()
{
    wxWebView *v = current_view();
    if (m_title) m_title->SetLabel(m_current < m_sites.size() ? m_sites[m_current].name : wxString());
    if (m_back) m_back->Enable(v && v->CanGoBack());
    if (m_forward) m_forward->Enable(v && v->CanGoForward());
    if (m_reload) m_reload->Enable(v != nullptr);
    if (m_browser_btn) m_browser_btn->Enable(v && v->GetCurrentURL().StartsWith("http"));
    if (m_toolbar) m_toolbar->Layout();
}

void FusionModelsPanel::set_status(const wxString &text)
{
    if (m_status == nullptr) return;
    m_status->SetLabel(text);
    if (m_toolbar) m_toolbar->Layout();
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
    wxFileName target(from_u8(download_folder()), safe);
    for (int n = 2; target.FileExists() && n < 100; ++n) target.SetName(wxString::Format("%s (%d)", wxFileName(safe).GetName(), n));
    const std::string path = into_u8(target.GetFullPath());
    set_status(wxString::Format(_L("Downloading %s…"), safe));

    wxWeakRef<FusionModelsPanel> self(this);
    const std::string link = into_u8(url);
    std::thread([self, link, path]() {
        bool ok = false;
        auto http = Http::get(link);
        http.timeout_connect(10)
            .on_complete([&](std::string body, unsigned) {
                boost::nowide::ofstream f(path, std::ios::binary);
                f.write(body.data(), (std::streamsize) body.size());
                ok = f.good() && !body.empty();
            })
            .on_error([&](std::string, std::string, unsigned) {})
            .perform_sync();
        wxTheApp->CallAfter([self, ok, path]() {
            if (!self) return;
            if (!ok) {
                self->set_status(_L("Download failed. Use the site's download button, then \"Open downloaded model\"."));
                return;
            }
            self->open_downloaded(path);
        });
    }).detach();
}

// a downloaded model (or a zip of them): open it in Fusion, unless the settings say only to keep it
void FusionModelsPanel::open_downloaded(const std::string &path)
{
    std::vector<std::string> files;
    if (boost::iends_with(path, ".zip")) {
        mz_zip_archive zip;
        mz_zip_zero_struct(&zip);
        if (open_zip_reader(&zip, path)) {
            const fs::path dir = fs::path(path).parent_path() / fs::path(path).stem();
            boost::system::error_code ec;
            fs::create_directories(dir, ec);
            const mz_uint n = mz_zip_reader_get_num_files(&zip);
            for (mz_uint i = 0; i < n && files.size() < 40; ++i) {
                mz_zip_archive_file_stat st;
                if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory || st.m_uncomp_size == 0 || st.m_uncomp_size > 512u * 1024u * 1024u) continue;
                std::string inner = st.m_filename;
                std::string low   = boost::to_lower_copy(inner);
                bool        model = false;
                for (const char *e : MODEL_EXTS) if (boost::ends_with(low, e)) model = true;
                if (!model || low.find("__macosx") != std::string::npos) continue;
                std::string leaf = inner.substr(inner.find_last_of("/\\") == std::string::npos ? 0 : inner.find_last_of("/\\") + 1);
                std::string data((size_t) st.m_uncomp_size, '\0');
                if (!mz_zip_reader_extract_to_mem(&zip, i, &data[0], data.size(), 0)) continue;
                const fs::path out = dir / fs::path(leaf);
                boost::nowide::ofstream f(out.string(), std::ios::binary);
                f.write(data.data(), (std::streamsize) data.size());
                if (f.good()) files.push_back(out.string());
            }
            close_zip_reader(&zip);
        }
        if (files.empty()) {
            set_status(wxString::Format(_L("Saved %s (no model files inside to open)."), from_u8(fs::path(path).filename().string())));
            return;
        }
    } else {
        files.push_back(path);
    }
    if (!fusion_opt("fusion_models_auto_open", true)) {
        set_status(wxString::Format(_L("Saved to %s"), from_u8(fs::path(path).parent_path().string())));
        return;
    }
    set_status("");
    if (wxGetApp().mainframe) wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
    wxGetApp().plater()->load_files(files, LoadStrategy::LoadModel | LoadStrategy::LoadConfig, true);
}

void FusionModelsPanel::open_latest_download()
{
    // the newest model in the Models folder or the Downloads folder
    wxString best;
    time_t   best_time = 0;
    for (const wxString &dir : {from_u8(download_folder()), wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir_Downloads)}) {
        wxDir d(dir);
        if (!d.IsOpened()) continue;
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
        set_status(_L("No downloaded 3MF / STL / STEP file yet."));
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

wxWindow *fusion_show_restart_screen(const wxString &text); // GUI_App.cpp

void FusionSettingsPanel::restart_fusion()
{
    MainFrame *mf = wxGetApp().mainframe;
    Plater    *pl = wxGetApp().plater();
    AppConfig *cfg = wxGetApp().app_config;
    if (mf == nullptr || pl == nullptr || cfg == nullptr)
        return;

    // the "Restarting" screen: the start-up screen itself, where the new copy will show its own
    wxWeakRef<wxWindow> scr = fusion_show_restart_screen(_L("Restarting Solar3D Fusion…"));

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

    // the new copy uses this copy's web data folder, so the sites' sign-ins stay
    WebView::ReleaseUserDataLock();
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
        if (scr) scr->Destroy();
        if (MainFrame *m = wxGetApp().mainframe) m->Close(true);
        wxGetApp().CallAfter([timer]() { delete timer; });
    });
    timer->StartOnce(2500);
}

static Button *fusion_button(wxWindow *parent, const wxString &label, bool primary)
{
    auto *b = new Button(parent, label);
    b->SetCornerRadius(parent->FromDIP(13));
    b->SetPaddingSize(wxSize(parent->FromDIP(12), parent->FromDIP(5)));
    b->SetFont(Label::Body_13);
    if (primary) {
        b->SetBackgroundColor(StateColor(std::pair{ThemeColor::BrandGreenPressed, (int) StateColor::Pressed},
                                         std::pair{ThemeColor::BrandGreenHovered, (int) StateColor::Hovered},
                                         std::pair{ThemeColor::BrandGreen, (int) StateColor::Normal}));
        b->SetBorderColor(StateColor(std::pair{ThemeColor::BrandGreen, (int) StateColor::Normal}));
        b->SetTextColor(StateColor(std::pair{wxColour("#FFFFFE"), (int) StateColor::Normal}));
    } else {
        const bool dark = wxGetApp().dark_mode();
        b->SetBackgroundColor(StateColor(std::pair{dark ? wxColour("#55555C") : wxColour("#D9D9D9"), (int) StateColor::Hovered},
                                         std::pair{dark ? wxColour("#47474D") : wxColour("#EEEEEE"), (int) StateColor::Normal}));
        b->SetBorderColor(StateColor(std::pair{dark ? wxColour("#47474D") : wxColour("#EEEEEE"), (int) StateColor::Normal}));
        b->SetTextColor(StateColor(std::pair{fusion_text(), (int) StateColor::Normal}));
    }
    return b;
}

static wxStaticText *fusion_text_label(wxWindow *parent, const wxString &text, const wxFont &font, bool muted)
{
    auto *t = new wxStaticText(parent, wxID_ANY, text);
    t->SetFont(font);
    t->SetForegroundColour(muted ? fusion_muted() : fusion_text());
    t->SetBackgroundColour(parent->GetBackgroundColour());
    return t;
}

wxBoxSizer *FusionSettingsPanel::add_card(wxBoxSizer *column, const wxString &title, const wxString &subtitle, wxWindow **card_out)
{
    auto *card = new StaticBox(this);
    card->SetCornerRadius(FromDIP(10));
    card->SetBorderWidth(1);
    card->SetBorderColor(StateColor(std::pair{fusion_line(), (int) StateColor::Normal}));
    card->SetBackgroundColor(StateColor(std::pair{fusion_card_bg(), (int) StateColor::Normal}));
    card->SetBackgroundColour(fusion_card_bg());
    auto *box  = new wxBoxSizer(wxVERTICAL);
    auto *head = fusion_text_label(card, title, Label::Head_15, false);
    box->Add(head, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(16));
    if (!subtitle.IsEmpty()) {
        auto *sub = fusion_text_label(card, subtitle, Label::Body_12, true);
        box->Add(sub, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(16) / 4);
        sub->Wrap(FromDIP(400));
    }
    auto *content = new wxBoxSizer(wxVERTICAL);
    box->Add(content, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(16));
    card->SetSizer(box);
    column->Add(card, 0, wxEXPAND | wxBOTTOM, FromDIP(14));
    if (card_out) *card_out = card;
    return content;
}

void FusionSettingsPanel::add_option(wxWindow *card, wxBoxSizer *sizer, const wxString &label, const wxString &help, const std::string &key,
                                     bool def, std::function<void(bool)> on_change)
{
    auto *row  = new wxBoxSizer(wxHORIZONTAL);
    auto *text = new wxBoxSizer(wxVERTICAL);
    text->Add(fusion_text_label(card, label, Label::Body_14, false), 0);
    if (!help.IsEmpty()) {
        auto *h = fusion_text_label(card, help, Label::Body_12, true);
        h->Wrap(FromDIP(340));
        text->Add(h, 0, wxTOP, FromDIP(2));
    }
    row->Add(text, 1, wxALIGN_CENTER_VERTICAL);
    auto *sw = new SwitchButton(card);
    sw->SetValue(fusion_opt(key, def));
    sw->Bind(wxEVT_TOGGLEBUTTON, [key, sw, on_change](wxCommandEvent &e) {
        e.Skip();
        if (AppConfig *cfg = wxGetApp().app_config) { cfg->set(key, sw->GetValue() ? "1" : "0"); cfg->save(); }
        if (on_change) on_change(sw->GetValue());
    });
    row->Add(sw, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
    sizer->Add(row, 0, wxEXPAND | wxTOP, FromDIP(12));
}

void FusionSettingsPanel::models_changed()
{
    if (MainFrame *mf = wxGetApp().mainframe)
        if (mf->m_fusion_models) mf->m_fusion_models->reload_settings();
}

FusionSettingsPanel::FusionSettingsPanel(wxWindow *parent)
    : wxScrolledWindow(parent, wxID_ANY)
{
    SetScrollRate(0, FromDIP(12));
    refresh_theme();
    Bind(wxEVT_SHOW, [this](wxShowEvent &e) {
        e.Skip();
        if (e.IsShown()) CallAfter([this]() { refresh_theme(); });
    });
}

void FusionSettingsPanel::refresh_theme()
{
    const int dark = wxGetApp().dark_mode() ? 1 : 0;
    if (dark == m_dark) return;
    m_dark = dark;
    Freeze();
    SetSizer(nullptr);
    DestroyChildren();
    m_accent_note = nullptr;
    build();
    Layout();
    Refresh(true);
    Thaw();
}

void FusionSettingsPanel::build()
{
    SetBackgroundColour(fusion_page_bg());
    auto *outer = new wxBoxSizer(wxVERTICAL);

    // ---- the header: name, version, restart ----
    {
        auto *head = new wxBoxSizer(wxHORIZONTAL);
        auto *names = new wxBoxSizer(wxVERTICAL);
        names->Add(fusion_text_label(this, _L("Solar3D Fusion"), Label::Head_20, false), 0);
        names->Add(fusion_text_label(this, wxString::Format(_L("Version %s  •  based on Bambu Studio by Bambu Lab (AGPL-3.0)"), from_u8(SLIC3R_VERSION)),
                                     Label::Body_12, true), 0, wxTOP, FromDIP(2));
        head->Add(names, 1, wxALIGN_CENTER_VERTICAL);
        auto *restart = fusion_button(this, _L("Restart Fusion"), true);
        restart->SetToolTip(_L("Restarts Fusion and opens the same project again (unsaved changes included), back on this tab."));
        restart->Bind(wxEVT_BUTTON, [](wxCommandEvent &) { wxGetApp().CallAfter([]() { FusionSettingsPanel::restart_fusion(); }); });
        head->Add(restart, 0, wxALIGN_CENTER_VERTICAL);
        outer->Add(head, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(24));
    }

    auto *cols  = new wxBoxSizer(wxHORIZONTAL);
    auto *left  = new wxBoxSizer(wxVERTICAL);
    auto *right = new wxBoxSizer(wxVERTICAL);
    cols->Add(left, 1, wxRIGHT, FromDIP(14));
    cols->Add(right, 1);
    outer->Add(cols, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(18));
    wxWindow *card = nullptr;

    // ---- look ----
    {
        wxBoxSizer *c = add_card(left, _L("Interface colour"), _L("Buttons, tabs, switches and highlights. The start-up logo follows after a restart."), &card);
        auto *sw = new wxWrapSizer(wxHORIZONTAL);
        const std::vector<std::pair<wxString, wxString>> swatches = {
            {_L("Bambu green"), "#00AE42"}, {_L("Solar orange"), "#FF7A00"}, {_L("Sun gold"), "#F2B705"}, {_L("Sky blue"), "#1E88E5"},
            {_L("Purple"), "#8E44EC"},      {_L("Pink"), "#E83E8C"},         {_L("Red"), "#E53935"},      {_L("Teal"), "#00A6A6"}};
        for (const auto &s : swatches) {
            auto *b = new Button(card, "");
            b->SetMinSize(wxSize(FromDIP(30), FromDIP(30)));
            b->SetCornerRadius(FromDIP(15));
            wxColour col(s.second);
            if (col == wxColour("#00AE42")) col = wxColour("#00AE43"); // looks the same, but isn't swapped for the accent
            b->SetBackgroundColor(StateColor(std::pair{col, (int) StateColor::Normal}));
            b->SetBorderColor(StateColor(std::pair{fusion_text(), (int) StateColor::Hovered}, std::pair{col, (int) StateColor::Normal}));
            b->SetToolTip(s.first);
            const wxString hex = s.second;
            b->Bind(wxEVT_BUTTON, [this, hex](wxCommandEvent &) { set_accent(hex); });
            sw->Add(b, 0, wxRIGHT | wxBOTTOM, FromDIP(8));
        }
        auto *custom = fusion_button(card, _L("Custom…"), false);
        custom->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
            wxColourData data;
            AppConfig *cfg = wxGetApp().app_config;
            data.SetColour(wxColour(wxString::FromUTF8(cfg && cfg->has("fusion_accent") && !cfg->get("fusion_accent").empty() ? cfg->get("fusion_accent").c_str() : "#00AE42")));
            wxColourDialog dlg(this, &data);
            if (dlg.ShowModal() == wxID_OK) set_accent(dlg.GetColourData().GetColour().GetAsString(wxC2S_HTML_SYNTAX));
        });
        sw->Add(custom, 0, wxALIGN_CENTER_VERTICAL | wxBOTTOM, FromDIP(8));
        c->Add(sw, 0, wxEXPAND | wxTOP, FromDIP(12));
        m_accent_note = fusion_text_label(card, "", Label::Body_12, true);
        c->Add(m_accent_note, 0, wxEXPAND);
    }

    // ---- plates and the 3D view ----
    {
        wxBoxSizer *c = add_card(right, _L("Plates and 3D view"), "", &card);
        add_option(card, c, _L("Ask which printer when adding a plate"), _L("Clicking + shows your printers, so each plate can be for a different one."),
                   "fusion_ask_plate_printer", true);
        add_option(card, c, _L("Sidebar follows the selected plate"), _L("Clicking a plate switches the sidebar to that plate's printer."),
                   "fusion_sync_sidebar", true);
        add_option(card, c, _L("Show empty plates in the preview"), _L("Off: the plate list next to the preview only shows plates with parts on them."),
                   "fusion_preview_empty_plates", false);
        add_option(card, c, _L("Keep the bed in view from below"), _L("The printer's bed stays visible (see-through) when you turn the view under the plate."),
                   "fusion_bed_from_below", true, [](bool) {
                       if (Plater *pl = wxGetApp().plater())
                           if (GLCanvas3D *canvas = pl->get_current_canvas3D()) canvas->set_as_dirty();
                   });
    }

    // ---- the tabs at the top ----
    {
        wxBoxSizer *c = add_card(left, _L("Top bar"), _L("Hold and drag the tabs at the top to put them in another order. Here you choose which ones show."), &card);
        c->Add(fusion_text_label(card, _L("Home, Prepare, Preview and Fusion always show."), Label::Body_12, true), 0, wxTOP, FromDIP(8));
        const std::vector<std::pair<wxString, std::string>> tabs = {{_L("Device"), "tab_monitor_active"},   {_L("Project"), "tab_auxiliary_avtice"},
                                                                    {_L("Calibration"), "tab_calibration_active"}, {_L("Models"), "tab_fusion_models"},
                                                                    {_L("Multi-device"), "tab_multi_active"}};
        auto *grid = new wxGridSizer(0, 2, FromDIP(6), FromDIP(12));
        for (const auto &t : tabs) {
            auto *cb = new ::CheckBox(card);
            cb->SetBackgroundColour(fusion_card_bg());
            cb->SetValue(!ButtonsListCtrl::TabHidden(t.second));
            auto *name = fusion_text_label(card, t.first, Label::Body_13, false);
            const std::string key = t.second;
            auto changed = [key, cb]() {
                AppConfig *cfg = wxGetApp().app_config;
                if (cfg == nullptr) return;
                std::vector<std::string> hidden;
                if (!cfg->get("fusion_tabs_hidden").empty()) boost::split(hidden, cfg->get("fusion_tabs_hidden"), boost::is_any_of(","));
                hidden.erase(std::remove(hidden.begin(), hidden.end(), key), hidden.end());
                if (!cb->GetValue()) hidden.push_back(key);
                cfg->set("fusion_tabs_hidden", boost::algorithm::join(hidden, ","));
                cfg->save();
                if (MainFrame *mf = wxGetApp().mainframe) mf->fusion_apply_tabs();
            };
            cb->Bind(wxEVT_TOGGLEBUTTON, [changed](wxCommandEvent &e) { e.Skip(); changed(); });
            name->Bind(wxEVT_LEFT_UP, [cb, changed](wxMouseEvent &) { cb->SetValue(!cb->GetValue()); changed(); });
            auto *cell = new wxBoxSizer(wxHORIZONTAL);
            cell->Add(cb, 0, wxALIGN_CENTER_VERTICAL);
            cell->Add(name, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
            grid->Add(cell, 0);
        }
        c->Add(grid, 0, wxEXPAND | wxTOP, FromDIP(8));
        c->Add(fusion_text_label(card, _L("Calibration also covers the button in the title bar."), Label::Body_12, true), 0, wxTOP, FromDIP(6));
        auto *reset = fusion_button(card, _L("Normal order"), false);
        reset->Bind(wxEVT_BUTTON, [](wxCommandEvent &) {
            if (AppConfig *cfg = wxGetApp().app_config) { cfg->set("fusion_tabs_order", ""); cfg->save(); }
            if (MainFrame *mf = wxGetApp().mainframe) mf->fusion_apply_tabs();
        });
        c->Add(reset, 0, wxTOP, FromDIP(12));
    }

    // ---- print settings ----
    {
        wxBoxSizer *c = add_card(right, _L("Print settings"), "", &card);
        add_option(card, c, _L("Keep my print settings when the printer changes"),
                   _L("Infill, walls, layers, supports, brim, seam and so on stay the same and show as changed. Speeds and accelerations are the new printer's, unless you changed them."),
                   "fusion_keep_print_settings", true);
    }

    // ---- devices ----
    {
        wxBoxSizer *c = add_card(left, _L("Devices"), _L("Flashforge AD5X / 5M and Klipper printers such as the Snapmaker U1."), &card);
        add_option(card, c, _L("Find Flashforge printers automatically"), _L("The setup page searches the network as soon as it opens."),
                   "fusion_auto_discover", true);
        add_option(card, c, _L("Klipper printers: the printer's own page"), _L("On: Fluidd / Mainsail on the Device tab. Off: the Fusion device page."),
                   "fusion_kl_webui", false, [](bool) {
                       if (MainFrame *mf = wxGetApp().mainframe) mf->fusion_show_device_page(true);
                   });
        // where Flash Studio is (its network library is used for the Flashforge cloud)
        auto *row = new wxBoxSizer(wxHORIZONTAL);
        auto *txt = new wxBoxSizer(wxVERTICAL);
        txt->Add(fusion_text_label(card, _L("Flash Studio folder"), Label::Body_14, false), 0);
        AppConfig *cfg = wxGetApp().app_config;
        const wxString cur = cfg && !cfg->get("fusion_flashstudio_dir").empty() ? from_u8(cfg->get("fusion_flashstudio_dir")) : _L("Found automatically (for the Flashforge cloud)");
        auto *val = fusion_text_label(card, cur, Label::Body_12, true);
        txt->Add(val, 0, wxTOP, FromDIP(2));
        row->Add(txt, 1, wxALIGN_CENTER_VERTICAL);
        auto *pick = fusion_button(card, _L("Choose…"), false);
        pick->Bind(wxEVT_BUTTON, [this, val](wxCommandEvent &) {
            wxDirDialog dlg(this, _L("Choose the folder Flash Studio is installed in"), "C:\\Program Files\\Flashforge", wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
            if (dlg.ShowModal() != wxID_OK) return;
            if (AppConfig *c2 = wxGetApp().app_config) { c2->set("fusion_flashstudio_dir", into_u8(dlg.GetPath())); c2->save(); }
            val->SetLabel(dlg.GetPath());
            Layout();
        });
        row->Add(pick, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
        c->Add(row, 0, wxEXPAND | wxTOP, FromDIP(12));
    }

    // ---- models tab ----
    {
        wxBoxSizer *c = add_card(right, _L("Models tab"), _L("The model sites, where their downloads go and what happens to them."), &card);
        // the site it opens with
        auto *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(fusion_text_label(card, _L("Opens with"), Label::Body_14, false), 1, wxALIGN_CENTER_VERTICAL);
        auto *home = new ComboBox(card, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(170), FromDIP(28)), 0, nullptr, wxCB_READONLY);
        const auto &sites = FusionModelsPanel::all_sites();
        const std::string cur_home = FusionModelsPanel::home_site_id();
        for (size_t i = 0; i < sites.size(); ++i) {
            home->Append(sites[i].name);
            if (sites[i].id == cur_home) home->SetSelection((int) i);
        }
        if (home->GetSelection() == wxNOT_FOUND) home->SetSelection(0);
        home->Bind(wxEVT_COMBOBOX, [home](wxCommandEvent &) {
            const auto &all = FusionModelsPanel::all_sites();
            const int   sel = home->GetSelection();
            if (sel < 0 || sel >= (int) all.size()) return;
            if (AppConfig *cfg = wxGetApp().app_config) { cfg->set("fusion_models_home", all[sel].id); cfg->save(); }
        });
        row->Add(home, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
        c->Add(row, 0, wxEXPAND | wxTOP, FromDIP(12));

        // which sites are in the list
        c->Add(fusion_text_label(card, _L("Sites in the list"), Label::Body_14, false), 0, wxTOP, FromDIP(14));
        auto *grid = new wxGridSizer(0, 2, FromDIP(6), FromDIP(12));
        for (const auto &s : sites) {
            // the app's own check box plus a label: the Windows one draws its text black in dark mode
            auto *cb = new ::CheckBox(card);
            cb->SetBackgroundColour(fusion_card_bg());
            cb->SetValue(FusionModelsPanel::site_shown(s.id));
            auto *name = fusion_text_label(card, s.name, Label::Body_13, false);
            const std::string id = s.id;
            auto changed = [this, id, cb]() {
                AppConfig *cfg = wxGetApp().app_config;
                if (cfg == nullptr) return;
                std::vector<std::string> hidden;
                for (const auto &x : FusionModelsPanel::all_sites())
                    if (x.id == id ? !cb->GetValue() : !FusionModelsPanel::site_shown(x.id)) hidden.push_back(x.id);
                if (hidden.size() >= FusionModelsPanel::all_sites().size()) { cb->SetValue(true); return; } // at least one site
                cfg->set("fusion_models_hidden", boost::algorithm::join(hidden, ","));
                cfg->save();
                models_changed();
            };
            cb->Bind(wxEVT_TOGGLEBUTTON, [changed](wxCommandEvent &e) { e.Skip(); changed(); });
            name->Bind(wxEVT_LEFT_UP, [cb, changed](wxMouseEvent &) { cb->SetValue(!cb->GetValue()); changed(); });
            auto *cell = new wxBoxSizer(wxHORIZONTAL);
            cell->Add(cb, 0, wxALIGN_CENTER_VERTICAL);
            cell->Add(name, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
            grid->Add(cell, 0);
        }
        c->Add(grid, 0, wxEXPAND | wxTOP, FromDIP(8));

        add_option(card, c, _L("Open downloads in Fusion"), _L("A model you download on a site opens on the Prepare tab. Off: it is only saved."),
                   "fusion_models_auto_open", true);

        // where downloads go
        auto *frow = new wxBoxSizer(wxHORIZONTAL);
        auto *ftxt = new wxBoxSizer(wxVERTICAL);
        ftxt->Add(fusion_text_label(card, _L("Download folder"), Label::Body_14, false), 0);
        auto *fval = fusion_text_label(card, from_u8(FusionModelsPanel::download_folder()), Label::Body_12, true);
        ftxt->Add(fval, 0, wxTOP, FromDIP(2));
        frow->Add(ftxt, 1, wxALIGN_CENTER_VERTICAL);
        auto *fopen = fusion_button(card, _L("Open"), false);
        fopen->Bind(wxEVT_BUTTON, [](wxCommandEvent &) { wxLaunchDefaultApplication(from_u8(FusionModelsPanel::download_folder())); });
        auto *fpick = fusion_button(card, _L("Choose…"), false);
        fpick->Bind(wxEVT_BUTTON, [this, fval](wxCommandEvent &) {
            wxDirDialog dlg(this, _L("Choose where models from the sites are saved"), from_u8(FusionModelsPanel::download_folder()), wxDD_DEFAULT_STYLE);
            if (dlg.ShowModal() != wxID_OK) return;
            if (AppConfig *cfg = wxGetApp().app_config) { cfg->set("fusion_models_folder", into_u8(dlg.GetPath())); cfg->save(); }
            fval->SetLabel(dlg.GetPath());
            Layout();
        });
        frow->Add(fopen, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
        frow->Add(fpick, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        c->Add(frow, 0, wxEXPAND | wxTOP, FromDIP(12));

        // sign-ins
        auto *srow = new wxBoxSizer(wxHORIZONTAL);
        auto *stxt = new wxBoxSizer(wxVERTICAL);
        stxt->Add(fusion_text_label(card, _L("Site sign-ins"), Label::Body_14, false), 0);
        auto *shelp = fusion_text_label(card, _L("You stay signed in to the sites between starts. MakerWorld uses your Bambu account from the Home tab."),
                                        Label::Body_12, true);
        shelp->Wrap(FromDIP(300));
        stxt->Add(shelp, 0, wxTOP, FromDIP(2));
        srow->Add(stxt, 1, wxALIGN_CENTER_VERTICAL);
        auto *forget = fusion_button(card, _L("Sign out of all"), false);
        forget->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
            if (MessageDialog(this, _L("Sign out of Printables, Thingiverse and the other model sites in the Models tab?"), _L("Models tab"),
                              wxYES_NO | wxICON_QUESTION).ShowModal() != wxID_YES)
                return;
            FusionModelsPanel::clear_site_sign_ins();
            models_changed();
        });
        srow->Add(forget, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
        c->Add(srow, 0, wxEXPAND | wxTOP, FromDIP(12));
    }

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
    if (m_accent_note) {
        m_accent_note->SetLabel(_L("Saved. Most of the window updates now; Restart Fusion updates everything, including the start-up logo."));
        m_accent_note->Wrap(FromDIP(420));
        Layout();
        FitInside();
    }
}

}} // namespace Slic3r::GUI
