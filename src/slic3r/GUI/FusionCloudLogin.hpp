#ifndef slic3r_GUI_FusionCloudLogin_hpp_
#define slic3r_GUI_FusionCloudLogin_hpp_

// Solar3D Fusion: Snapmaker account sign-in. Snapmaker's own sign-in page (id.snapmaker.com) opens in a
// window; when the user has signed in, the page sends the browser to the local return address with the
// account token, which Fusion picks up. With the token Fusion lists the printers bound to the account
// (name, model, serial number and the printer's local IP), so the U1 can be connected in one click.

#include <string>
#include <vector>
#include <wx/dialog.h>

class wxWebView;

namespace Slic3r {
namespace GUI {

class SnapmakerLoginDialog : public wxDialog
{
public:
    explicit SnapmakerLoginDialog(wxWindow *parent);
    std::string token() const { return m_token; }

private:
    bool take_token(const wxString &url);
    wxWebView  *m_browser{nullptr};
    std::string m_token;
};

struct SnapmakerDevice
{
    std::string id, sn, name, model, ip;
    bool        online{false};
};

namespace SnapmakerCloud {
// shows the sign-in window (main thread); saves the token in Fusion's settings
bool        sign_in(wxWindow *parent, std::string &err);
bool        signed_in();
void        sign_out();
std::string account_name();
// the printers bound to the account (safe to call from a worker thread)
bool        list_devices(std::vector<SnapmakerDevice> &out, std::string &err);
} // namespace SnapmakerCloud

} // namespace GUI
} // namespace Slic3r

#endif
