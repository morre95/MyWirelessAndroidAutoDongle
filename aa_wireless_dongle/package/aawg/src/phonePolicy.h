#pragma once

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

// The address is only used locally for matching a prior successful phone to
// a currently paired BlueZ device. Never reconstruct a D-Bus path from disk.
inline std::string phoneAddress(std::string value, char separator = ':') {
    if (value.size() != 17) return {};
    for (size_t i = 0; i < value.size(); ++i) {
        char& c = value[i];
        if (i % 3 == 2) {
            if (c != separator) return {};
            c = ':';
        } else if (c >= 'a' && c <= 'f') {
            c -= 'a' - 'A';
        } else if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F')) {
            return {};
        }
    }
    return value;
}

inline std::string phoneAddressFromPath(const std::string& path, const std::string& adapter) {
    const auto prefix = adapter + "/dev_";
    if (adapter.empty() || path.compare(0, prefix.size(), prefix) != 0) return {};
    return phoneAddress(path.substr(prefix.size()), '_');
}

class PhoneHistory {
public:
    explicit PhoneHistory(const std::string& path) : path(path) {
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) return;
        char data[maxPhones * 18];
        struct stat st{};
        const bool validFile = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
            st.st_size % 18 == 0 && st.st_size <= static_cast<off_t>(sizeof(data));
        const ssize_t length = validFile ? read(fd, data, sizeof(data)) : -1;
        close(fd);
        if (length <= 0 || length != st.st_size) return;
        std::vector<std::string> valid;
        for (ssize_t i = 0; i < length; i += 18) {
            auto phone = phoneAddress(std::string(data + i, 17));
            if (phone.empty() || data[i + 17] != '\n' ||
                std::find(valid.begin(), valid.end(), phone) != valid.end()) return;
            valid.push_back(phone);
        }
        phones = std::move(valid);
    }

    const std::vector<std::string>& known() const { return phones; }

    bool remember(const std::string& phone) {
        if (phone.empty() || phoneAddress(phone) != phone) return false;
        if (!phones.empty() && phones.front() == phone) return true;
        std::vector<std::string> updated{phone};
        for (const auto& entry : phones) {
            if (entry != phone && updated.size() < maxPhones) updated.push_back(entry);
        }
        std::string data;
        for (const auto& entry : updated) data += entry + "\n";

        // The temporary file lives on the same filesystem and is private.
        // On interruption the previous complete history remains readable.
        const auto temporary = path + ".tmp";
        if (unlink(temporary.c_str()) != 0 && errno != ENOENT) return false;
        const int fd = open(temporary.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW |
                            O_CREAT | O_EXCL, 0600);
        if (fd < 0) return false;
        const bool synced = write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size())
                         && fsync(fd) == 0;
        if (close(fd) != 0 || !synced || rename(temporary.c_str(), path.c_str()) != 0) {
            unlink(temporary.c_str());
            return false;
        }
        phones = std::move(updated);
        const size_t slash = path.rfind('/');
        const auto directory = slash == std::string::npos ? "." : path.substr(0, slash + 1);
        const int dir = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir < 0) return false;
        const bool committed = fsync(dir) == 0;
        close(dir);
        return committed;
    }

private:
    static constexpr size_t maxPhones = 16;
    std::string path;
    std::vector<std::string> phones;
};

class PhoneRotation {
public:
    using Clock = std::chrono::steady_clock;

    explicit PhoneRotation(const std::string& once) : preferred(phoneAddress(once)) {}

    void restart() {
        tried.clear();
        backoff = 2;
    }

    // One candidate per turn. Every paired phone gets a turn before a retry,
    // even if the preferred device is paired but physically out of range.
    std::string next(const std::vector<std::string>& paired, const std::vector<std::string>& known) {
        auto eligible = [&](const std::string& phone) {
            return std::find(paired.begin(), paired.end(), phone) != paired.end() &&
                   std::find(tried.begin(), tried.end(), phone) == tried.end();
        };
        if (std::none_of(paired.begin(), paired.end(), eligible)) tried.clear();
        if (paired.empty()) return {};
        std::string choice;
        if (eligible(preferred)) choice = preferred;
        preferred.clear();
        if (choice.empty()) {
            auto recent = std::find_if(known.begin(), known.end(), eligible);
            choice = recent != known.end() ? *recent : *std::find_if(paired.begin(), paired.end(), eligible);
        }
        tried.push_back(choice);
        if (std::none_of(paired.begin(), paired.end(), eligible)) tried.clear();
        return choice;
    }

