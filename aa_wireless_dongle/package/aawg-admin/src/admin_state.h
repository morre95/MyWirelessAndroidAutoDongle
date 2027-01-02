#pragma once

#include "files.h"

#include <chrono>
#include <mutex>
#include <openssl/ssl.h>
#include <set>
#include <string>
#include <vector>

struct Config {
    std::string boot_dir = "/boot", state_dir = "/persist/aawg-admin";
    std::string report_cmd = "/usr/bin/aawgd-diagnostics", report_file;
    std::string web_file = "/usr/share/aawg-admin/index.html", port_file, user, bind_ip;
    int port = -1, session_ttl = 3600, lockout_seconds = 300, max_failures = 5,
        io_timeout_ms = 3000;
    bool service_mode = false;
};

struct Response {
    int status;
    std::string body;
    int retry_after = 0;
    bool html = false;
};

bool private_ip(const std::string &ip);

class AdminState {
  public:
    explicit AdminState(const Config &config);
    bool initialize(SSL_CTX *ctx);
    void drop_privileges();
    std::string ip;
    int port = 0;

    Response info();
    Response enroll(const std::string &body);
    bool authorize(const std::string &header, bool logout);

  private:
    using Clock = std::chrono::steady_clock;
    struct Session {
        std::string hash;
        int64_t expires;
        Clock::time_point deadline;
    };
    const Config &config;
    Fd dir;
    std::mutex mutex;
    std::set<std::string> consumed, revoked;
    std::vector<Session> sessions;
    std::string device, fingerprint, pending, salt, code_hash;
    int iterations = 0, failures = 0;
    int64_t pending_until = 0, locked_until = 0;
    Clock::time_point window_end{}, lock_end{};
    bool healthy = true;

    void restore(const std::string &data);
    void save();
    void close_window();
    void prune_sessions();
    std::string identity_fields() const;
};
