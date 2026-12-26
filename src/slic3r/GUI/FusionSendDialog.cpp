#include "FusionSendDialog.hpp"

#include "GUI_App.hpp"
#include "I18N.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/ComboBox.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/StateColor.hpp"
#include "Widgets/SwitchButton.hpp"
#include "slic3r/Utils/FlashforgeCloud.hpp"
#include "slic3r/Utils/FlashforgeHost.hpp"
#include "slic3r/Utils/Http.hpp"
#include "libslic3r/AppConfig.hpp"

#include <wx/dcmemory.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/statbmp.h>
#include <wx/textctrl.h>

#include <boost/algorithm/string.hpp>
#include <boost/log/trivial.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <thread>

namespace Slic3r { namespace GUI {

// not in the app's light/dark colour tables on purpose: the recolouring pass leaves them alone
static wxColour send_bg() { return wxGetApp().dark_mode() ? wxColour("#2B2B2F") : wxColour("#FDFDFD"); }
static wxColour send_text() { return wxGetApp().dark_mode() ? wxColour("#F3F3F5") : wxColour("#252D2F"); }
static wxColour send_muted() { return wxGetApp().dark_mode() ? wxColour("#B9BCC0") : wxColour("#666A6D"); }
static wxColour send_warn() { return wxGetApp().dark_mode() ? wxColour("#FFB454") : wxColour("#B35900"); }

static wxBitmap swatch(wxWindow *win, const std::string &hex, bool empty)
{
    const int  s = win->FromDIP(18);
    wxBitmap   bmp(s, s, 24);
    wxMemoryDC dc(bmp);
    dc.SetBackground(wxBrush(send_bg()));
    dc.Clear();
    wxColour c(wxString::FromUTF8(hex.c_str()));
    dc.SetPen(wxPen(send_muted(), 1));
    if (empty || !c.IsOk()) {
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRoundedRectangle(0, 0, s, s, s / 5);
        dc.DrawLine(3, s - 4, s - 4, 3);
    } else {
        dc.SetBrush(wxBrush(c));
        dc.DrawRoundedRectangle(0, 0, s, s, s / 5);
    }
    dc.SelectObject(wxNullBitmap);
    return bmp;
}

static std::string main_type(const std::string &type)
{
    const std::string t = boost::to_upper_copy(boost::trim_copy(type));
    return t.substr(0, t.find_first_of(" -"));
}

static double colour_distance(const std::string &a, const std::string &b)
{
    wxColour x(wxString::FromUTF8(a.c_str())), y(wxString::FromUTF8(b.c_str()));
    if (!x.IsOk() || !y.IsOk()) return 200.;
    const double r = x.Red() - y.Red(), g = x.Green() - y.Green(), l = x.Blue() - y.Blue();
    return std::sqrt(0.30 * r * r + 0.59 * g * g + 0.11 * l * l); // 0..255
}

static wxStaticText *text(wxWindow *parent, const wxString &label, const wxFont &font, const wxColour &colour)
{
    auto *t = new wxStaticText(parent, wxID_ANY, label);
    t->SetFont(font);
    t->SetForegroundColour(colour);
    t->SetBackgroundColour(send_bg());
    return t;
}

static Button *send_button(wxWindow *parent, const wxString &label, bool primary)
{
    auto *b = new Button(parent, label);
    b->SetCornerRadius(parent->FromDIP(13));
    b->SetPaddingSize(wxSize(parent->FromDIP(14), parent->FromDIP(5)));
    b->SetFont(Label::Body_13);
    const bool dark = wxGetApp().dark_mode();
    if (primary) {
        b->SetBackgroundColor(StateColor(std::pair{dark ? wxColour("#47474D") : wxColour("#DCDCDD"), (int) StateColor::Disabled},
                                         std::pair{ThemeColor::BrandGreenPressed, (int) StateColor::Pressed},
                                         std::pair{ThemeColor::BrandGreenHovered, (int) StateColor::Hovered},
                                         std::pair{ThemeColor::BrandGreen, (int) StateColor::Normal}));
        b->SetBorderColor(StateColor(std::pair{dark ? wxColour("#47474D") : wxColour("#DCDCDD"), (int) StateColor::Disabled},
                                     std::pair{ThemeColor::BrandGreen, (int) StateColor::Normal}));
        b->SetTextColor(StateColor(std::pair{wxColour("#FFFFFE"), (int) StateColor::Normal}));
    } else {
        b->SetBackgroundColor(StateColor(std::pair{dark ? wxColour("#55555C") : wxColour("#D9D9D9"), (int) StateColor::Hovered},
                                         std::pair{dark ? wxColour("#47474D") : wxColour("#EEEEEE"), (int) StateColor::Normal}));
        b->SetBorderColor(StateColor(std::pair{dark ? wxColour("#47474D") : wxColour("#EEEEEE"), (int) StateColor::Normal}));
        b->SetTextColor(StateColor(std::pair{send_text(), (int) StateColor::Normal}));
    }
    return b;
}

FusionSendDialog::FusionSendDialog(wxWindow *parent, const Printer &printer, const wxString &file_name, const std::vector<Filament> &filaments)
    : DPIDialog(parent, wxID_ANY, wxString::Format(_L("Send to %s"), printer.name), wxDefaultPosition, wxDefaultSize, wxCAPTION | wxCLOSE_BOX)
    , m_printer(printer)
    , m_filaments(filaments)
    , m_alive(std::make_shared<bool>(true))
{
    SetBackgroundColour(send_bg());
    SetFont(Label::Body_13);
    const int gap = FromDIP(20);
    auto *main = new wxBoxSizer(wxVERTICAL);

    main->Add(text(this, _L("File name"), Label::Body_12, send_muted()), 0, wxLEFT | wxRIGHT | wxTOP, gap);
    m_name = new wxTextCtrl(this, wxID_ANY, file_name, wxDefaultPosition, wxSize(FromDIP(440), -1), wxBORDER_SIMPLE);
    m_name->SetFont(Label::Body_14);
    m_name->SetBackgroundColour(wxGetApp().dark_mode() ? wxColour("#37373D") : wxColour("#FEFEFE"));
    m_name->SetForegroundColour(send_text());
    main->Add(m_name, 0, wxEXPAND | wxLEFT | wxRIGHT, gap);

    auto *head = new wxBoxSizer(wxHORIZONTAL);
    head->Add(text(this, _L("Filaments"), Label::Head_14, send_text()), 0, wxALIGN_CENTER_VERTICAL);
    head->AddStretchSpacer();
    m_retry = send_button(this, _L("Read again"), false);
    m_retry->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { read_printer(); });
    head->Add(m_retry, 0, wxALIGN_CENTER_VERTICAL);
    main->Add(head, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap);

