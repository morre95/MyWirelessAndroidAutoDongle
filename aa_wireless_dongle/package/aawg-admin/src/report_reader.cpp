#include "report_reader.h"
#include "admin_state.h"
#include "json.h"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>

namespace {
constexpr size_t limit = 8192;

std::string run_report(const std::string &command) {
    using namespace std::chrono;
    int ends[2];
    if (pipe2(ends, O_CLOEXEC)) return {};
    Fd reader(ends[0]), writer(ends[1]);
    std::string result;
    result.reserve(limit);
    char *args[] = {const_cast<char *>(command.c_str()), const_cast<char *>("--report"), nullptr};
    auto deadline = steady_clock::now() + seconds(3);
    pid_t pid = fork();
    if (pid < 0) return {};
    if (!pid) {
        if (setpgid(0, 0) || dup2(writer.fd, STDOUT_FILENO) < 0) _exit(126);
        execv(args[0], args);
        _exit(127);
    }
    close(writer.fd);
    writer.fd = -1;
    // The diagnostics script can spawn tail and awk. Stop the whole group
    // on failure, including when a grandchild holds the pipe open.
    setpgid(pid, pid);
    pollfd input{reader.fd, POLLIN, 0};
    for (;;) {
        auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
        if (left <= 0) break;
        if (input.fd < 0) {
            int status;
            auto done = waitpid(pid, &status, WNOHANG);
            if (done == pid)
                return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? result : std::string{};
            if (done < 0 && errno != EINTR) return {};
            poll(nullptr, 0, 10);
            continue;
        }
        int rc = poll(&input, 1, left);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) break;
        char buf[1024];
        ssize_t n = read(reader.fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || result.size() + n > limit) break;
        if (!n)
            input.fd = -1;
        else
            result.append(buf, n);
    }
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
    }
    return {};
}
} // namespace

std::string read_report(const Config &config) {
    try {
        auto data = config.report_file.empty() ? run_report(config.report_cmd)
                                               : read_file(config.report_file, limit);
        if (data.empty() || data.front() != '{') return {};
        Json::parse(data).at("api_version").number(1, 1);
        return data;
    } catch (const std::exception &) {
        return {};
    }
}
