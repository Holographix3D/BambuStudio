#include "FlashforgeHost.hpp"

#include <sstream>
#include <cstring>
#include <boost/format.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/algorithm/string.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>

#include "slic3r/GUI/I18N.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "Http.hpp"

namespace pt = boost::property_tree;
namespace fs = boost::filesystem;

namespace Slic3r {

FlashforgeHost::FlashforgeHost(DynamicPrintConfig *config)
    : m_host(config->opt_string("print_host"))
    , m_serial(config->opt_string("printhost_user"))
    , m_check_code(config->opt_string("printhost_apikey"))
{
    boost::trim(m_serial);
    boost::trim(m_check_code);
}

const char* FlashforgeHost::get_name() const { return "Flashforge"; }

std::string FlashforgeHost::ip_of(const std::string &host)
{
    std::string h = host;
    for (const char *p : { "http://", "https://" })
        if (boost::istarts_with(h, p)) h = h.substr(strlen(p));
    size_t cut = h.find_first_of("/:");
    if (cut != std::string::npos) h = h.substr(0, cut);
    boost::trim(h);
    return h;
}

std::string FlashforgeHost::detail_url(const std::string &host)
{
    return (boost::format("http://%1%:8898/detail") % ip_of(host)).str();
}

static std::string json_escape(const std::string &s)
{
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c >= 0x20) o += c;
    }
    return o;
}

std::string FlashforgeHost::detail_body(const std::string &serial, const std::string &check_code)
{
    return "{\"serialNumber\":\"" + json_escape(serial) + "\",\"checkCode\":\"" + json_escape(check_code) + "\"}";
}

bool FlashforgeHost::reply_ok(const std::string &body, wxString &msg)
{
    try {
        std::stringstream ss(body);
        pt::ptree tree;
        pt::read_json(ss, tree);
        int code = tree.get<int>("code", -1);
        if (code == 0) return true;
        std::string m = tree.get<std::string>("message", "");
        msg = m.empty() ? _L("The printer refused the request. Check the serial number and check code.") : wxString::FromUTF8(m.c_str());
        return false;
    } catch (const std::exception &) {
        msg = _L("Couldn't read the printer's reply. Is this a Flashforge AD5X / Adventurer 5M on its normal firmware?");
        return false;
    }
}

bool FlashforgeHost::test(wxString &msg) const
{
    if (m_serial.empty() || m_check_code.empty()) {
        msg = _L("Enter the printer's serial number (in \"User\") and check code (in \"API Key\"). Both are on the printer's screen.");
        return false;
    }
    bool res = true;
    auto http = Http::post(detail_url(m_host));
    http.header("Content-Type", "application/json")
        .set_post_body(detail_body(m_serial, m_check_code))
        .timeout_connect(5)
        .on_complete([&](std::string body, unsigned) { res = reply_ok(body, msg); })
        .on_error([&](std::string body, std::string error, unsigned status) {
            res = false;
            msg = format_error(body, error, status);
        })
        .perform_sync();
    return res;
}

wxString FlashforgeHost::get_test_ok_msg() const
{
    return _L("Connected to the Flashforge printer.");
}

wxString FlashforgeHost::get_test_failed_msg(wxString &msg) const
{
    return _L("Could not connect to the Flashforge printer") + ": " + msg;
}

bool FlashforgeHost::upload(PrintHostUpload upload_data, ProgressFn progress_fn, ErrorFn error_fn) const
{
    wxString test_msg;
    if (!test(test_msg)) {
        error_fn(std::move(test_msg));
        return false;
    }

    std::string filename = upload_data.upload_path.filename().string();
    // The printer only lists .gcode / .gx / .3mf files
    if (!boost::iends_with(filename, ".gcode") && !boost::iends_with(filename, ".gx") && !boost::iends_with(filename, ".3mf"))
        filename += ".gcode";

    std::string file_size = "0";
    try { file_size = std::to_string(fs::file_size(upload_data.source_path)); } catch (...) {}

    const bool start = upload_data.post_action == PrintHostPostUploadAction::StartPrint;
    BOOST_LOG_TRIVIAL(info) << boost::format("Flashforge: uploading %1% as %2% (print: %3%)") % upload_data.source_path % filename % start;

    bool res = true;
    auto http = Http::post((boost::format("http://%1%:8898/uploadGcode") % ip_of(m_host)).str());
    http.header("serialNumber", m_serial)
        .header("checkCode", m_check_code)
        .header("fileSize", file_size)
        .header("printNow", start ? "true" : "false")
        .header("levelingBeforePrint", "true")
        .header("flowCalibration", "false")
        .header("firstLayerInspection", "false")
        .header("timeLapseVideo", "false")
        .header("useMatlStation", "false")   // single colour for now; IFS colour mapping comes later
        .header("gcodeToolCnt", "0")
        .header("materialMappings", "W10=") // base64 of "[]"
        .form_add_file("gcodeFile", upload_data.source_path.string(), filename)
        .on_complete([&](std::string body, unsigned status) {
            wxString msg;
            if (!reply_ok(body, msg)) {
                BOOST_LOG_TRIVIAL(error) << boost::format("Flashforge: upload rejected: HTTP %1% body: %2%") % status % body;
                error_fn(msg);
                res = false;
            }
        })
        .on_error([&](std::string body, std::string error, unsigned status) {
            BOOST_LOG_TRIVIAL(error) << boost::format("Flashforge: upload failed: %1%, HTTP %2%, body: %3%") % error % status % body;
            error_fn(format_error(body, error, status));
            res = false;
        })
        .on_progress([&](Http::Progress progress, bool &cancel) {
            progress_fn(std::move(progress), cancel);
            if (cancel) res = false;
        })
        .perform_sync();
    return res;
}

} // namespace Slic3r