    m_status = text(this, "", Label::Body_12, send_muted());
    main->Add(m_status, 0, wxLEFT | wxRIGHT, gap);
    m_rows = new wxBoxSizer(wxVERTICAL);
    main->Add(m_rows, 0, wxEXPAND | wxLEFT | wxRIGHT, gap);
    m_note = text(this, "", Label::Body_12, send_warn());
    main->Add(m_note, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap);
    m_note->Hide();

    AppConfig *cfg = wxGetApp().app_config;
    auto option = [&](const wxString &label, const std::string &key, bool def) {
        auto *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(text(this, label, Label::Body_14, send_text()), 1, wxALIGN_CENTER_VERTICAL);
        auto *sw = new SwitchButton(this);
        sw->SetBackgroundColour(send_bg());
        sw->SetValue(cfg && cfg->has(key) ? cfg->get(key) == "1" : def);
        sw->Bind(wxEVT_TOGGLEBUTTON, [key](wxCommandEvent &e) {
            e.Skip();
            auto *s = static_cast<SwitchButton *>(e.GetEventObject());
            if (AppConfig *c = wxGetApp().app_config) c->set(key, s->GetValue() ? "1" : "0");
        });
        row->Add(sw, 0, wxALIGN_CENTER_VERTICAL);
        main->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap);
        return sw;
    };
    m_level = option(_L("Level the bed before printing"), "fusion_ff_level", true);
    m_flow  = option(_L("Flow calibration before printing"), "fusion_ff_flow", false);

    auto *buttons = new wxBoxSizer(wxHORIZONTAL);
    buttons->AddStretchSpacer();
    auto *cancel = send_button(this, _L("Cancel"), false);
    cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { EndModal(wxID_CANCEL); });
    m_upload = send_button(this, _L("Upload only"), false);
    m_upload->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { finish(false); });
    m_print = send_button(this, _L("Upload and print"), true);
    m_print->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { finish(true); });
    buttons->Add(cancel, 0, wxRIGHT, FromDIP(8));
    buttons->Add(m_upload, 0, wxRIGHT, FromDIP(8));
    buttons->Add(m_print, 0);
    main->Add(buttons, 0, wxEXPAND | wxALL, gap);

    SetSizer(main);
    read_printer();
    main->SetSizeHints(this);
    CenterOnParent();
}

