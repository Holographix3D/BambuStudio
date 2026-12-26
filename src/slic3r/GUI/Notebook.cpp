#include "Notebook.hpp"

//#ifdef _WIN32

#include "GUI_App.hpp"
#include "wxExtensions.hpp"
#include "Widgets/Button.hpp"
#include "libslic3r/AppConfig.hpp"
#include <boost/algorithm/string.hpp>
#include <algorithm>

//BBS set font size
#include "Widgets/Label.hpp"

#include <wx/button.h>
#include <wx/sizer.h>

namespace {
constexpr int btn_width_icon      = 40;
constexpr int btn_width_label_min = 48;
constexpr int btn_width_label_max = 136;
constexpr int btn_height          = 36;
}; // namespace

wxDEFINE_EVENT(wxCUSTOMEVT_NOTEBOOK_SEL_CHANGED, wxCommandEvent);

ButtonsListCtrl::ButtonsListCtrl(wxWindow *parent, wxBoxSizer* side_tools) :
    wxControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTAB_TRAVERSAL)
{
#ifdef __WINDOWS__
    SetDoubleBuffered(true);
#endif //__WINDOWS__

    wxColour default_btn_bg;
#ifdef __APPLE__
    default_btn_bg = wxColour("#3B4446"); // Gradient #414B4E
#else
    default_btn_bg = wxColour("#2D2D30"); // Gradient #414B4E
#endif

   
    SetBackgroundColour(default_btn_bg);

    int em = em_unit(this);// Slic3r::GUI::wxGetApp().em_unit();
    // BBS: no gap
    m_btn_margin = 0; // std::lround(0.3 * em);
    m_line_margin = std::lround(0.1 * em);

    m_sizer = new wxBoxSizer(wxHORIZONTAL);
    this->SetSizer(m_sizer);

    // a horizontal box sizer (instead of a flex grid) so the tab buttons can
    // shrink Chrome-style when the window is too narrow
    m_buttons_sizer = new wxBoxSizer(wxHORIZONTAL);
    m_sizer->Add(m_buttons_sizer, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxBOTTOM, m_btn_margin);

    if (side_tools != NULL) {
        for (size_t idx = 0; idx < side_tools->GetItemCount(); idx++) {
            wxSizerItem* item = side_tools->GetItem(idx);
            wxWindow* item_win = item->GetWindow();
            if (item_win) {
                item_win->Reparent(this);
            }
        }
        m_sizer->Add(side_tools, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM, m_btn_margin);
    }

    // BBS: disable custom paint
    //this->Bind(wxEVT_PAINT, &ButtonsListCtrl::OnPaint, this);
    Bind(wxEVT_SYS_COLOUR_CHANGED, [this](auto& e){
    });
}

void ButtonsListCtrl::OnPaint(wxPaintEvent&)
{
    //Slic3r::GUI::wxGetApp().UpdateDarkUI(this);
    const wxSize sz = GetSize();
    wxPaintDC dc(this);

    if (m_selection < 0 || m_selection >= (int)m_pageButtons.size())
        return;

    wxColour selected_btn_bg("#1F8EEA");
    wxColour default_btn_bg("#3B4446"); // Gradient #414B4E
    const wxColour& btn_marker_color = Slic3r::GUI::wxGetApp().get_color_hovered_btn_label();

    // highlight selected notebook button

    for (int idx = 0; idx < int(m_pageButtons.size()); idx++) {
        Button* btn = m_pageButtons[idx];

        btn->SetBackgroundColor(idx == m_selection ? selected_btn_bg : default_btn_bg);

        wxPoint pos = btn->GetPosition();
        wxSize size = btn->GetSize();
        const wxColour& clr = idx == m_selection ? btn_marker_color : default_btn_bg;
        dc.SetPen(clr);
        dc.SetBrush(clr);
        dc.DrawRectangle(pos.x, pos.y + size.y, size.x, sz.y - size.y);
    }

#if 0
    // highlight selected mode button
    if (m_mode_sizer) {
        const std::vector<ModeButton*>& mode_btns = m_mode_sizer->get_btns();
        for (int idx = 0; idx < int(mode_btns.size()); idx++) {
            ModeButton* btn = mode_btns[idx];
            btn->SetBackgroundColor(btn->is_selected() ? selected_btn_bg : default_btn_bg);

            //wxPoint pos = btn->GetPosition();
            //wxSize size = btn->GetSize();
            //const wxColour& clr = btn->is_selected() ? btn_marker_color : default_btn_bg;
            //dc.SetPen(clr);
            //dc.SetBrush(clr);
            //dc.DrawRectangle(pos.x, pos.y + size.y, size.x, sz.y - size.y);
        }
    }
#endif

    // Draw orange bottom line

    dc.SetPen(btn_marker_color);
    dc.SetBrush(btn_marker_color);
    dc.DrawRectangle(1, sz.y - m_line_margin, sz.x, m_line_margin);
}