    Clock::time_point deadline(Clock::time_point now) {
        const unsigned delay = tried.empty() ? backoff : 2;
        if (tried.empty()) backoff = std::min(backoff * 2, 20u);
        return now + std::chrono::seconds(delay);
    }

private:
    std::string preferred;
    std::vector<std::string> tried;
    unsigned backoff = 2;
};

// One existing retry worker owns all outbound requests and RFCOMM launches.
// The dispatcher only hands off descriptors. No detached worker can outlive
// an attempt, and no new request is sent once a profile is queued or TCP wins.
class PhonePolicy {
public:
    using Clock = PhoneRotation::Clock;
    enum class Task { Stop, Launch, Search };
    struct Action { Task task; int fd = -1; };

    PhonePolicy(const std::string& path, const std::string& once)
        : history(path), rotation(once) {}

    void begin(unsigned id) {
        std::lock_guard<std::mutex> guard(mutex);
        // The previous worker has joined, or USB failed before it started.
        // In the latter case there can still be a queued profile to close.
        interrupt();
        attempt = id;
        stopped = ambiguous = false;
        candidate.clear();
        rotation.restart();
        deadline = Clock::time_point{};
    }

    bool incoming(unsigned id, const std::string& phone, int fd) {
        std::lock_guard<std::mutex> guard(mutex);
        if (stopped || id != attempt || phone.empty() || fd < 0 || descriptor >= 0) return false;
        descriptor = fd;
        current = phone;
        changed.notify_one();
        return true;
    }

    Action wait() {
        std::unique_lock<std::mutex> guard(mutex);
        changed.wait_until(guard, deadline, [&]{ return stopped || descriptor >= 0; });
        if (stopped) return {Task::Stop};
        if (descriptor < 0) return {Task::Search};
        launching = true;
        if (!candidate.empty() && candidate != current) ambiguous = true;
        candidate = current;
        return {Task::Launch, descriptor};
    }

    void finish() {
        std::lock_guard<std::mutex> guard(mutex);
        close(descriptor);
        descriptor = -1;
        launching = false;
        deadline = Clock::now() + std::chrono::seconds(2);
    }

    // Only the asynchronous D-Bus enqueue runs under the lock. A reply
    // from BlueZ is never awaited here.
    template<class Send>
    void request(const std::vector<std::string>& paired, Send send) {
        std::lock_guard<std::mutex> guard(mutex);
        if (stopped || descriptor >= 0) return;
        const auto choice = rotation.next(paired, history.known());
        deadline = rotation.deadline(Clock::now());
        if (!choice.empty()) send(choice);
    }

    void disconnect(const std::string& phone) {
        std::lock_guard<std::mutex> guard(mutex);
        if (current == phone) interrupt();
    }

    void freeze() {
        std::lock_guard<std::mutex> guard(mutex);
        stopped = true;
        interrupt();
        changed.notify_one();
    }

    bool confirm(unsigned id) {
        std::string phone;
        {
            std::lock_guard<std::mutex> guard(mutex);
            if (!stopped || id != attempt || ambiguous || candidate.empty()) return true;
            phone.swap(candidate);
        }
        // Selection is frozen until this control thread joins. Filesystem
        // latency must not pin the lock used by the dispatcher.
        return history.remember(phone);
    }

private:
    void interrupt() {
        if (descriptor < 0) return;
        if (launching) {
            // The retry worker closes it when its blocking I/O returns.
            shutdown(descriptor, SHUT_RDWR);
        } else {
            close(descriptor);
            descriptor = -1;
        }
    }

    std::mutex mutex;
    std::condition_variable changed;
    PhoneHistory history;
    PhoneRotation rotation;
    Clock::time_point deadline{};
    unsigned attempt = 0;
    bool stopped = true, ambiguous = false, launching = false;
    int descriptor = -1;
    std::string candidate, current;
};