FusionSendDialog::~FusionSendDialog() { *m_alive = false; }

void FusionSendDialog::read_printer()
{
    m_ready = false;
    m_print->Enable(false);
    m_upload->Enable(false);
    m_retry->Enable(false);
    m_status->SetLabel(_L("Reading the loaded filaments from the printer…"));
    if (boost::istarts_with(m_printer.host, "cloud:")) FlashforgeCloud::inst().load_saved_session();

    std::shared_ptr<bool> alive = m_alive;
    const Printer         pr    = m_printer;
    std::thread([this, alive, pr]() {
        std::string reply, err;
        bool        ok = false;
        std::vector<FusionSlot> slots;
        try {
            if (boost::istarts_with(pr.host, "cloud:")) {
                ok = FlashforgeCloud::inst().device_detail_json(pr.host.substr(6), reply, err);
            } else {
                auto http = Http::post(FlashforgeHost::detail_url(pr.host));
                http.header("Content-Type", "application/json").set_post_body(FlashforgeHost::detail_body(pr.serial, pr.code))
                    .timeout_connect(4).timeout_max(8)
                    .on_complete([&](std::string b, unsigned) { reply = b; ok = true; })
                    .on_error([&](std::string, std::string e, unsigned) { err = "Can't reach the printer: " + e; })
                    .perform_sync();
            }
            if (ok) ok = fusion_parse_ff_slots(reply, slots, err);
        } catch (const std::exception &e) {
            ok  = false;
            err = e.what();
        }
        wxGetApp().CallAfter([this, alive, ok, err, slots]() {
            if (!*alive) return; // the window was closed meanwhile
            m_slots = slots;
            on_slots(ok, err);
        });
    }).detach();
}

void FusionSendDialog::on_slots(bool ok, const std::string &err)
{
    m_retry->Enable(true);
    m_known = ok;
    if (!ok) {
        BOOST_LOG_TRIVIAL(warning) << "Fusion: couldn't read the filament slots: " << err;
        m_slots.assign(m_printer.expect_ifs ? 4 : 1, FusionSlot());
        m_status->SetLabel(wxString::FromUTF8(err.c_str()) + (m_printer.expect_ifs ? " " + _L("Choose the slots yourself, or read again.") : wxString()));
        m_status->Wrap(FromDIP(440));
    } else if (m_slots.size() > 1)
        m_status->SetLabel(_L("Choose the slot each filament prints from."));
    else
        m_status->SetLabel(_L("This printer has no filament station: it prints from the spool holder."));
    m_ifs   = m_slots.size() > 1;
    m_ready = true;
    m_print->Enable(true);
    m_upload->Enable(true);
    build_rows();
    update_note();
    Layout();
    Fit();
}

std::vector<int> FusionSendDialog::best_slots() const
{
    std::vector<int> best(m_filaments.size(), -1);
    std::set<int>    taken;
    const bool any_loaded = std::any_of(m_slots.begin(), m_slots.end(), [](const FusionSlot &s) { return s.loaded; });
    for (size_t i = 0; i < m_filaments.size(); ++i) {
        const Filament &f = m_filaments[i];
        if (!any_loaded) { best[i] = std::min<int>(f.tool, int(m_slots.size()) - 1); continue; }
        double score = 1e18;
        for (size_t s = 0; s < m_slots.size(); ++s) {
            const FusionSlot &sl = m_slots[s];
            double d = colour_distance(f.colour, sl.colour);
            if (!sl.loaded) d += 10000;
            if (main_type(sl.type) != main_type(f.type)) d += 1000;
            if (taken.count(int(s))) d += 400; // two filaments share a slot only when nothing else fits
            if (int(s) == f.tool) d -= 1;      // equal: keep the usual order
            if (d < score) { score = d; best[i] = int(s); }
        }
        taken.insert(best[i]);
    }
    return best;
}