void ButtonsListCtrl::UpdateMode()
{
    //m_mode_sizer->SetMode(Slic3r::GUI::wxGetApp().get_mode());
}

void ButtonsListCtrl::Rescale()
{
    //m_mode_sizer->msw_rescale();
    int em = em_unit(this);
    for (Button* btn : m_pageButtons) {
        // BBS: keep the Chrome-style shrinkable range in sync with the DPI scale.
        if (btn->GetLabel().empty()) {
            btn->SetMinSize({btn_width_icon * em / 10, btn_height * em / 10});
        } else {
            btn->SetMinSize({btn_width_label_min * em / 10, btn_height * em / 10});
            int fit = btn->GetTextExtent(btn->GetLabel()).GetWidth() + 56 * em / 10;
            btn->SetMaxSize({std::max(btn_width_label_max * em / 10, fit), btn_height * em / 10});
        }
        btn->Rescale();
    }

    // BBS: no gap
    //m_btn_margin = std::lround(0.3 * em);
    //m_line_margin = std::lround(0.1 * em);
    //m_buttons_sizer->SetVGap(m_btn_margin);
    //m_buttons_sizer->SetHGap(m_btn_margin);

    m_sizer->Layout();
}

void ButtonsListCtrl::SetSelection(int sel)
{
    if (m_selection == sel)
        return;
    // BBS: change button color
    wxColour selected_btn_bg("#00AE42");    // Gradient #00AE42
    if (m_selection >= 0) {
        StateColor bg_color = StateColor(
        std::pair{wxColour(107, 107, 107), (int) StateColor::Hovered},
        std::pair{wxColour(59, 68, 70), (int) StateColor::Normal});
        m_pageButtons[m_selection]->SetBackgroundColor(bg_color);
        StateColor text_color = StateColor(
        std::pair{wxColour(254,254, 254), (int) StateColor::Normal}
        );
        m_pageButtons[m_selection]->SetSelected(false);
        m_pageButtons[m_selection]->SetTextColor(text_color);
    }
    m_selection = sel;

    StateColor bg_color = StateColor(
        std::pair{wxColour(0, 174, 66), (int) StateColor::Hovered},
        std::pair{wxColour(0,174, 66), (int) StateColor::Normal});
    m_pageButtons[m_selection]->SetBackgroundColor(bg_color);

    StateColor text_color = StateColor(
        std::pair{wxColour(254, 254, 254), (int) StateColor::Normal}
        );
    m_pageButtons[m_selection]->SetSelected(true);
    m_pageButtons[m_selection]->SetTextColor(text_color);
    
    // Solar3D Fusion: a hidden tab shows while its page is open
    for (size_t i = 0; i < m_pageKeys.size(); ++i)
        if (TabHidden(m_pageKeys[i]) && m_pageButtons[i]->IsShown() != ((int) i == m_selection)) { ApplyTabLayout(); break; }
    Refresh();
}

