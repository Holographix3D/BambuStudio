#ifndef slic3r_FusionSendDialog_hpp_
#define slic3r_FusionSendDialog_hpp_

// Solar3D Fusion: the window for sending a print to a Flashforge printer (AD5X, Adventurer 5M).
// It reads what is loaded in the filament station (IFS) and lets the user choose the slot for every filament of the plate.

#include "GUI_Utils.hpp"
#include "slic3r/Utils/PrintHost.hpp"

#include <memory>
#include <string>
#include <vector>

class wxStaticText;
class wxBoxSizer;
class wxTextCtrl;
class ComboBox;
class Button;
class SwitchButton;

namespace Slic3r { namespace GUI {

// a filament slot as the printer reports it (AD5X IFS, U1 toolheads)
struct FusionSlot
{
    bool        loaded{false};
    std::string type, colour;
};
// Flashforge /detail answer -> slots; one entry for printers without a filament station
bool fusion_parse_ff_slots(const std::string &json, std::vector<FusionSlot> &slots, std::string &err);

class FusionSendDialog : public DPIDialog
{
public:
    struct Filament { int tool{0}; std::string type, colour; };
    struct Printer  { std::string host, serial, code; wxString name; bool expect_ifs{false}; };

    FusionSendDialog(wxWindow *parent, const Printer &printer, const wxString &file_name, const std::vector<Filament> &filaments);
    ~FusionSendDialog() override;

    // fills in the file name, slots and options chosen
    void apply_to(PrintHostUpload &upload) const;

protected:
    void on_dpi_changed(const wxRect &) override { Fit(); Refresh(); }

private:
    Printer                 m_printer;
    std::vector<Filament>   m_filaments;
    std::vector<FusionSlot> m_slots;
    std::vector<ComboBox *> m_combos;
    std::shared_ptr<bool>   m_alive;
    bool                    m_ifs{false};
    bool                    m_start{false};
    bool                    m_ready{false};
    bool                    m_known{false}; // the printer told what is loaded
    wxTextCtrl   *m_name{nullptr};
    wxStaticText *m_status{nullptr};
    wxStaticText *m_note{nullptr};
    wxBoxSizer   *m_rows{nullptr};
    Button       *m_retry{nullptr}, *m_upload{nullptr}, *m_print{nullptr};
    SwitchButton *m_level{nullptr}, *m_flow{nullptr};

    void read_printer();
    void on_slots(bool ok, const std::string &err);
    void build_rows();
    void update_note();
    void finish(bool start);
    std::vector<int> best_slots() const; // for each filament, the slot index that fits best
};

}} // namespace Slic3r::GUI

#endif
