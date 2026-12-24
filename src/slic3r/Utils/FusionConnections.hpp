#ifndef slic3r_FusionConnections_hpp_
#define slic3r_FusionConnections_hpp_

// Solar3D Fusion: printer connections (AD5X, U1, other Klipper printers) are kept in Fusion's own
// settings, per printer model, instead of in the printer profile. Connecting therefore never makes a
// new "- Copy" printer profile, every nozzle variant of a model shares the same connection, and
// switching printers never marks the profile as changed.

#include <string>

namespace Slic3r {

class DynamicPrintConfig;

struct FusionConnection
{
    // "ff" = Flashforge on the local network, "ffcloud" = Flashforge cloud, "kl" = Klipper / Moonraker
    std::string kind;
    std::string host;    // IP / address (LAN); empty for cloud
    std::string serial;  // Flashforge serial number
    std::string code;    // Flashforge check code (LAN)
    std::string dev_id;  // Flashforge cloud device id
    std::string name;    // printer name shown on the device page
    bool empty() const { return kind.empty(); }
};

// the printer model a connection is stored under ("Flashforge AD5X", "Snapmaker U1", ...)
std::string fusion_connection_key(const DynamicPrintConfig &printer_cfg);
bool        fusion_get_connection(const DynamicPrintConfig &printer_cfg, FusionConnection &out);
void        fusion_set_connection(const DynamicPrintConfig &printer_cfg, const FusionConnection &conn);
void        fusion_clear_connection(const DynamicPrintConfig &printer_cfg);

// Fill in the stored Fusion connection (host_type, print_host, printhost_user, printhost_apikey).
// Returns true if there was one. Main thread only (reads Fusion's settings).
bool fusion_patch_connection(DynamicPrintConfig &cfg);
// while Bambu's connection settings window is open, its own address is used
void fusion_set_patch_paused(bool paused);

// Printers that get the Fusion device page, setup page and sidebar extras
bool fusion_is_flashforge(const DynamicPrintConfig &printer_cfg);
bool fusion_is_klipper(const DynamicPrintConfig &printer_cfg);

} // namespace Slic3r

#endif
