#ifndef slic3r_Moonraker_hpp_
#define slic3r_Moonraker_hpp_

// Solar3D Fusion: upload + start prints on Klipper printers through Moonraker
// (Snapmaker U1, FLSun, Enders running Klipper, Voron, ...).

#include <string>
#include <wx/string.h>
#include "PrintHost.hpp"

namespace Slic3r {

class DynamicPrintConfig;
class Http;

class Moonraker : public PrintHost
{
public:
    explicit Moonraker(DynamicPrintConfig *config);
    ~Moonraker() override = default;

    const char* get_name() const override;
    bool test(wxString &curl_msg) const override;
    wxString get_test_ok_msg() const override;
    wxString get_test_failed_msg(wxString &msg) const override;
    bool upload(PrintHostUpload upload_data, ProgressFn progress_fn, ErrorFn error_fn) const override;
    bool has_auto_discovery() const override { return false; }
    bool can_test() const override { return true; }
    PrintHostPostUploadActions get_post_upload_actions() const override { return PrintHostPostUploadAction::StartPrint; }
    std::string get_host() const override { return m_host; }

private:
    std::string m_host;
    std::string m_apikey;
    std::string m_cafile;
    void set_auth(Http &http) const;
    std::string make_url(const std::string &path) const;
};

} // namespace Slic3r

#endif
