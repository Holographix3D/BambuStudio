#ifndef slic3r_FlashforgeCloud_hpp_
#define slic3r_FlashforgeCloud_hpp_

// Solar3D Fusion: Flashforge cloud (WAN) through Flashforge's own FlashNetwork library, loaded at run
// time from the user's Flash Studio installation (Fusion does not ship it). Gives account sign-in,
// the account's printers, live status, pause / resume / stop / light, and printing over the cloud,
// so the printer does not have to be in LAN-only mode.

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace Slic3r {

class FlashforgeCloud
{
public:
    static FlashforgeCloud &inst();

    struct Device { std::string id, name, model, status, serial, topic; };
    struct ToolMap { int tool{0}; int slot{1}; std::string material, colour, slot_colour; };

    // finds FlashNetwork.dll in Flash Studio's folder and loads it (once); err explains what is missing
    bool        ensure_loaded(std::string &err);
    std::string library_path() const { return m_lib_path; }
    std::string library_version() const { return m_version; }

    bool        sign_in(const std::string &email, const std::string &password, std::string &err);
    bool        restore_session(std::string &err); // uses the saved refresh token
    void        load_saved_session();               // reads the saved sign-in (call on the main thread)
    void        sign_out();
    bool        signed_in() const;
    std::string account_name() const;

    bool list_devices(std::vector<Device> &out, std::string &err);
    // the printer's status as the same JSON the LAN /detail call returns: {"code":0,"detail":{...}}
    bool device_detail_json(const std::string &dev_id, std::string &json, std::string &err);
    bool job_control(const std::string &dev_id, const std::string &action, std::string &err); // pause / continue / cancel
    bool light(const std::string &dev_id, bool on, std::string &err);
    bool state_control(const std::string &dev_id, const std::string &action, std::string &err); // "setClearPlatform"
    bool send_print(const std::string &dev_id, const std::string &gcode_path, const std::string &dst_name, bool start,
                    const std::vector<ToolMap> &mapping, bool level_bed, bool flow_calibration, const std::function<bool(double)> &progress, std::string &err);

private:
    FlashforgeCloud() = default;
    bool  load_locked(std::string &err);
    bool  after_token_locked(std::string &err);
    bool  ensure_connection_locked(std::string &err);
    bool  refresh_locked(std::string &err);
    void  save_tokens_locked();
    bool  device_by_id_locked(const std::string &dev_id, Device &out, std::string &err);
    std::string message_for(int code, const char *server_msg) const;

    mutable std::recursive_mutex m_mutex;
    void       *m_lib{nullptr};
    bool        m_loaded{false};
    bool        m_load_tried{false};
    bool        m_session_loaded{false};
    std::mutex  m_saved_mutex;                  // guards the saved sign-in below (never held for long)
    std::string m_saved_refresh, m_saved_email; // read from Fusion's settings on the main thread
    std::string m_load_error;
    std::string m_lib_path, m_version;

    std::string m_client_id, m_access, m_refresh, m_uid, m_nick, m_email;
    std::string m_user_topic;
    std::vector<std::string> m_common_topics;
    void       *m_conn{nullptr};
    std::atomic<int> m_conn_status{-1}; // 0 connected, 1 disconnected
    std::map<std::string, Device> m_devices;
    std::map<std::string, std::string> m_job_ids; // the job each printer is running

public:
    // library entry points (filled by load_locked); public so the C callbacks can use them
    struct Api;
    Api *api{nullptr};
    void on_conn_status(int status) { m_conn_status = status; }
    std::string client_id() const { return m_client_id; }
    std::string access_token() const { return m_access; }
};

} // namespace Slic3r

#endif