bool ButtonsListCtrl::InsertPage(size_t n, const wxString &text, bool bSelect /* = false*/, const std::string &bmp_name /* = ""*/, const std::string &inactive_bmp_name)
{
    Button * btn = new Button(this, text.empty() ? text : " " + text, bmp_name, wxNO_BORDER);
    btn->SetCornerRadius(0);

    // always show the tab name as a tooltip so the user can identify a tab
    // by hovering even when it is shrunk and the label is truncated with an ellipsis.
    // Icon-only tabs (empty label) get their tooltip set by the caller via Notebook::SetPageToolTip.
    if (!text.empty()) btn->SetToolTip(text);

    int em = em_unit(this);
    // BBS set size for button
    //  Chrome-style labeled tabs may shrink down to a small floor when crowded and
    //  grow up to the preferred width (136) when there is room, so the side tools
    //  (slice/print) on the right always stay visible. Icon-only tabs keep a fixed size.
    if (text.empty()) {
        btn->SetMinSize({btn_width_icon * em / 10, btn_height * em / 10});
    } else {
        btn->SetAllowShrink(true);
        btn->SetMinSize({btn_width_label_min * em / 10, btn_height * em / 10});
        // Solar3D Fusion: a tab may grow to fit its whole name (e.g. "Filament Manager") when there is room
        int fit = btn->GetTextExtent(" " + text).GetWidth() + 56 * em / 10;
        btn->SetMaxSize({std::max(btn_width_label_max * em / 10, fit), btn_height * em / 10});
    }

    StateColor bg_color = StateColor(
        std::pair{wxColour(107, 107, 107), (int) StateColor::Hovered},
        std::pair{wxColour(59, 68, 70), (int) StateColor::Normal});

    btn->SetBackgroundColor(bg_color);
    StateColor text_color = StateColor(
        std::pair{wxColour(254,254, 254), (int) StateColor::Normal});
    btn->SetTextColor(text_color);
    btn->SetInactiveIcon(inactive_bmp_name);
    btn->SetSelected(false);
    for (auto type : {wxEVT_LEFT_DOWN, wxEVT_MOTION, wxEVT_LEFT_UP})
        btn->Bind(type, [this, btn](wxMouseEvent &e) { OnTabMouse(e, btn); });
    btn->Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent &e) { e.Skip(); m_dragTab = nullptr; m_dragging = false; });
    btn->Bind(wxEVT_BUTTON, [this, btn](wxCommandEvent& event) {
        if (m_skipClick) { m_skipClick = false; return; } // the end of a drag, not a click
        if (auto it = std::find(m_pageButtons.begin(), m_pageButtons.end(), btn); it != m_pageButtons.end()) {
            auto sel = it - m_pageButtons.begin();
            //do it later
            //SetSelection(sel);
            
            wxCommandEvent evt = wxCommandEvent(wxCUSTOMEVT_NOTEBOOK_SEL_CHANGED);
            evt.SetId(sel);
            wxPostEvent(this->GetParent(), evt);
        }
    });
    Slic3r::GUI::wxGetApp().UpdateDarkUI(btn);
    m_pageButtons.insert(m_pageButtons.begin() + n, btn);
    // Labeled tabs get proportion 1 so they share the tab region equally (Chrome style)
    // Icon-only stay fixed (proportion 0) at their own min size
    wxSizerFlags flags = text.empty() ? wxSizerFlags(0) : wxSizerFlags(1);
    m_buttons_sizer->Insert(n, btn, flags.Align(wxALIGN_CENTER_VERTICAL));
    m_pageKeys.insert(m_pageKeys.begin() + n, bmp_name);
    if (m_selection >= (int) n) ++m_selection; // the selected page moved up; its button keeps its colour
    ApplyTabLayout();
    return true;
}

