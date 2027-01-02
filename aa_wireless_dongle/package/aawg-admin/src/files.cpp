#include "files.h"

#include <cerrno>
#include <fcntl.h>
#include <openssl/rand.h>
#include <stdexcept>
#include <sys/stat.h>
#include <system_error>

std::string read_file(const std::string &path, size_t limit) {
    Fd file(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (file.fd < 0) throw std::system_error(errno, std::generic_category(), "open file");
    struct stat st{};
    if (fstat(file.fd, &st) || !S_ISREG(st.st_mode) || size_t(st.st_size) > limit)
        throw std::runtime_error("invalid file type or size");
    std::string data;
    char buf[4096];
    for (;;) {
        ssize_t n = read(file.fd, buf, sizeof(buf));
        if (n == 0) return data;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || data.size() + n > limit) throw std::runtime_error("file read failed");
        data.append(buf, n);
    }
}

void atomic_write(int directory, const std::string &name, const std::string &data) {
    unsigned char nonce[8];
    if (RAND_bytes(nonce, sizeof(nonce)) != 1)
        throw std::runtime_error("cannot name temporary file");
    std::string tmp = ".admin-";
    for (auto byte : nonce) tmp += std::to_string(byte) + "-";
    Fd file(openat(directory, tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (file.fd < 0) throw std::runtime_error("cannot create temporary file");
    try {
        size_t used = 0;
        while (used < data.size()) {
            ssize_t n = write(file.fd, data.data() + used, data.size() - used);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) throw std::runtime_error("write failed");
            used += n;
        }
        if (fsync(file.fd) || renameat(directory, tmp.c_str(), directory, name.c_str()) ||
            fsync(directory))
            throw std::runtime_error("cannot commit file");
    } catch (...) {
        unlinkat(directory, tmp.c_str(), 0);
        throw;
    }
}
