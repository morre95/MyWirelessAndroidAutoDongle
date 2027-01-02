#include "tls_server.h"
#include "report_reader.h"

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <charconv>
#include <csignal>
#include <fcntl.h>
#include <future>
#include <iostream>
#include <map>
#include <openssl/err.h>
#include <poll.h>
#include <sstream>

namespace {
using namespace std::chrono;
using std::string;
using Deadline = steady_clock::time_point;
constexpr size_t request_limit = 4096;
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> stopping{false};

void stop(int) { stopping.store(true, std::memory_order_relaxed); }

struct Request {
    string method, path, body;
    std::map<string, string> headers;
    size_t length = 0;
};

string lower(string value) {
    for (char &c : value) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return value;
}

bool has_ctl(const string &s, bool allow_tab) {
    for (unsigned char c : s) {
        if (c == 0x7f || (c < 0x20 && !(allow_tab && c == '\t'))) return true;
    }
    return false;
}

bool parse_headers(const string &block, Request &request) {
    auto line = block.find("\r\n");
    string first_line = block.substr(0, line);
    if (has_ctl(first_line, false)) return false;
    std::istringstream first(first_line);
    string version, extra;
    if (!(first >> request.method >> request.path >> version) || version != "HTTP/1.1" ||
        first >> extra)
        return false;
    while (line != string::npos) {
        auto start = line + 2;
        line = block.find("\r\n", start);
        auto field = block.substr(start, line - start);
        auto split = field.find(':');
        if (split == string::npos || split == 0) return false;
        string name = lower(field.substr(0, split));
        if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789!#$%&'*+-.^_|~\x60") !=
                string::npos ||
            name == "transfer-encoding")
            return false;
        string value = field.substr(split + 1);
        if (has_ctl(value, true)) return false;
        auto first_non = value.find_first_not_of(" \t");
        if (first_non == string::npos) {
            value.clear();
        } else {
            value = value.substr(first_non, value.find_last_not_of(" \t") - first_non + 1);
        }
        if (!request.headers.emplace(name, value).second) return false;
        if (name == "content-length") {
            auto end = value.data() + value.size();
            auto r = std::from_chars(value.data(), end, request.length);
            if (r.ec != std::errc{} || r.ptr != end) return false;
        }
    }
    auto host = request.headers.find("host");
    if (host == request.headers.end() || host->second.empty() ||
        host->second.find_first_of(" \t/@") != string::npos)
        return false;
    return true;
}

Response error(int status, const string &message) {
    return {status, "{\"error\":\"" + message + "\"}"};
}

Response route(const Config &config, AdminState &state, Request &r) {
    bool get = r.path == "/" || r.path == "/api/v1/info" || r.path == "/api/v1/report";
    bool post = r.path == "/api/v1/enroll" || r.path == "/api/v1/logout";
    if (!get && !post) return error(404, "not_found");
    if (r.method != (get ? "GET" : "POST")) return error(405, "method_not_allowed");
    if (r.path == "/") {
        try {
            return {200, read_file(config.web_file, 256 * 1024), 0, true};
        } catch (const std::exception &) {
            return error(404, "not_found");
        }
    }
    if (r.path == "/api/v1/info") return state.info();
    if (r.path == "/api/v1/enroll") {
        if (r.body.size() > 512) return error(413, "request_too_large");
        auto type = lower(r.headers["content-type"]);
        type = type.substr(0, type.find(';'));
        type.erase(type.find_last_not_of(" \t") + 1);
        if (type != "application/json") return error(415, "unsupported_media_type");
        return state.enroll(r.body);
    }
    if (!state.authorize(r.headers["authorization"], post)) return error(401, "unauthorized");
    if (post) return {204, ""};
    string report = read_report(config);
    if (report.empty()) return error(503, "report_unavailable");
    return {200, report};
}

string serialize(const Response &response) {
    static const std::map<int, string> reasons{{200, "OK"},
                                               {204, "No Content"},
                                               {400, "Bad Request"},
                                               {401, "Unauthorized"},
                                               {403, "Forbidden"},
                                               {404, "Not Found"},
                                               {405, "Method Not Allowed"},
                                               {413, "Payload Too Large"},
                                               {415, "Unsupported Media Type"},
                                               {429, "Too Many Requests"},
                                               {503, "Service Unavailable"}};
    std::ostringstream out;
    out << "HTTP/1.1 " << response.status << ' ' << reasons.at(response.status) << "\r\n"
        << "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
           "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n";
    if (response.html) {
        out << "Content-Type: text/html; charset=utf-8\r\n"
               "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; "
               "style-src 'unsafe-inline'; connect-src 'self'; base-uri 'none'; form-action "
               "'none'\r\n";
    } else if (response.status != 204)
        out << "Content-Type: application/json\r\n";
    if (response.retry_after) out << "Retry-After: " << response.retry_after << "\r\n";
    if (response.status != 204) out << "Content-Length: " << response.body.size() << "\r\n";
    out << "\r\n" << response.body;
    return out.str();
}