void ButtonsListCtrl::RemovePage(size_t n)
{
    Button* btn = m_pageButtons[n];
    m_pageButtons.erase(m_pageButtons.begin() + n);
    m_pageKeys.erase(m_pageKeys.begin() + n);
    if (m_selection == (int) n) m_selection = -1;
    else if (m_selection > (int) n) --m_selection;
    m_buttons_sizer->Detach(btn);
    if (m_dragTab == btn) { m_dragTab = nullptr; m_dragging = false; }
#if __WXOSX__
    RemoveChild(btn);
#else
    btn->Reparent(nullptr);
#endif
    btn->Destroy();
    ApplyTabLayout();
}

static std::vector<std::string> fusion_tab_list(const std::string &setting)
{
    std::vector<std::string> list;
    auto *cfg = Slic3r::GUI::wxGetApp().app_config;
    if (cfg != nullptr && !cfg->get(setting).empty())
        boost::split(list, cfg->get(setting), boost::is_any_of(","));
    return list;
}

bool ButtonsListCtrl::TabCanHide(const std::string &key)
{
    return !key.empty() && key != "tab_fusion_settings" && key != "tab_home_active" && key != "tab_3d_active" && key != "tab_preview_active";
}

bool ButtonsListCtrl::TabHidden(const std::string &key)
{
    const auto hidden = fusion_tab_list("fusion_tabs_hidden");
    return TabCanHide(key) && std::find(hidden.begin(), hidden.end(), key) != hidden.end();
}

void ButtonsListCtrl::ApplyTabLayout()
{
    // the saved order first; tabs it doesn't know follow the tab they normally come after
    const auto saved = fusion_tab_list("fusion_tabs_order");
    m_order.clear();
    for (const std::string &key : saved)
        for (size_t i = 0; i < m_pageKeys.size(); ++i)
            if (m_pageKeys[i] == key && std::find(m_order.begin(), m_order.end(), (int) i) == m_order.end()) m_order.push_back((int) i);
    for (size_t i = 0; i < m_pageKeys.size(); ++i) {
        if (std::find(m_order.begin(), m_order.end(), (int) i) != m_order.end()) continue;
        auto before = i > 0 ? std::find(m_order.begin(), m_order.end(), (int) i - 1) : m_order.end();
        if (i > 0 && before != m_order.end()) m_order.insert(before + 1, (int) i);
        else m_order.insert(i == 0 ? m_order.begin() : m_order.end(), (int) i);
    }

    for (Button *btn : m_pageButtons) m_buttons_sizer->Detach(btn);
    for (int page : m_order) {
        Button *btn = m_pageButtons[page];
        // Labeled tabs share the room equally, icon-only ones keep their size
        m_buttons_sizer->Add(btn, wxSizerFlags(btn->GetLabel().empty() ? 0 : 1).Align(wxALIGN_CENTER_VERTICAL));
        // a hidden tab still shows while its page is open (for example when a message leads to the Device tab)
        const bool show = page == m_selection || !TabHidden(m_pageKeys[page]);
        btn->Show(show);
        m_buttons_sizer->Show(btn, show);
    }
    m_sizer->Layout();
    Refresh();
}

