#pragma once
#include <string>
#include <unistd.h>

struct Fd {
    int fd;
    explicit Fd(int value) : fd(value) {}
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() {
        if (fd >= 0) close(fd);
    }
};

std::string read_file(const std::string &path, size_t limit);
void atomic_write(int directory, const std::string &name, const std::string &data);
