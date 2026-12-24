#ifndef slic3r_FlashforgeHost_hpp_
#define slic3r_FlashforgeHost_hpp_

// Solar3D Fusion: send prints to Flashforge AD5X / Adventurer 5M series on stock firmware,
// through the printer's local network API (port 8898).
// Connection settings: Host = printer IP, User = serial number, API key = check code
// (both shown on the printer: Settings > Network / About).

#include <string>
#include <vector>
#include <boost/filesystem/path.hpp>
#include <wx/string.h>
#include "PrintHost.hpp"

namespace Slic3r {

class DynamicPrintConfig;

class FlashforgeHost : public PrintHost
{
public:
    explicit FlashforgeHost(DynamicPrintConfig *config);
    ~FlashforgeHost() override = default;

    const char* get_name() const override;
    bool test(wxString &curl_msg) const override;
    wxString get_test_ok_msg() const override;
    wxString get_test_failed_msg(wxString &msg) const override;
    bool upload(PrintHostUpload upload_data, ProgressFn progress_fn, ErrorFn error_fn) const override;
    bool has_auto_discovery() const override { return false; }
    bool can_test() const override { return true; }
    PrintHostPostUploadActions get_post_upload_actions() const override { return PrintHostPostUploadAction::StartPrint; }
    std::string get_host() const override { return m_host; }

    // Shared with the Device tab's live status panel
    static std::string ip_of(const std::string &host);
    static std::string detail_url(const std::string &host);
    static std::string detail_body(const std::string &serial, const std::string &check_code);
    // true if the reply is {"code":0,...}; otherwise msg gets the printer's message
    static bool reply_ok(const std::string &body, wxString &msg);
    // printers found on the local network (empty UDP probe)
    struct Found { std::string ip, name, serial; };
    static std::vector<Found> discover(int wait_ms = 2500);
    // /control command, e.g. jobCtl_cmd {"jobID":"","action":"pause"} or lightControl_cmd {"status":"open"}
    static bool control(const std::string &host, const std::string &serial, const std::string &check_code,
                        const std::string &cmd, const std::string &args_json, wxString &msg);
    // IFS colour mapping for a G-code file (tool N -> slot N+1); tool_count 0 = single colour
    static std::string ifs_mapping_json(const boost::filesystem::path &gcode, int &tool_count);

private:
    bool is_cloud() const; // print_host "cloud:<device id>" = through the Flashforge cloud
    std::string m_host;
    std::string m_serial;
    std::string m_check_code;
};

} // namespace Slic3r

#endif
