#include "FusionPlateList.hpp"

#include "GUI_App.hpp"
#include "I18N.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/StateColor.hpp"

#include <wx/dcbuffer.h>
#include <wx/dcclient.h>

namespace Slic3r { namespace GUI {

// not in the app's light/dark colour tables on purpose: the recolouring pass leaves them alone
static wxColour list_bg() { return wxGetApp().dark_mode() ? wxColour("#2D2D31") : wxColour("#FFFFFF"); }
static wxColour list_text() { return wxGetApp().dark_mode() ? wxColour("#F3F3F5") : wxColour("#252D2F"); }
static wxColour list_muted() { return wxGetApp().dark_mode() ? wxColour("#B9BCC0") : wxColour("#666A6D"); }
static wxColour list_accent() { const wxColour c = StateColor::CurrentAccent(); return c.IsOk() ? c : wxColour("#00AE43"); }
static wxColour list_chip() { return wxGetApp().dark_mode() ? wxColour("#44444A") : wxColour("#ECEEF1"); }
static wxColour list_chip_hover() { return wxGetApp().dark_mode() ? wxColour("#57575E") : wxColour("#DDE0E5"); }

FusionPlateList::FusionPlateList(wxWindow *parent) : wxPanel(parent, wxID_ANY)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Hide();
    Bind(wxEVT_PAINT, [this](wxPaintEvent &) {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(list_bg()));
        dc.Clear();
        layout(dc, true);
    });
    Bind(wxEVT_SIZE, [this](wxSizeEvent &e) { e.Skip(); update_height(); Refresh(); });
    Bind(wxEVT_MOTION, [this](wxMouseEvent &e) {
        const int h = hit(e.GetPosition());
        if (h == m_hover) return;
        m_hover = h;
        SetCursor(h >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        Refresh();
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent &) { if (m_hover != -1) { m_hover = -1; Refresh(); } });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent &e) {
        const int h = hit(e.GetPosition());
        if (h < 0) return;
        const int plate = m_hits[h].plate;
        // later: the click may change this list
        CallAfter([this, plate]() {
            if (plate < 0) { if (on_one_printer) on_one_printer(); }
            else if (on_plate) on_plate(plate);
        });
    });
}

int FusionPlateList::hit(const wxPoint &p) const
{
    for (size_t i = 0; i < m_hits.size(); ++i)
        if (m_hits[i].rect.Contains(p)) return int(i);
    return -1;
}

void FusionPlateList::set_groups(const std::vector<Group> &groups, int current)
{
    m_groups  = groups;
    m_current = current;
    m_hover   = -1;
    size_t plates = 0;
    for (const Group &g : groups) plates += g.plates.size();
    const bool show = plates > 1;
    if (show) update_height();
    if (IsShown() != show) {
        Show(show);
        m_height = 0;
        if (show) update_height();
        if (GetParent()) { GetParent()->Layout(); GetParent()->FitInside(); }
    }
    Refresh();
}

void FusionPlateList::update_height()
{
    if (m_groups.empty() || GetClientSize().x < FromDIP(60)) return;
    wxClientDC dc(this);
    const int h = layout(dc, false);
    if (h == m_height) return;
    m_height = h;
    SetMinSize(wxSize(-1, h));
    CallAfter([this]() { if (GetParent()) { GetParent()->Layout(); GetParent()->FitInside(); } });
}

int FusionPlateList::layout(wxDC &dc, bool draw)
{
    m_hits.clear();
    const int left = FromDIP(12), right = GetClientSize().x - FromDIP(12);
    int       y    = FromDIP(8);

    auto put = [&](const wxString &t, const wxFont &f, const wxColour &c, int x, int max_w) {
        dc.SetFont(f);
        wxString s = max_w > 0 ? wxControl::Ellipsize(t, dc, wxELLIPSIZE_END, max_w) : t;
        if (draw) { dc.SetTextForeground(c); dc.DrawText(s, x, y); }
        return dc.GetTextExtent(s);
    };

    // heading and the link
    const wxString link = _L("Use one printer for all…");
    dc.SetFont(Label::Body_12);
    const wxSize   ls = dc.GetTextExtent(link);
    const wxRect   lr(right - ls.x, y, ls.x, ls.y);
    const bool     link_hover = m_hover == 0;
    if (draw) {
        wxColour accent = list_accent();
        dc.SetTextForeground(accent);
        dc.DrawText(link, lr.x, lr.y);
        if (link_hover) { dc.SetPen(wxPen(accent)); dc.DrawLine(lr.x, lr.GetBottom(), lr.GetRight(), lr.GetBottom()); }
    }
    m_hits.push_back({lr, -1});
    y += put(_L("Plates by printer"), Label::Body_12, list_muted(), left, lr.x - left - FromDIP(8)).y + FromDIP(6);

    const int chip_h = FromDIP(22), gap = FromDIP(5);
    for (const Group &g : m_groups) {
        dc.SetFont(Label::Body_13);
        const wxString word = g.plates.size() == 1 ? _L("Plate") : _L("Plates");
        const wxSize   ws   = dc.GetTextExtent(word);
        if (draw) { dc.SetTextForeground(list_text()); dc.DrawText(word, left, y + (chip_h - ws.y) / 2); }
        const int first = left + ws.x + FromDIP(8);
        int       x     = first;
        for (int plate : g.plates) {
            const wxString n  = wxString::Format("%d", plate + 1);
            const wxSize   ns = dc.GetTextExtent(n);
            const int      w  = std::max(ns.x + FromDIP(12), chip_h);
            if (x + w > right && x > first) { x = first; y += chip_h + gap; }
            const wxRect r(x, y, w, chip_h);
            if (draw) {
                const bool cur = plate == m_current;
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.SetBrush(wxBrush(cur ? list_accent() : int(m_hits.size()) == m_hover ? list_chip_hover() : list_chip()));
                dc.DrawRoundedRectangle(r, FromDIP(6));
                dc.SetTextForeground(cur ? wxColour("#FFFFFE") : list_text());
                dc.DrawText(n, r.x + (w - ns.x) / 2, r.y + (chip_h - ns.y) / 2);
            }
            m_hits.push_back({r, plate});
            x += w + gap;
        }
        y += chip_h + FromDIP(3);
        y += put(g.printer, Label::Body_12, list_muted(), left, right - left).y + FromDIP(8);
    }
    return y;
}

}} // namespace Slic3r::GUI