void ButtonsListCtrl::OnTabMouse(wxMouseEvent &event, Button *btn)
{
    event.Skip();
    const int x = ScreenToClient(btn->ClientToScreen(event.GetPosition())).x;
    if (event.LeftDown()) {
        m_dragTab   = btn;
        m_dragX     = x;
        m_dragging  = false;
        m_skipClick = false;
        return;
    }
    if (m_dragTab == nullptr) return;
    if (event.LeftUp()) {
        const bool was = m_dragging;
        m_dragTab  = nullptr;
        m_dragging = false;
        if (was) {
            m_skipClick = true;
            CallAfter([this]() { m_skipClick = false; });
            btn->SetCursor(wxNullCursor);
            std::vector<std::string> keys;
            for (int page : m_order) keys.push_back(m_pageKeys[page]);
            if (auto *cfg = Slic3r::GUI::wxGetApp().app_config) {
                // keep the place of tabs that aren't there at the moment
                for (const std::string &old : fusion_tab_list("fusion_tabs_order"))
                    if (std::find(keys.begin(), keys.end(), old) == keys.end()) keys.push_back(old);
                cfg->set("fusion_tabs_order", boost::algorithm::join(keys, ","));
                cfg->save();
            }
        }
        return;
    }
    if (!event.Dragging() || !event.LeftIsDown()) return;
    if (!m_dragging) {
        if (std::abs(x - m_dragX) < 10 * em_unit(this) / 10) return;
        m_dragging = true;
        btn->SetCursor(wxCursor(wxCURSOR_SIZEWE));
    }
    // take the place of the tab under the pointer once past its middle
    const int page = int(std::find(m_pageButtons.begin(), m_pageButtons.end(), btn) - m_pageButtons.begin());
    auto      from = std::find(m_order.begin(), m_order.end(), page);
    if (from == m_order.end()) return;
    for (auto to = m_order.begin(); to != m_order.end(); ++to) {
        Button *other = m_pageButtons[*to];
        if (to == from || !other->IsShown()) continue;
        const wxRect r   = other->GetRect();
        const int    mid = r.x + r.width / 2;
        if ((to < from && x < mid) || (to > from && x > mid)) {
            if (to > from) { // the furthest one passed
                auto last = to;
                for (auto t = to; t != m_order.end(); ++t) {
                    Button *b = m_pageButtons[*t];
                    if (b->IsShown() && x > b->GetRect().x + b->GetRect().width / 2) last = t;
                }
                std::rotate(from, from + 1, last + 1);
            } else
                std::rotate(to, from, from + 1);
            // show the new order (without saving it yet)
            for (Button *b : m_pageButtons) m_buttons_sizer->Detach(b);
            for (int p : m_order) {
                Button    *b    = m_pageButtons[p];
                const bool show = b->IsShown();
                m_buttons_sizer->Add(b, wxSizerFlags(b->GetLabel().empty() ? 0 : 1).Align(wxALIGN_CENTER_VERTICAL));
                m_buttons_sizer->Show(b, show);
            }
            m_sizer->Layout();
            Refresh();
            break;
        }
    }
}

bool ButtonsListCtrl::SetPageImage(size_t n, const std::string& bmp_name) const
{
    if (n >= m_pageButtons.size())
        return false;
     
    // BBS
    //return m_pageButtons[n]->SetBitmap_(bmp_name);
    ScalableBitmap bitmap(NULL, bmp_name);
    //m_pageButtons[n]->SetBitmap_(bitmap);
    return true;
}

void ButtonsListCtrl::SetPageText(size_t n, const wxString& strText)
{
    Button* btn = m_pageButtons[n];
    btn->SetLabel(strText);
    // keep the hover tooltip in sync with the (possibly truncated) label
    if (!strText.empty()) btn->SetToolTip(strText);
}

void ButtonsListCtrl::SetPageToolTip(size_t n, const wxString &strToolTip)
{
    if (n >= m_pageButtons.size()) return;
    m_pageButtons[n]->SetToolTip(strToolTip);
}

wxString ButtonsListCtrl::GetPageText(size_t n) const
{
    Button* btn = m_pageButtons[n];
    return btn->GetLabel();
}

//#endif // _WIN32

void Notebook::Init()
{
    // We don't need any border as we don't have anything to separate the
    // page contents from.
    SetInternalBorder(0);

    // No effects by default.
    m_showEffect = m_hideEffect = wxSHOW_EFFECT_NONE;

    m_showTimeout = m_hideTimeout = 0;

    /* On Linux, Gstreamer wxMediaCtrl does not seem to get along well with
     * 32-bit X11 visuals (the overlay does not work).  Is this a wxWindows
     * bug?  Is this a Gstreamer bug?  No idea, but it is our problem ... 
     * and anyway, this transparency thing just isn't all that interesting,
     * so we just don't do it on Linux. 
     */
#ifndef __WXGTK__
    SetBackgroundStyle(wxBG_STYLE_TRANSPARENT);
#endif
}
