#include "admin_state.h"
#include "json.h"

#include <algorithm>
#include <arpa/inet.h>
#include <climits>
#include <ctime>
#include <fcntl.h>
#include <grp.h>
#include <memory>
#include <openssl/rand.h>
#include <pwd.h>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>

using namespace std::chrono;
using std::string;
using std::to_string;

namespace {
constexpr size_t state_limit = 128 * 1024;
constexpr size_t card_limit = 32 * 1024;

void check(bool ok, const char *reason) {
    if (!ok) throw std::runtime_error(reason);
}

string hex(const unsigned char *data, size_t size) {
    static const char digits[] = "0123456789abcdef";
    string result;
    for (size_t i = 0; i < size; ++i) {
        result += digits[data[i] >> 4];
        result += digits[data[i] & 15];
    }
    return result;
}

string checked_hex(const Json &v, size_t size) {
    const string &s = v.str();
    check(s.size() == size && s.find_first_not_of("0123456789abcdef") == string::npos,
          "invalid hex field");
    return s;
}

string decode(const Json &v, size_t bytes) {
    auto s = checked_hex(v, bytes * 2);
    string result;
    for (size_t i = 0; i < s.size(); i += 2) result += char(std::stoi(s.substr(i, 2), nullptr, 16));
    return result;
}

string token_hash(const string &token) {
    unsigned char digest[32];
    check(EVP_Digest(token.data(), token.size(), digest, nullptr, EVP_sha256(), nullptr) == 1,
          "token digest failed");
    return hex(digest, sizeof(digest));
}

void load_identity(SSL_CTX *ctx, const string &cert, const string &key, const string &expected) {
    std::unique_ptr<BIO, decltype(&BIO_free)> cb(BIO_new_mem_buf(cert.data(), cert.size()),
                                                 BIO_free);
    std::unique_ptr<BIO, decltype(&BIO_free)> kb(BIO_new_mem_buf(key.data(), key.size()), BIO_free);
    check(cb && kb, "cannot load identity");
    auto no_password = [](char *, int, int, void *) { return 0; };
    std::unique_ptr<X509, decltype(&X509_free)> x509(
        PEM_read_bio_X509(cb.get(), nullptr, no_password, nullptr), X509_free);
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pkey(
        PEM_read_bio_PrivateKey(kb.get(), nullptr, no_password, nullptr), EVP_PKEY_free);
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    check(x509 && pkey && X509_digest(x509.get(), EVP_sha256(), digest, &length) == 1 &&
              hex(digest, length) == expected && SSL_CTX_use_certificate(ctx, x509.get()) == 1 &&
              SSL_CTX_use_PrivateKey(ctx, pkey.get()) == 1 && SSL_CTX_check_private_key(ctx) == 1,
          "invalid certificate, key or fingerprint");
}

int remaining(steady_clock::time_point end) {
    auto now = steady_clock::now();
    return end <= now ? 0 : ceil<seconds>(end - now).count();
}

string ids(const std::set<string> &values) {
    string text = "[";
    for (const auto &id : values) {
        if (text.size() > 1) text += ',';
        text += '"' + id + '"';
    }
    return text + ']';
}

string optional_file(const string &path, size_t limit) {
    try {
        auto data = read_file(path, limit);
        check(!data.empty(), "empty card or state file");
        return data;
    } catch (const std::system_error &e) {
        if (e.code().value() != ENOENT) throw;
        return {};
    }
}
} // namespace

bool private_ip(const string &ip) {
    in_addr addr{};
    if (ip.find('\0') != string::npos || inet_pton(AF_INET, ip.c_str(), &addr) != 1) return false;
    auto n = ntohl(addr.s_addr);
    return n == 0x7f000001 || n >> 24 == 10 || n >> 20 == 0xac1 || n >> 16 == 0xc0a8;
}

AdminState::AdminState(const Config &cfg) : config(cfg), dir(-1) {}

void AdminState::drop_privileges() {
    if (config.user.empty() || geteuid() != 0) return;
    auto *user = getpwnam(config.user.c_str());
    check(user && user->pw_uid != 0, "invalid service user");
    uid_t uid = user->pw_uid;
    gid_t gid = user->pw_gid;
    check(!fchown(dir.fd, uid, gid) && !setgroups(0, nullptr) && !setgid(gid) && !setuid(uid),
          "cannot drop privileges");
}

void AdminState::prune_sessions() {
    auto now = Clock::now();
    auto wall = time(nullptr);
    sessions.erase(
        std::remove_if(sessions.begin(), sessions.end(),
                       [&](const Session &s) { return s.deadline <= now || s.expires <= wall; }),
        sessions.end());
}

