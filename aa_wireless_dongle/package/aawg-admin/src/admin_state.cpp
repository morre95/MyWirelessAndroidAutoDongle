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
constexpr int min_pbkdf2_iterations = 100000;
constexpr int max_pbkdf2_iterations = 600000;
constexpr int64_t min_trustworthy_epoch = 1700000000; // 2023-11-14 UTC

void check(bool ok, const char *reason) {
    if (!ok) throw std::runtime_error(reason);
}

string read_boot_id() {
    try {
        auto id = read_file("/proc/sys/kernel/random/boot_id", 64);
        while (!id.empty() && (id.back() == '\n' || id.back() == '\r' || id.back() == ' '))
            id.pop_back();
        if (id.size() > 64 || id.find_first_not_of("0123456789abcdefABCDEF-") != string::npos)
            return {};
        return id;
    } catch (const std::exception &) {
        return {};
    }
}

string checked_boot_id(const Json &v) {
    const string &s = v.str();
    check(s.size() <= 64 && s.find_first_not_of("0123456789abcdefABCDEF-") == string::npos,
          "invalid boot_id field");
    return s;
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

AdminState::AdminState(const Config &cfg)
    : config(cfg), dir(-1), current_boot_id(read_boot_id()) {}

string AdminState::cert_name(int64_t gen) const {
    return gen > 0 ? "cert." + to_string(gen) + ".pem" : "cert.pem";
}

string AdminState::key_name(int64_t gen) const {
    return gen > 0 ? "key." + to_string(gen) + ".pem" : "key.pem";
}

void AdminState::drop_privileges() {
    if (config.user.empty() || geteuid() != 0) return;
    auto *user = getpwnam(config.user.c_str());
    check(user && user->pw_uid != 0, "invalid service user");
    uid_t uid = user->pw_uid;
    gid_t gid = user->pw_gid;
    check(!fchown(dir.fd, uid, gid) && !setgroups(0, nullptr) && !setgid(gid) && !setuid(uid),
          "cannot drop privileges");
}

bool AdminState::prune_sessions() {
    auto now = Clock::now();
    auto wall = time(nullptr);
    auto before = sessions.size();
    sessions.erase(std::remove_if(sessions.begin(), sessions.end(),
                                  [&](const Session &s) {
                                      if (s.deadline <= now || s.expires <= wall) return true;
                                      if (wall < s.issued_at) return true;
                                      if (s.expires - wall > s.lifetime) return true;
                                      return false;
                                  }),
                   sessions.end());
    return sessions.size() != before;
}

void AdminState::restore(const string &data) {
    Json state = Json::parse(data);
    state.at("schema_version").number(1, 1);
    for (const auto &id : state.at("consumed_enrollment_ids").array())
        consumed.insert(checked_hex(id, 32));
    for (const auto &id : state.at("processed_revocation_ids").array())
        revoked.insert(checked_hex(id, 32));
    if (auto it = state.fields.find("identity_gen"); it != state.fields.end())
        identity_gen = it->second.number(0, INT64_MAX - 1);
    if (state.at("device_id").str().empty()) return;
    device = checked_hex(state.at("device_id"), 16);
    fingerprint = checked_hex(state.at("fingerprint_sha256"), 64);
    ip = state.at("bind_ip").str();
    check(private_ip(ip), "invalid saved bind address");
    port = state.at("port").number(1, 65535);
    const auto now = time(nullptr);

    if (!state.at("pending_id").str().empty()) {
        pending = checked_hex(state.at("pending_id"), 32);
        pending_until = state.at("pending_until").number(0, INT64_MAX);
        if (auto it = state.fields.find("pending_started_at"); it != state.fields.end())
            pending_started_at = it->second.number(0, INT64_MAX);
        if (auto it = state.fields.find("pending_lifetime"); it != state.fields.end())
            pending_lifetime = it->second.number(0, 1800);
        if (auto it = state.fields.find("pending_boot_id"); it != state.fields.end())
            pending_boot_id = checked_boot_id(it->second);
        bool boot_changed = !pending_boot_id.empty() && !current_boot_id.empty() &&
                            pending_boot_id != current_boot_id;
        int64_t left = pending_until - now;
        if (boot_changed || pending_started_at <= 0 || now < pending_started_at || left <= 0 ||
            (pending_lifetime > 0 && left > pending_lifetime)) {
            close_window();
            state_dirty = true;
        }
    }

    failures = state.at("failures").number(0, INT_MAX - 1);
    locked_until = state.at("locked_until").number(0, INT64_MAX);
    if (auto it = state.fields.find("lockout_started_at"); it != state.fields.end())
        lockout_started_at = it->second.number(0, INT64_MAX);
    if (auto it = state.fields.find("lockout_lifetime"); it != state.fields.end())
        lockout_lifetime = it->second.number(0, 86400);
    if (auto it = state.fields.find("lockout_boot_id"); it != state.fields.end())
        lockout_boot_id = checked_boot_id(it->second);
    if (locked_until > 0) {
        int64_t cap = lockout_lifetime > 0 ? lockout_lifetime : config.lockout_seconds;
        int64_t left = locked_until - now;
        if (lockout_started_at > 0 && now < lockout_started_at) {
            left = cap;
            lockout_started_at = now;
            locked_until = now + cap;
            state_dirty = true;
        } else if (left > cap) {
            left = cap;
            locked_until = now + cap;
            state_dirty = true;
        }
        if (left > 0) {
            lock_end = Clock::now() + seconds(left);
        } else {
            locked_until = 0;
            lockout_started_at = 0;
            lockout_lifetime = 0;
            lockout_boot_id.clear();
            lock_end = {};
            state_dirty = true;
        }
    }

    for (const auto &s : state.at("sessions").array()) {
        int64_t expiry = s.at("expires_at").number(0, INT64_MAX);
        auto issued_it = s.fields.find("issued_at");
        auto life_it = s.fields.find("lifetime_s");
        auto boot_it = s.fields.find("boot_id");
        if (issued_it == s.fields.end() || life_it == s.fields.end()) {
            state_dirty = true;
            continue;
        }
        int64_t issued = issued_it->second.number(0, INT64_MAX);
        int64_t life = life_it->second.number(1, 86400);
        string sboot = boot_it != s.fields.end() ? checked_boot_id(boot_it->second) : "";
        bool boot_changed = !sboot.empty() && !current_boot_id.empty() && sboot != current_boot_id;
        bool clock_untrustworthy = issued < min_trustworthy_epoch || now < min_trustworthy_epoch;
        int64_t left = expiry - now;
        if (now < issued || left <= 0 || left > life || (boot_changed && clock_untrustworthy)) {
            state_dirty = true;
            continue;
        }
        sessions.push_back({checked_hex(s.at("token_hash"), 64), issued, expiry, life, sboot,
                            Clock::now() + seconds(left)});
    }
    if (prune_sessions()) state_dirty = true;
}

string AdminState::identity_fields() const {
    return "\"device_id\":\"" + device + "\",\"fingerprint_sha256\":\"" + fingerprint + "\"";
}

void AdminState::save() {
    // Strings interpolated here are validated hex, boot_id or canonical IPv4 only.
    healthy = false;
    std::ostringstream out;
    out << "{\"schema_version\":1,\"identity_gen\":" << identity_gen << ',' << identity_fields()
        << ",\"bind_ip\":\"" << ip << "\",\"port\":" << port
        << ",\"consumed_enrollment_ids\":" << ids(consumed)
        << ",\"processed_revocation_ids\":" << ids(revoked) << ",\"pending_id\":\"" << pending
        << "\",\"pending_started_at\":" << pending_started_at
        << ",\"pending_until\":" << pending_until << ",\"pending_lifetime\":" << pending_lifetime
        << ",\"pending_boot_id\":\"" << pending_boot_id << "\",\"failures\":" << failures
        << ",\"lockout_started_at\":" << lockout_started_at
        << ",\"locked_until\":" << locked_until << ",\"lockout_lifetime\":" << lockout_lifetime
        << ",\"lockout_boot_id\":\"" << lockout_boot_id << "\",\"sessions\":[";
    for (size_t i = 0; i < sessions.size(); ++i) {
        if (i) out << ',';
        out << "{\"token_hash\":\"" << sessions[i].hash
            << "\",\"issued_at\":" << sessions[i].issued_at
            << ",\"expires_at\":" << sessions[i].expires
            << ",\"lifetime_s\":" << sessions[i].lifetime
            << ",\"boot_id\":\"" << sessions[i].boot_id << "\"}";
    }
    out << "]}\n";
    check(out.str().size() <= state_limit, "state full");
    atomic_write(dir.fd, "state.json", out.str());
    state_dirty = false;
    healthy = true;
}

void AdminState::close_window() {
    if (!pending.empty()) consumed.insert(pending);
    pending.clear();
    pending_started_at = 0;
    pending_until = 0;
    pending_lifetime = 0;
    pending_boot_id.clear();
    window_end = {};
    failures = 0;
    lockout_started_at = 0;
    locked_until = 0;
    lockout_lifetime = 0;
    lockout_boot_id.clear();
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
            } else if (state_dirty) {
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
        iterations = record.at("code_iterations").number(min_pbkdf2_iterations, max_pbkdf2_iterations);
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
                pending_started_at = now;
                pending_until = now + window;
                pending_lifetime = window;
                pending_boot_id = current_boot_id;
            }
            auto left = pending_until - now;
            bool boot_ok = pending_boot_id.empty() || current_boot_id.empty() ||
                           pending_boot_id == current_boot_id;
            if (boot_ok && now >= pending_started_at && left > 0 && left <= window) {
                if (device != new_device || fingerprint != fp) sessions.clear();
                device = new_device;
                fingerprint = fp;
                ip = bind;
                port = new_port;
                int64_t prev_gen = identity_gen;
                int64_t next_gen = prev_gen + 1;
                atomic_write(dir.fd, cert_name(next_gen), cert);
                atomic_write(dir.fd, key_name(next_gen), key);
                identity_gen = next_gen;
                save();
                // Keep convenience copies for offline --cert/--key reuse; the daemon
                // always loads the generation committed in state.json.
                atomic_write(dir.fd, "cert.pem", cert);
                atomic_write(dir.fd, "key.pem", key);
                if (prev_gen > 0) {
                    unlinkat(dir.fd, cert_name(prev_gen).c_str(), 0);
                    unlinkat(dir.fd, key_name(prev_gen).c_str(), 0);
                }
                window_end = Clock::now() + seconds(left);
                return true;
            }
            close_window();
            save();
        }
    }
    if (state_dirty) save();
    if (!config.service_mode || sessions.empty()) return false;
    load_identity(ctx, read_file(path + cert_name(identity_gen), card_limit),
                  read_file(path + key_name(identity_gen), card_limit), fingerprint);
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
    auto locked_response = [](int seconds) -> Response {
        return {429, "{\"error\":\"locked_out\",\"retry_after\":" + to_string(seconds) + "}",
                seconds};
    };

    string code;
    try {
        auto input = Json::parse(body);
        for (char c : input.at("code").str()) {
            if (c != '-' && c != ' ') code += (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
        }
    } catch (const std::exception &) {
        return {400, R"({"error":"invalid_request"})"};
    }

    string snap_pending, snap_salt, snap_hash;
    int snap_iterations = 0;
    {
        std::lock_guard<std::mutex> guard(mutex);
        check(healthy, "state unavailable");
        if (int retry = remaining(lock_end)) return locked_response(retry);
        if (!remaining(window_end)) return {403, R"({"error":"enrollment_closed"})"};
        snap_pending = pending;
        snap_salt = salt;
        snap_hash = code_hash;
        snap_iterations = iterations;
    }

    // Run PBKDF2 outside the shared state mutex so read-only /info and /report
    // requests are not stalled by key derivation.
    unsigned char derived[32];
    check(PKCS5_PBKDF2_HMAC(code.data(), code.size(),
                            reinterpret_cast<const unsigned char *>(snap_salt.data()),
                            snap_salt.size(), snap_iterations, EVP_sha256(), sizeof(derived),
                            derived) == 1,
          "verification unavailable");
    bool matched = CRYPTO_memcmp(derived, snap_hash.data(), sizeof(derived)) == 0;

    std::lock_guard<std::mutex> guard(mutex);
    check(healthy, "state unavailable");
    if (int retry = remaining(lock_end)) return locked_response(retry);
    if (!remaining(window_end) || pending != snap_pending)
        return {403, R"({"error":"enrollment_closed"})"};
    if (!matched) {
        if (++failures >= config.max_failures) {
            failures = 0;
            auto now = time(nullptr);
            lockout_started_at = now;
            locked_until = now + config.lockout_seconds;
            lockout_lifetime = config.lockout_seconds;
            lockout_boot_id = current_boot_id;
            lock_end = Clock::now() + seconds(config.lockout_seconds);
            save();
            return locked_response(config.lockout_seconds);
        }
        save();
        return {401, "{\"error\":\"invalid_code\",\"attempts_remaining\":" +
                         to_string(config.max_failures - failures) + "}"};
    }
    unsigned char random[32];
    check(RAND_bytes(random, sizeof(random)) == 1, "cannot issue token");
    auto token = hex(random, sizeof(random));
    prune_sessions();
    auto now = time(nullptr);
    sessions.push_back({token_hash(token), now, now + config.session_ttl, config.session_ttl,
                        current_boot_id, Clock::now() + seconds(config.session_ttl)});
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
    bool pruned = prune_sessions();
    auto found = sessions.end();
    for (auto it = sessions.begin(); it != sessions.end(); ++it) {
        if (!CRYPTO_memcmp(hash.data(), it->hash.data(), hash.size())) found = it;
    }
    if (found == sessions.end()) {
        if (pruned) save();
        return false;
    }
    if (logout) {
        sessions.erase(found);
        save();
    } else if (pruned) {
        save();
    }
    return true;
}
