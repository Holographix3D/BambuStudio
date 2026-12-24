#include "FusionConnections.hpp"

#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/AppConfig.hpp"
#include "slic3r/GUI/GUI_App.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <sstream>

namespace pt = boost::property_tree;

namespace Slic3r {

static const char *SECTION = "fusion_connections";
static bool        s_patch_paused = false;

void fusion_set_patch_paused(bool paused) { s_patch_paused = paused; }

std::string fusion_connection_key(const DynamicPrintConfig &cfg)
{
    std::string model = cfg.has("printer_model") ? cfg.opt_string("printer_model") : "";
    if (model.empty() && cfg.has("printer_settings_id")) model = cfg.opt_string("printer_settings_id");
    return model;
}

bool fusion_get_connection(const DynamicPrintConfig &cfg, FusionConnection &out)
{
    out = FusionConnection();
    AppConfig *app = GUI::wxGetApp().app_config;
    const std::string key = fusion_connection_key(cfg);
    if (app == nullptr || key.empty() || !app->has(SECTION, key))
        return false;
    try {
        std::stringstream ss(app->get(SECTION, key));
        pt::ptree t;
        pt::read_json(ss, t);
        out.kind   = t.get<std::string>("kind", "");
        out.host   = t.get<std::string>("host", "");
        out.serial = t.get<std::string>("serial", "");
        out.code   = t.get<std::string>("code", "");
        out.dev_id = t.get<std::string>("dev_id", "");
        out.name   = t.get<std::string>("name", "");
    } catch (...) {
        out = FusionConnection();
        return false;
    }
    return !out.empty();
}

void fusion_set_connection(const DynamicPrintConfig &cfg, const FusionConnection &c)
{
    AppConfig *app = GUI::wxGetApp().app_config;
    const std::string key = fusion_connection_key(cfg);
    if (app == nullptr || key.empty())
        return;
    pt::ptree t;
    t.put("kind", c.kind);
    t.put("host", c.host);
    t.put("serial", c.serial);
    t.put("code", c.code);
    t.put("dev_id", c.dev_id);
    t.put("name", c.name);
    std::stringstream ss;
    pt::write_json(ss, t, false);
    std::string v = ss.str();
    boost::trim(v);
    app->set(SECTION, key, v);
    app->save();
}

void fusion_clear_connection(const DynamicPrintConfig &cfg)
{
    AppConfig *app = GUI::wxGetApp().app_config;
    const std::string key = fusion_connection_key(cfg);
    if (app == nullptr || key.empty() || !app->has(SECTION, key))
        return;
    app->erase(SECTION, key);
    app->save();
}

bool fusion_patch_connection(DynamicPrintConfig &cfg)
{
    // A connection made on the Device tab wins; without one the profile's own address is used.
    // (The connection settings window clears the stored one when it changes the address.)
    if (s_patch_paused)
        return false; // the connection settings window is open: test what is typed there
    FusionConnection c;
    if (!fusion_get_connection(cfg, c))
        return false;
    if (c.kind == "ff" || c.kind == "ffcloud") {
        cfg.set_key_value("host_type", new ConfigOptionEnum<PrintHostType>(htFlashforge));
        cfg.set_key_value("print_host", new ConfigOptionString(c.kind == "ffcloud" ? "cloud:" + c.dev_id : c.host));
        cfg.set_key_value("printhost_user", new ConfigOptionString(c.serial));
        cfg.set_key_value("printhost_apikey", new ConfigOptionString(c.kind == "ffcloud" ? "" : c.code));
        return true;
    }
    if (c.kind == "kl") {
        cfg.set_key_value("host_type", new ConfigOptionEnum<PrintHostType>(htMoonraker));
        cfg.set_key_value("print_host", new ConfigOptionString(c.host));
        cfg.set_key_value("printhost_user", new ConfigOptionString(""));
        cfg.set_key_value("printhost_apikey", new ConfigOptionString(""));
        return true;
    }
    return false;
}

static std::string lower(std::string s)
{
    boost::to_lower(s);
    return s;
}

bool fusion_is_flashforge(const DynamicPrintConfig &cfg)
{
    std::string m = lower(cfg.has("printer_model") ? cfg.opt_string("printer_model") : "");
    if (m.find("flashforge") != std::string::npos || m.find("ad5x") != std::string::npos || m.find("adventurer 5m") != std::string::npos)
        return true;
    const auto *ht = cfg.option<ConfigOptionEnum<PrintHostType>>("host_type");
    return ht && ht->value == htFlashforge;
}

bool fusion_is_klipper(const DynamicPrintConfig &cfg)
{
    if (fusion_is_flashforge(cfg))
        return false;
    std::string m = lower(cfg.has("printer_model") ? cfg.opt_string("printer_model") : "");
    if (m.find("snapmaker u1") != std::string::npos)
        return true;
    const auto *ht = cfg.option<ConfigOptionEnum<PrintHostType>>("host_type");
    if (ht && ht->value == htMoonraker)
        return true;
    return cfg.has("gcode_flavor") && cfg.opt_serialize("gcode_flavor") == "klipper";
}

} // namespace Slic3r