void AdminState::restore(const string &data) {
    Json state = Json::parse(data);
    state.at("schema_version").number(1, 1);
    for (const auto &id : state.at("consumed_enrollment_ids").array())
        consumed.insert(checked_hex(id, 32));
    for (const auto &id : state.at("processed_revocation_ids").array())
        revoked.insert(checked_hex(id, 32));
    if (state.at("device_id").str().empty()) return;
    device = checked_hex(state.at("device_id"), 16);
    fingerprint = checked_hex(state.at("fingerprint_sha256"), 64);
    ip = state.at("bind_ip").str();
    check(private_ip(ip), "invalid saved bind address");
    port = state.at("port").number(1, 65535);
    const auto now = time(nullptr);
    auto deadline = [&](int64_t timestamp) {
        int64_t left = timestamp - now;
        return Clock::now() + seconds(left > 0 && left <= INT_MAX ? left : 0);
    };
    if (!state.at("pending_id").str().empty()) {
        pending = checked_hex(state.at("pending_id"), 32);
        pending_until = state.at("pending_until").number(0, INT64_MAX);
    }
    failures = state.at("failures").number(0, INT_MAX - 1);
    locked_until = state.at("locked_until").number(0, INT64_MAX);
    lock_end = deadline(locked_until);
    for (const auto &s : state.at("sessions").array()) {
        int64_t expiry = s.at("expires_at").number(0, INT64_MAX);
        sessions.push_back({checked_hex(s.at("token_hash"), 64), expiry, deadline(expiry)});
    }
    prune_sessions();
}

string AdminState::identity_fields() const {
    return "\"device_id\":\"" + device + "\",\"fingerprint_sha256\":\"" + fingerprint + "\"";
}

void AdminState::save() {
    // Strings interpolated here are validated hex or canonical IPv4 only.
    healthy = false;
    std::ostringstream out;
    out << "{\"schema_version\":1," << identity_fields() << ",\"bind_ip\":\"" << ip
        << "\",\"port\":" << port << ",\"consumed_enrollment_ids\":" << ids(consumed)
        << ",\"processed_revocation_ids\":" << ids(revoked) << ",\"pending_id\":\"" << pending
        << "\",\"pending_until\":" << pending_until << ",\"failures\":" << failures
        << ",\"locked_until\":" << locked_until << ",\"sessions\":[";
    for (size_t i = 0; i < sessions.size(); ++i) {
        if (i) out << ',';
        out << "{\"token_hash\":\"" << sessions[i].hash
            << "\",\"expires_at\":" << sessions[i].expires << '}';
    }
    out << "]}\n";
    check(out.str().size() <= state_limit, "state full");
    atomic_write(dir.fd, "state.json", out.str());
    healthy = true;
}

void AdminState::close_window() {
    if (!pending.empty()) consumed.insert(pending);
    pending.clear();
    pending_until = 0;
    window_end = {};
    failures = 0;
    locked_until = 0;
    lock_end = {};
}

