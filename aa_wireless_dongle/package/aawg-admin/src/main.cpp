#include "tls_server.h"

#include <charconv>
#include <climits>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <sys/stat.h>

namespace {
int integer(const std::string &s, int minimum = 1, int maximum = INT_MAX) {
    int n = 0;
    auto end = s.data() + s.size();
    auto result = std::from_chars(s.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end || n < minimum || n > maximum)
        throw std::invalid_argument("invalid numeric argument");
    return n;
}

Config parse_args(int argc, char **argv) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        std::string option = argv[i];
        if (option == "--service-mode") {
            cfg.service_mode = true;
            continue;
        }
        if (++i == argc || !*argv[i]) throw std::invalid_argument("missing option value");
        std::string value = argv[i];
        if (option == "--boot-dir")
            cfg.boot_dir = value;
        else if (option == "--state-dir")
            cfg.state_dir = value;
        else if (option == "--report-file")
            cfg.report_file = value;
        else if (option == "--report-cmd")
            cfg.report_cmd = value;
        else if (option == "--web-file")
            cfg.web_file = value;
        else if (option == "--bind-ip") {
            if (!private_ip(value)) throw std::invalid_argument("unsafe bind IP");
            cfg.bind_ip = value;
        } else if (option == "--port")
            cfg.port = integer(value, 0, 65535);
        else if (option == "--port-file")
            cfg.port_file = value;
        else if (option == "--user")
            cfg.user = value;
        else if (option == "--session-ttl")
            cfg.session_ttl = integer(value);
        else if (option == "--lockout-seconds")
            cfg.lockout_seconds = integer(value);
        else if (option == "--max-failures")
            cfg.max_failures = integer(value);
        else if (option == "--io-timeout-ms")
            cfg.io_timeout_ms = integer(value);
        else
            throw std::invalid_argument("unknown option");
    }
    return cfg;
}
} // namespace

int main(int argc, char **argv) {
    try {
        umask(0077);
        Config config = parse_args(argc, argv);
        std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_server_method()),
                                                              SSL_CTX_free);
        if (!ctx || !SSL_CTX_set_min_proto_version(ctx.get(), TLS1_2_VERSION))
            throw std::runtime_error("cannot initialize TLS");
        AdminState state(config);
        if (!state.initialize(ctx.get())) {
            std::cerr
                << "No active enrollment or authorized service session, administration disabled\n";
            return 0;
        }
        serve(config, state, ctx.get());
    } catch (const std::exception &error) {
        std::cerr << "aawg-admin: " << error.what() << '\n';
        return 1;
    }
}