// Nonblocking OpenSSL may require a read while writing, or vice versa.
// Never renew the handshake/request budget on partial progress.
template <class Operation> int tls_io(SSL *ssl, Deadline deadline, Operation operation) {
    pollfd fd{SSL_get_fd(ssl), 0, 0};
    while (!stopping.load(std::memory_order_relaxed) && steady_clock::now() < deadline) {
        ERR_clear_error();
        int n = operation();
        if (n > 0) return n;
        int reason = SSL_get_error(ssl, n);
        if (reason == SSL_ERROR_WANT_READ)
            fd.events = POLLIN;
        else if (reason == SSL_ERROR_WANT_WRITE)
            fd.events = POLLOUT;
        else
            break;
        auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
        if (left <= 0) break;
        if (poll(&fd, 1, std::min<int64_t>(left, 200)) < 0 && errno != EINTR) break;
    }
    return -1;
}

Response receive(SSL *ssl, Deadline deadline, const Config &config, AdminState &state) {
    string raw;
    Request r;
    size_t body_start = 0;
    while (raw.size() < request_limit) {
        char buf[request_limit];
        int n =
            tls_io(ssl, deadline, [&] { return SSL_read(ssl, buf, request_limit - raw.size()); });
        if (n < 0) throw std::runtime_error("client closed or timed out");
        raw.append(buf, n);
        if (!body_start) {
            size_t end = raw.find("\r\n\r\n");
            if (end == string::npos) continue;
            if (!parse_headers(raw.substr(0, end), r)) return error(400, "invalid_request");
            body_start = end + 4;
            if (r.length > request_limit - body_start)
                return error(413, "request_too_large");
        }
        if (raw.size() >= body_start + r.length) {
            r.body = raw.substr(body_start, r.length);
            try {
                return route(config, state, r);
            } catch (const std::exception &) {
                return error(503, "service_unavailable");
            }
        }
    }
    return error(413, "request_too_large");
}

void client(int socket, SSL_CTX *ctx, const Config &config, AdminState &state, Deadline deadline) {
    Fd fd(socket);
    auto ms = config.io_timeout_ms;
    timeval timeout{ms / 1000, (ms % 1000) * 1000};
    if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)))
        return;
    std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(ctx), SSL_free);
    if (!ssl || !SSL_set_fd(ssl.get(), socket) ||
        tls_io(ssl.get(), deadline, [&] { return SSL_accept(ssl.get()); }) < 0)
        return;
    auto response = receive(ssl.get(), deadline, config, state);
    auto reply = serialize(response);
    auto end = steady_clock::now() + milliseconds(ms);
    for (size_t sent = 0; sent < reply.size();) {
        int n = tls_io(ssl.get(), end, [&] {
            return SSL_write(ssl.get(), reply.data() + sent, reply.size() - sent);
        });
        if (n <= 0) return;
        sent += static_cast<size_t>(n);
    }
    SSL_shutdown(ssl.get());
    if (response.status == 413 || response.status == 400) {
        // Unread TCP data can reset the connection before the error reaches
        // the client. Discard a bounded amount after sending close_notify.
        shutdown(socket, SHUT_WR);
        pollfd input{socket, POLLIN, 0};
        char discard[4096];
        for (int i = 0; i < 16 && poll(&input, 1, 5) > 0; ++i) {
            if (recv(socket, discard, sizeof(discard), 0) <= 0) break;
        }
    }
}

void publish_port(const string &path, int port) {
    if (path.empty()) {
        std::cout << "aawg-admin listening on port " << port << std::endl;
        return;
    }
    auto split = path.rfind('/');
    string parent = split == string::npos ? "." : path.substr(0, split + 1);
    Fd directory(open(parent.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC));
    if (directory.fd < 0) throw std::runtime_error("cannot open port directory");
    atomic_write(directory.fd, path.substr(split + 1), std::to_string(port) + "\n");
}
} // namespace

void serve(const Config &config, AdminState &state, SSL_CTX *ctx) {
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    Fd server(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    int reuse = 1;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(config.port < 0 ? state.port : config.port);
    string ip = config.bind_ip.empty() ? state.ip : config.bind_ip;
    socklen_t len = sizeof(address);
    if (server.fd < 0 || inet_pton(AF_INET, ip.c_str(), &address.sin_addr) != 1 ||
        setsockopt(server.fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) ||
        bind(server.fd, reinterpret_cast<sockaddr *>(&address), len) ||
        getsockname(server.fd, reinterpret_cast<sockaddr *>(&address), &len))
        throw std::runtime_error("cannot bind requested service address");
    state.drop_privileges();
    if (listen(server.fd, 8)) throw std::runtime_error("cannot start listener");
    publish_port(config.port_file, ntohs(address.sin_port));

    // Futures join on destruction, before either state or the TLS context dies.
    std::array<std::future<void>, 8> workers;
    pollfd input{server.fd, POLLIN, 0};
    while (!stopping.load(std::memory_order_relaxed)) {
        int ready = poll(&input, 1, 200);
        if (ready < 0 && errno != EINTR) throw std::runtime_error("listener failed");
        if (ready <= 0) continue;
        int fd = accept4(server.fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0) continue;
        auto deadline = steady_clock::now() + milliseconds(config.io_timeout_ms);
        auto slot = std::find_if(workers.begin(), workers.end(), [](auto &w) {
            return !w.valid() || w.wait_for(seconds(0)) == std::future_status::ready;
        });
        if (slot == workers.end()) {
            close(fd);
            continue;
        }
        try {
            *slot = std::async(std::launch::async, client, fd, ctx, std::cref(config),
                               std::ref(state), deadline);
        } catch (const std::exception &) {
            close(fd);
        }
    }
}
