#ifndef slic3r_FusionPlateList_hpp_
#define slic3r_FusionPlateList_hpp_

// Solar3D Fusion: the sidebar's list of plates by printer:
//   Plate 1, 3, 5
//   Bambu Lab A1 0.4 nozzle
// A click on a number selects that plate. The link in the corner puts one printer on every plate.

#include <wx/panel.h>
#include <functional>
#include <string>
#include <vector>

namespace Slic3r { namespace GUI {

class FusionPlateList : public wxPanel
{
public:
    struct Group { wxString printer; std::vector<int> plates; }; // plates: 0-based

    explicit FusionPlateList(wxWindow *parent);
    void set_groups(const std::vector<Group> &groups, int current);

    std::function<void(int)> on_plate;     // a plate number was clicked
    std::function<void()>    on_one_printer;

private:
    struct Hit { wxRect rect; int plate; }; // plate -1: the "one printer" link
    std::vector<Group> m_groups;
    std::vector<Hit>   m_hits;
    int m_current{-1};
    int m_hover{-1};     // index in m_hits
    int m_height{0};

    int  layout(wxDC &dc, bool draw); // returns the height needed for the current width
    void update_height();
    int  hit(const wxPoint &p) const;
};

}} // namespace Slic3r::GUI

#endif