void FusionSendDialog::build_rows()
{
    Freeze();
    m_rows->Clear(true);
    m_combos.clear();
    const std::vector<int> best = best_slots();
    for (size_t i = 0; i < m_filaments.size(); ++i) {
        const Filament &f = m_filaments[i];
        auto *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticBitmap(this, wxID_ANY, swatch(this, f.colour, false)), 0, wxALIGN_CENTER_VERTICAL);
        row->Add(text(this, wxString::Format("%d   %s", f.tool + 1, wxString::FromUTF8(f.type.c_str())), Label::Body_14, send_text()), 1,
                 wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
        if (m_ifs) {
            auto *c = new ComboBox(this, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(240), FromDIP(30)), 0, nullptr, wxCB_READONLY);
            c->SetKeepDropArrow(true);
            for (size_t s = 0; s < m_slots.size(); ++s) {
                const FusionSlot &sl = m_slots[s];
                wxString label = wxString::Format(_L("Slot %d"), int(s) + 1);
                if (sl.loaded) label += wxString::FromUTF8("  ·  ") + (sl.type.empty() ? _L("Unknown") : wxString::FromUTF8(sl.type.c_str()));
                else if (m_known) label += wxString::FromUTF8("  ·  ") + _L("empty");
                c->Append(label, swatch(this, sl.colour, !sl.loaded));
            }
            if (m_filaments.size() == 1) c->Append(_L("Spool holder (no filament station)"), swatch(this, "", true));
            c->SetSelection(best[i]);
            c->Bind(wxEVT_COMBOBOX, [this](wxCommandEvent &e) { e.Skip(); update_note(); });
            row->Add(c, 0, wxALIGN_CENTER_VERTICAL);
            m_combos.push_back(c);
        }
        m_rows->Add(row, 0, wxEXPAND | wxTOP, FromDIP(10));
    }
    Thaw();
}

void FusionSendDialog::update_note()
{
    wxString note;
    auto add = [&note](const wxString &line) { note += (note.empty() ? "" : "\n") + line; };
    const bool any_loaded = std::any_of(m_slots.begin(), m_slots.end(), [](const FusionSlot &s) { return s.loaded; });
    std::map<int, int> uses;
    for (size_t i = 0; i < m_combos.size(); ++i) {
        const int s = m_combos[i]->GetSelection();
        if (s < 0 || s >= (int) m_slots.size()) continue;
        const FusionSlot &sl = m_slots[s];
        ++uses[s];
        if (any_loaded && !sl.loaded)
            add(wxString::Format(_L("Slot %d is empty."), s + 1));
        else if (sl.loaded && !sl.type.empty() && main_type(sl.type) != main_type(m_filaments[i].type))
            add(wxString::Format(_L("Filament %d was sliced as %s, but slot %d has %s."), m_filaments[i].tool + 1,
                                 wxString::FromUTF8(m_filaments[i].type.c_str()), s + 1, wxString::FromUTF8(sl.type.c_str())));
    }
    for (const auto &u : uses)
        if (u.second > 1) add(wxString::Format(_L("%d filaments print from slot %d, so they come out in the same colour."), u.second, u.first + 1));
    if (!m_ifs && m_ready && m_filaments.size() > 1)
        add(_L("The plate uses several filaments, but this printer can't change filament by itself."));
    m_note->SetLabel(note);
    m_note->Wrap(FromDIP(440));
    m_note->Show(!note.empty());
    Layout();
    Fit();
}

void FusionSendDialog::finish(bool start)
{
    if (!m_ready || m_name->GetValue().Trim().empty()) return;
    m_start = start;
    if (AppConfig *cfg = wxGetApp().app_config) cfg->save();
    EndModal(wxID_OK);
}

void FusionSendDialog::apply_to(PrintHostUpload &upload) const
{
    wxString name = m_name->GetValue();
    name.Trim().Trim(false);
    for (const char *bad : {"/", "\\", ":", "*", "?", "\"", "<", ">", "|"}) name.Replace(bad, "_");
    upload.upload_path      = into_path(name);
    upload.post_action      = m_start ? PrintHostPostUploadAction::StartPrint : PrintHostPostUploadAction::None;
    upload.level_bed        = m_level->GetValue();
    upload.flow_calibration = m_flow->GetValue();
    upload.slots_chosen     = true;
    upload.tool_slots.clear();
    auto hex = [](const std::string &c) { return c.size() >= 7 && c[0] == '#' ? c.substr(0, 7) : std::string("#FFFFFF"); };
    for (size_t i = 0; i < m_combos.size() && i < m_filaments.size(); ++i) {
        const int s = m_combos[i]->GetSelection();
        if (s < 0 || s >= (int) m_slots.size()) continue; // the spool holder
        PrintHostToolSlot t;
        t.tool        = m_filaments[i].tool;
        t.slot        = s + 1;
        t.material    = m_slots[s].loaded && !m_slots[s].type.empty() ? m_slots[s].type : m_filaments[i].type;
        t.tool_colour = hex(m_filaments[i].colour);
        t.slot_colour = m_slots[s].loaded && !m_slots[s].colour.empty() ? hex(m_slots[s].colour) : t.tool_colour;
        upload.tool_slots.push_back(t);
    }
}

}} // namespace Slic3r::GUI
