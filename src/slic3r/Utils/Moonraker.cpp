#include "Moonraker.hpp"

#include <sstream>
#include <boost/format.hpp>
#include <boost/log/trivial.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>

#include "slic3r/GUI/I18N.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "Http.hpp"

namespace pt = boost::property_tree;

namespace Slic3r {

Moonraker::Moonraker(DynamicPrintConfig *config)
    : m_host(config->opt_string("print_host"))
    , m_apikey(config->opt_string("printhost_apikey"))
    , m_cafile(config->opt_string("printhost_cafile"))
{
    // Moonraker's own port when only an IP was typed and the web UI sits elsewhere is handled by the user;
    // a plain IP works because Fluidd/Mainsail proxy /server/ to Moonraker on port 80.
}

const char* Moonraker::get_name() const { return "Moonraker"; }

void Moonraker::set_auth(Http &http) const
{
    if (!m_apikey.empty())
        http.header("X-Api-Key", m_apikey);
    if (!m_cafile.empty())
        http.ca_file(m_cafile);
}

std::string Moonraker::make_url(const std::string &path) const
{
    std::string host = m_host;
    while (!host.empty() && host.back() == '/') host.pop_back();
    if (host.find("http://") != 0 && host.find("https://") != 0)
        host = "http://" + host;
    return host + "/" + path;
}

bool Moonraker::test(wxString &msg) const
{
    bool res = true;
    auto url = make_url("server/info");
    BOOST_LOG_TRIVIAL(info) << boost::format("%1%: Get server info at: %2%") % get_name() % url;

    auto http = Http::get(std::move(url));
    set_auth(http);
    http.on_error([&](std::string body, std::string error, unsigned status) {
            BOOST_LOG_TRIVIAL(error) << boost::format("%1%: Error getting server info: %2%, HTTP %3%, body: `%4%`") % get_name() % error % status % body;
            res = false;
            msg = format_error(body, error, status);
        })
        .on_complete([&](std::string body, unsigned) {
            BOOST_LOG_TRIVIAL(debug) << boost::format("%1%: Got server info: %2%") % get_name() % body;
            try {
                std::stringstream ss(body);
                pt::ptree ptree;
                pt::read_json(ss, ptree);
                if (!ptree.get_child_optional("result")) {
                    res = false;
                    msg = _L("This doesn't look like a Klipper (Moonraker) printer.");
                }
            } catch (const std::exception &) {
                res = false;
                msg = _L("Couldn't read the printer's reply. Is this a Klipper (Moonraker) printer?");
            }
        })
        .perform_sync();
    return res;
}

wxString Moonraker::get_test_ok_msg() const
{
    return _L("Connected to the Klipper printer (Moonraker).");
}

wxString Moonraker::get_test_failed_msg(wxString &msg) const
{
    return _L("Could not connect to the Klipper printer (Moonraker)") + ": " + msg;
}

bool Moonraker::upload(PrintHostUpload upload_data, ProgressFn progress_fn, ErrorFn error_fn) const
{
    wxString test_msg;
    if (!test(test_msg)) {
        error_fn(std::move(test_msg));
        return false;
    }

    bool res = true;
    const auto filename = upload_data.upload_path.filename().string();
    const auto subdir   = upload_data.upload_path.parent_path().string();
    const bool start    = upload_data.post_action == PrintHostPostUploadAction::StartPrint;

    BOOST_LOG_TRIVIAL(info) << boost::format("%1%: Uploading %2% as %3% (print: %4%)") % get_name() % upload_data.source_path % filename % start;

    auto http = Http::post(make_url("server/files/upload"));
    set_auth(http);
    http.form_add("root", "gcodes");
    if (!subdir.empty())
        http.form_add("path", subdir);
    http.form_add("print", start ? "true" : "false")
        .form_add_file("file", upload_data.source_path.string(), filename)
        .on_complete([&](std::string body, unsigned status) {
            BOOST_LOG_TRIVIAL(debug) << boost::format("%1%: File uploaded: HTTP %2%: %3%") % get_name() % status % body;
        })
        .on_error([&](std::string body, std::string error, unsigned status) {
            BOOST_LOG_TRIVIAL(error) << boost::format("%1%: Error uploading file: %2%, HTTP %3%, body: `%4%`") % get_name() % error % status % body;
            error_fn(format_error(body, error, status));
            res = false;
        })
        .on_progress([&](Http::Progress progress, bool &cancel) {
            progress_fn(std::move(progress), cancel);
            if (cancel)
                res = false;
        })
        .perform_sync();
    return res;
}

} // namespace Slic3r
