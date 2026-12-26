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
#include "FlashforgeCloud.hpp"

#include <boost/asio.hpp>
#include <boost/nowide/fstream.hpp>
#include <chrono>
#include <thread>
#include <set>
#include <regex>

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

bool FlashforgeHost::is_cloud() const { return boost::istarts_with(m_host, "cloud:"); }

bool FlashforgeHost::test(wxString &msg) const
{
    if (is_cloud()) {
        // Solar3D Fusion: printing through the Flashforge cloud (signed in on the Device tab)
        std::string json, err;
        if (!FlashforgeCloud::inst().device_detail_json(m_host.substr(6), json, err)) {
            msg = wxString::FromUTF8(err.c_str());
            return false;
        }
        return true;
    }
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

static std::string base64_encode(const std::string &in)
{
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, valb = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) { out.push_back(tbl[(val >> valb) & 0x3F]); valb -= 6; }
    }
    if (valb > -6) out.push_back(tbl[((val << 8) >> (valb + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

// Which tools (T0..T3) the G-code uses, with each filament's colour and type from the G-code's settings block.
// Used to send a multi-colour print through the IFS: tool N -> IFS slot N+1.
std::string FlashforgeHost::ifs_mapping_json(const boost::filesystem::path &gcode, int &tool_count)
{
    tool_count = 0;
    std::set<int> used;
    std::vector<std::string> colours, types;
    boost::nowide::ifstream f(gcode.string(), std::ios::binary);
    if (!f)
        return "[]";
    std::string line;
    static const std::regex tool_re("^T([0-9]+)\\b");
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() >= 2 && line[0] == 'T' && isdigit((unsigned char) line[1])) {
            std::smatch m;
            if (std::regex_search(line, m, tool_re)) {
                const std::string num = m[1].str();
                if (num.size() <= 2) used.insert(std::atoi(num.c_str())); // T255 / T1000 ... aren't filaments
            }
        } else if (boost::starts_with(line, "; filament_colour = ")) {
            boost::split(colours, line.substr(20), boost::is_any_of(";"));
        } else if (boost::starts_with(line, "; filament_type = ")) {
            boost::split(types, line.substr(18), boost::is_any_of(";"));
        }
    }
    used.erase(-1);
    if (used.size() <= 1)
        return "[]"; // one colour: no IFS mapping needed
    std::string json = "[";
    for (int t : used) {
        if (t < 0 || t > 3) continue;
        std::string col = t < (int) colours.size() ? boost::trim_copy(colours[t]) : "#FFFFFF";
        if (col.size() > 7) col = col.substr(0, 7); // drop alpha
        if (col.empty() || col[0] != '#') col = "#FFFFFF";
        std::string type = t < (int) types.size() ? boost::trim_copy(types[t]) : "PLA";
        if (type.empty()) type = "PLA";
        if (json.size() > 1) json += ",";
        json += "{\"toolId\":" + std::to_string(t) + ",\"slotId\":" + std::to_string(t + 1) + ",\"materialName\":\"" + json_escape(type) +
                "\",\"toolMaterialColor\":\"" + col + "\",\"slotMaterialColor\":\"" + col + "\"}";
        ++tool_count;
    }
    json += "]";
    if (tool_count <= 1) { tool_count = 0; return "[]"; }
    return json;
}

// Flashforge printers answer an empty UDP packet (multicast 225.0.0.9:8899/19000, broadcast :48899)
// with their name, serial number and ports.
std::vector<FlashforgeHost::Found> FlashforgeHost::discover(int wait_ms)
{
    std::vector<Found> found;
    try {
        namespace ip = boost::asio::ip;
        boost::asio::io_context io;
        ip::udp::socket sock(io);
        sock.open(ip::udp::v4());
        sock.set_option(boost::asio::socket_base::broadcast(true));
        sock.set_option(boost::asio::socket_base::reuse_address(true));
        sock.bind(ip::udp::endpoint(ip::address_v4::any(), 0));
        sock.non_blocking(true);
        boost::system::error_code ec;
        const char empty = 0;
        auto send = [&](const char *addr, unsigned short port) {
            sock.send_to(boost::asio::buffer(&empty, 0), ip::udp::endpoint(ip::make_address(addr, ec), port), 0, ec);
        };
        for (int round = 0; round < 2; ++round) {
            send("225.0.0.9", 8899);
            send("225.0.0.9", 19000);
            send("255.255.255.255", 48899);
            send("255.255.255.255", 8899);
            send("255.255.255.255", 19000);
        }
        std::set<std::string> seen;
        auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
        char buf[2048];
        while (std::chrono::steady_clock::now() < until) {
            ip::udp::endpoint from;
            size_t n = sock.receive_from(boost::asio::buffer(buf, sizeof(buf)), from, 0, ec);
            if (ec == boost::asio::error::would_block || ec == boost::asio::error::try_again || n == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
                continue;
            }
            if (ec) { std::this_thread::sleep_for(std::chrono::milliseconds(40)); continue; }
            if (n < 140) continue;
            Found f;
            f.ip = from.address().to_string();
            if (seen.count(f.ip)) continue;
            auto str_at = [&](size_t off, size_t len) {
                std::string s(buf + off, std::min(len, n - off));
                size_t z = s.find('\0');
                if (z != std::string::npos) s.resize(z);
                return s;
            };
            f.name = str_at(0, n >= 276 ? 0x84 : 0x80);
            if (n >= 276)
                f.serial = str_at(0x92, 128);
            seen.insert(f.ip);
            found.push_back(f);
        }
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(warning) << "Flashforge discovery failed: " << e.what();
    }
    return found;
}

bool FlashforgeHost::control(const std::string &host, const std::string &serial, const std::string &check_code,
                             const std::string &cmd, const std::string &args_json, wxString &msg)
{
    bool ok = false;
    std::string body = "{\"serialNumber\":\"" + json_escape(serial) + "\",\"checkCode\":\"" + json_escape(check_code) +
                       "\",\"payload\":{\"cmd\":\"" + json_escape(cmd) + "\",\"args\":" + args_json + "}}";
    auto http = Http::post((boost::format("http://%1%:8898/control") % ip_of(host)).str());
    http.header("Content-Type", "application/json")
        .set_post_body(body)
        .timeout_connect(5)
        .on_complete([&](std::string reply, unsigned) { ok = reply_ok(reply, msg); })
        .on_error([&](std::string reply, std::string error, unsigned status) { ok = false; msg = wxString::FromUTF8(error.c_str()); })
        .perform_sync();
    return ok;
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

    // multi-colour prints go through the IFS: tool N -> slot N+1
    int tool_count = 0;
    std::string mapping;
    if (upload_data.slots_chosen) {
        mapping = "[";
        for (const PrintHostToolSlot &t : upload_data.tool_slots) {
            if (mapping.size() > 1) mapping += ",";
            mapping += "{\"toolId\":" + std::to_string(t.tool) + ",\"slotId\":" + std::to_string(t.slot) + ",\"materialName\":\"" +
                       json_escape(t.material) + "\",\"toolMaterialColor\":\"" + json_escape(t.tool_colour) + "\",\"slotMaterialColor\":\"" +
                       json_escape(t.slot_colour) + "\"}";
            ++tool_count;
        }
        mapping += "]";
    } else
        mapping = ifs_mapping_json(upload_data.source_path, tool_count);
    const bool use_ifs = tool_count > (upload_data.slots_chosen ? 0 : 1);
    BOOST_LOG_TRIVIAL(info) << "Flashforge: IFS mapping " << mapping;

    if (is_cloud()) {
        std::vector<FlashforgeCloud::ToolMap> maps;
        try {
            std::stringstream ss(mapping);
            pt::ptree arr;
            pt::read_json(ss, arr);
            for (const auto &it : arr) {
                FlashforgeCloud::ToolMap m;
                m.tool     = it.second.get<int>("toolId", 0);
                m.slot     = it.second.get<int>("slotId", 1);
                m.material = it.second.get<std::string>("materialName", "PLA");
                m.colour   = it.second.get<std::string>("toolMaterialColor", "#FFFFFF");
                m.slot_colour = it.second.get<std::string>("slotMaterialColor", m.colour);
                maps.push_back(m);
            }
        } catch (...) { maps.clear(); }
        size_t total = 0;
        try { total = (size_t) fs::file_size(upload_data.source_path); } catch (...) {}
        std::string err;
        bool ok = FlashforgeCloud::inst().send_print(m_host.substr(6), upload_data.source_path.string(), filename, start, maps, upload_data.level_bed, upload_data.flow_calibration,
            [&](double frac) {
                bool cancel = false;
                Http::Progress p(0, 0, total, (size_t) (frac * double(total)));
                progress_fn(std::move(p), cancel);
                return !cancel;
            }, err);
        if (!ok) error_fn(wxString::FromUTF8(err.c_str()));
        return ok;
    }

    bool res = true;
    auto http = Http::post((boost::format("http://%1%:8898/uploadGcode") % ip_of(m_host)).str());
    http.header("serialNumber", m_serial)
        .header("checkCode", m_check_code)
        .header("fileSize", file_size)
        .header("printNow", start ? "true" : "false")
        .header("levelingBeforePrint", upload_data.level_bed ? "true" : "false")
        .header("flowCalibration", upload_data.flow_calibration ? "true" : "false")
        .header("firstLayerInspection", "false")
        .header("timeLapseVideo", "false")
        .header("useMatlStation", use_ifs ? "true" : "false")
        .header("gcodeToolCnt", std::to_string(tool_count))
        .header("materialMappings", base64_encode(mapping))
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