bool AdminState::initialize(SSL_CTX *ctx) {
    const string path = config.state_dir + "/";
    auto card = optional_file(config.boot_dir + "/aawg-admin-enroll.json", card_limit);
    if (card.empty() && (!config.service_mode || access((path + "state.json").c_str(), F_OK)))
        return false;

    if (mkdir(config.state_dir.c_str(), 0700) && errno != EEXIST)
        throw std::runtime_error("cannot create state directory");
    dir.fd = open(config.state_dir.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    check(dir.fd >= 0 && !flock(dir.fd, LOCK_EX | LOCK_NB) && !fchmod(dir.fd, 0700),
          "cannot lock private state directory");
    auto data = optional_file(path + "state.json", state_limit);
    if (!data.empty()) restore(data);

    if (!card.empty()) {
        auto record = Json::parse(card);
        record.at("schema_version").number(1, 1);
        auto action = record.at("action").str();
        if (action == "revoke") {
            if (revoked.insert(checked_hex(record.at("revocation_id"), 32)).second) {
                sessions.clear();
                close_window();
                save();
            }
            return false;
        }
        check(action == "enroll", "unknown SD action");
        auto id = checked_hex(record.at("enrollment_id"), 32);
        auto new_device = checked_hex(record.at("device_id"), 16);
        auto fp = checked_hex(record.at("fingerprint_sha256"), 64);
        auto bind = record.at("bind_ip").str();
        check(private_ip(bind), "invalid bind address");
        int new_port = record.at("port").number(1, 65535);
        int window = record.at("window_seconds").number(60, 1800);
        iterations = record.at("code_iterations").number(100000, INT_MAX);
        salt = decode(record.at("code_salt_hex"), 16);
        code_hash = decode(record.at("code_hash_hex"), 32);
        const auto &cert = record.at("cert_pem").str();
        const auto &key = record.at("key_pem").str();
        load_identity(ctx, cert, key, fp);
        if (!consumed.count(id)) {
            auto now = time(nullptr);
            if (id != pending) {
                close_window();
                pending = id;
                pending_until = now + window;
            }
            auto left = pending_until - now;
            if (left > 0 && left <= window) {
                if (device != new_device || fingerprint != fp) sessions.clear();
                device = new_device;
                fingerprint = fp;
                ip = bind;
                port = new_port;
                atomic_write(dir.fd, "cert.pem", cert);
                atomic_write(dir.fd, "key.pem", key);
                save();
                window_end = Clock::now() + seconds(left);
                return true;
            }
            close_window();
            save();
        }
    }
    if (!config.service_mode || sessions.empty()) return false;
    load_identity(ctx, read_file(path + "cert.pem", card_limit),
                  read_file(path + "key.pem", card_limit), fingerprint);
    return true;
}

Response AdminState::info() {
    std::lock_guard<std::mutex> guard(mutex);
    int window = healthy ? remaining(window_end) : 0;
    int locked = remaining(lock_end);
    return {200, "{\"api_version\":1," + identity_fields() +
                     ",\"enrollment_open\":" + (window ? "true" : "false") +
                     ",\"enrollment_remaining_s\":" + to_string(window) + ",\"locked_out\":" +
                     (locked ? "true" : "false") + ",\"lockout_remaining_s\":" + to_string(locked) +
                     ",\"capabilities\":[\"report\"]}"};
}

Response AdminState::enroll(const string &body) {
    std::lock_guard<std::mutex> guard(mutex);
    auto locked = [](int seconds) -> Response {
        return {429, "{\"error\":\"locked_out\",\"retry_after\":" + to_string(seconds) + "}",
                seconds};
    };
    check(healthy, "state unavailable");
    if (int retry = remaining(lock_end)) return locked(retry);
    if (!remaining(window_end)) return {403, R"({"error":"enrollment_closed"})"};

    string code;
    try {
        auto input = Json::parse(body);
        for (char c : input.at("code").str()) {
            if (c != '-' && c != ' ') code += (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
        }
    } catch (const std::exception &) {
        return {400, R"({"error":"invalid_request"})"};
    }
    unsigned char derived[32];
    check(PKCS5_PBKDF2_HMAC(code.data(), code.size(),
                            reinterpret_cast<const unsigned char *>(salt.data()), salt.size(),
                            iterations, EVP_sha256(), sizeof(derived), derived) == 1,
          "verification unavailable");
    if (!remaining(window_end)) return {403, R"({"error":"enrollment_closed"})"};
    if (CRYPTO_memcmp(derived, code_hash.data(), sizeof(derived))) {
        if (++failures >= config.max_failures) {
            failures = 0;
            locked_until = time(nullptr) + config.lockout_seconds;
            lock_end = Clock::now() + seconds(config.lockout_seconds);
            save();
            return locked(config.lockout_seconds);
        }
        save();
        return {401, "{\"error\":\"invalid_code\",\"attempts_remaining\":" +
                         to_string(config.max_failures - failures) + "}"};
    }
    unsigned char random[32];
    check(RAND_bytes(random, sizeof(random)) == 1, "cannot issue token");
    auto token = hex(random, sizeof(random));
    prune_sessions();
    sessions.push_back({token_hash(token), time(nullptr) + config.session_ttl,
                        Clock::now() + seconds(config.session_ttl)});
    close_window();
    save();
    return {200, "{\"api_version\":1,\"token\":\"" + token + "\",\"expires_in\":" +
                     to_string(config.session_ttl) + "," + identity_fields() + "}"};
}

bool AdminState::authorize(const string &header, bool logout) {
    if (header.size() != 71 || header.compare(0, 7, "Bearer ") != 0) return false;
    auto hash = token_hash(header.substr(7));
    std::lock_guard<std::mutex> guard(mutex);
    if (!healthy) return false;
    prune_sessions();
    auto found = sessions.end();
    for (auto it = sessions.begin(); it != sessions.end(); ++it) {
        if (!CRYPTO_memcmp(hash.data(), it->hash.data(), hash.size())) found = it;
    }
    if (found == sessions.end()) return false;
    if (logout) {
        sessions.erase(found);
        save();
    }
    return true;
}
