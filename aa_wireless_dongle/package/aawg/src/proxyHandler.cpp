#include <stdio.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/poll.h>
#include <array>
#include <thread>
#include <optional>
#include <atomic>
#include <string>

#include "common.h"
#include "connection.h"
#include "usb.h"
#include "bluetoothHandler.h"
#include "proxyHandler.h"
#include "proxyDiagnostics.h"

void empty_signal_handler(int signal) {
    // Empty. We don't want to do anything but interrupt the thread.
}

AAWProxy::~AAWProxy() {
    closeDescriptors();
}

void AAWProxy::closeDescriptors() {
    if (m_usb_fd >= 0) {
        close(m_usb_fd);
        m_usb_fd = -1;
    }

    if (m_tcp_fd >= 0) {
        close(m_tcp_fd);
        m_tcp_fd = -1;
    }
}

ssize_t AAWProxy::readFully(int fd, unsigned char *buffer, size_t nbyte, std::atomic<bool>& should_exit) {
    size_t remaining_bytes = nbyte;
    while (remaining_bytes > 0) {
        ssize_t len = read(fd, buffer, remaining_bytes);

        // Retry signals, but propagate SO_RCVTIMEO's EAGAIN/EWOULDBLOCK so
        // a stalled TCP session reaches the normal teardown/reconnect path.
        if (len < 0 && errno == EINTR) {
            if (should_exit) {
                return -1;
            }
            continue;
        }

        if (len <= 0) {
            return len;
        }

        buffer += len;
        remaining_bytes -= len;
        if (remaining_bytes) m_partial_frame.progress();
    }

    return nbyte;
}

ssize_t AAWProxy::writeFully(int fd, const unsigned char *buffer, size_t nbyte, std::atomic<bool>& should_exit,
                             PendingIo& pending) {
    PendingIo::ClearOnReturn clear{pending};
    pending.progress();
    size_t remaining_bytes = nbyte;
    while (remaining_bytes > 0) {
        ssize_t len = write(fd, buffer, remaining_bytes);

        if (len < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (should_exit) {
                return -1;
            }
            continue;
        }

        if (len < 0) {
            return -1;
        }

        if (len == 0) {
            errno = EIO;
            return -1;
        }

        buffer += len;
        remaining_bytes -= len;
        if (remaining_bytes) pending.progress();
    }

    return nbyte;
}

ssize_t AAWProxy::readMessage(int fd, unsigned char *buffer, size_t buffer_len, std::atomic<bool>& should_exit) {
    PendingIo::ClearOnReturn clear{m_partial_frame};
    size_t header_length = 4;
    if (ssize_t len = readFully(fd, buffer, header_length, should_exit); len <= 0) {
        return len;
    }

    size_t message_length = (buffer[2] << 8) + buffer[3];

    constexpr char FRAME_TYPE_FIRST = 1 << 0;
    constexpr char FRAME_TYPE_LAST = 1 << 1;
    constexpr char FRAME_TYPE_MASK = FRAME_TYPE_FIRST | FRAME_TYPE_LAST;
    if ((buffer[1] & FRAME_TYPE_MASK) == FRAME_TYPE_FIRST) { // This means the header is 8 bytes long, we need to read four more bytes.
        message_length += 4;
    }

    if ((header_length + message_length) > buffer_len) {
        // Not enough space in the buffer. This is unexpected.
        errno = EMSGSIZE;
        return -1;
    }

    m_partial_frame.progress();
    if (ssize_t len = readFully(fd, buffer + header_length, message_length, should_exit); len <= 0) {
        return len;
    }

    return header_length + message_length;
}

void AAWProxy::forward(ProxyDirection direction, std::atomic<bool>& should_exit) {
    std::array<unsigned char, 16384> buffer;

    bool read_message;
    int read_fd, write_fd;
    std::string read_name, write_name;
    switch (direction) {
        case ProxyDirection::TCP_to_USB:
            read_message = true;

            read_fd = m_tcp_fd;
            read_name = "TCP";

            write_fd = m_usb_fd;
            write_name = "USB";
            break;
        case ProxyDirection::USB_to_TCP:
            read_message = false;

            read_fd = m_usb_fd;
            read_name = "USB";

            write_fd = m_tcp_fd;
            write_name = "TCP";
            break;
    }

    PendingIo& pending = read_message ? m_usb_write : m_tcp_write;
    ProxyDiagnostics diagnostics(m_diagnostics,
        direction == ProxyDirection::TCP_to_USB ? "TCP->USB" : "USB->TCP",
        direction == ProxyDirection::TCP_to_USB ? m_tcp_fd : -1);

    bool forwarded = false;
    while (!should_exit) {
        // Read
        const auto read_start = diagnostics.begin();
        ssize_t len;
        if (read_message) {
            len = readMessage(read_fd, buffer.data(), buffer.size(), should_exit);
        } else {
            do {
                len = read(read_fd, buffer.data(), buffer.size());
            } while (len < 0 && errno == EINTR && !should_exit);
        }
        const int read_errno = errno;
        diagnostics.readCompleted(read_start, len);
        errno = read_errno;

        if (len <= 0) {
            // Start logging read/write details if there is an error.
            m_log_communication = true;
        }
        if (m_log_communication) {
            Logger::instance()->info("%zd bytes read from %s\n", len, read_name.c_str());
        }

        if (len < 0) {
            if (direction == ProxyDirection::TCP_to_USB &&
                (read_errno == EAGAIN || read_errno == EWOULDBLOCK)) {
                Logger::instance()->info("TCP receive timed out; stopping forwarding to reconnect\n");
            } else {
                Logger::instance()->info("Read from %s failed: %s\n", read_name.c_str(), strerror(read_errno));
            }
            break;
        }
        else if (len == 0) {
            break;
        }
        else if (should_exit) {
            break;
        }

        // Write
        const auto write_start = diagnostics.begin();
        ssize_t wlen = writeFully(write_fd, buffer.data(), len, should_exit, pending);
        const int write_errno = errno;
        diagnostics.writeCompleted(write_start, wlen);
        if (m_phone_policy && wlen > 0) {
            if (direction == ProxyDirection::TCP_to_USB) m_traffic.toCar();
            else m_traffic.toPhone();
        }
        if (!forwarded && wlen > 0) {
            Connection::instance().event(direction == ProxyDirection::TCP_to_USB ?
                Connection::Step::ToCar : Connection::Step::ToPhone);
            forwarded = true;
        }
        diagnostics.report();
        errno = write_errno;

        if (wlen <= 0) {
            // Start logging read/write details if there is an error.
            m_log_communication = true;
        }
        if (m_log_communication) {
            Logger::instance()->info("%zd bytes written to %s\n", wlen, write_name.c_str());
        }

        if (wlen < 0) {
            Logger::instance()->info("Write to %s failed: %s\n", write_name.c_str(), strerror(errno));
            break;
        }
        else if (should_exit) {
            break;
        }
    }

    diagnostics.report(true);
    stopForwarding(direction, should_exit);
}

void AAWProxy::stopForwarding(ProxyDirection finished, std::atomic<bool>& should_exit) {
    Logger::instance()->info("Interrupting threads to stop forwarding\n");
    should_exit = true;

    std::unique_lock<std::mutex> lock(m_forwarding_threads_mutex);
    m_forwarding_threads.erase(finished);
    m_forwarding_threads_changed.notify_all();

    // A signal that lands just before a thread enters a blocking read() or
    // write() is lost, and /dev/usb_accessory does not support poll(). Keep
    // interrupting until every other thread has seen should_exit and stopped.
    while (!m_forwarding_threads.empty()) {
        for (const auto& running: m_forwarding_threads) {
            pthread_kill(running.second, SIGUSR1);
        }
        m_forwarding_threads_changed.wait_for(lock, std::chrono::milliseconds(100));
    }
}

void AAWProxy::handleClient(int server_sock) {
    struct sockaddr client_address;
    socklen_t client_addresslen = sizeof(client_address);
    if ((m_tcp_fd = accept(server_sock, &client_address, &client_addresslen)) < 0) {
        close(server_sock);
        Logger::instance()->info("accept failed: %s\n", strerror(errno));
        return;
    }

    close(server_sock);

    Connection::instance().event(Connection::Step::Tcp);
    Logger::instance()->info("Tcp server accepted connection\n");
    applyWifiPriority(m_tcp_fd, Config::instance()->getWifiPriority());

    // Send small headunit responses promptly. This only affects Pi->phone
    // traffic; the phone controls the options on its own sending socket.
    const bool no_delay = Config::instance()->getTcpNoDelay();
    if (setProxyTcpNoDelay(m_tcp_fd, no_delay) < 0) {
        Logger::instance()->info("Setting TCP_NODELAY failed: %s\n", strerror(errno));
        return;
    }
    Logger::instance()->info("Proxy settings: TCP_NODELAY=%d diagnostics=%d\n",
        no_delay, m_diagnostics);

    // Phone connected via TCP, we can stop retrying bluetooth connection
    BluetoothHandler::instance().stopConnectWithRetry();

    if (Config::instance()->getConnectionStrategy() != ConnectionStrategy::USB_FIRST) {
        if (!UsbManager::instance().enableDefaultAndWaitForAccessory(std::chrono::seconds(30), m_tcp_fd)) {
            return;
        }
    }

    Logger::instance()->info("Opening usb accessory\n");
    if ((m_usb_fd = open("/dev/usb_accessory", O_RDWR)) < 0) {
        Logger::instance()->info("error opening /dev/usb_accessory: %s\n", strerror(errno));
        return;
    }

    Connection::instance().event(Connection::Step::AccessoryOpen);

    // Set timeout on the TCP socket
    struct timeval tv = {
        .tv_sec = 10,
        .tv_usec = 0,
    };

    if (setsockopt(m_tcp_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv))) {
        Logger::instance()->info("setsockopt failed: %s\n", strerror(errno));
        return;
    }

    // Setup signal handler
    struct sigaction sa;
    sa.sa_handler = empty_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGUSR1, &sa, NULL)) {
        Logger::instance()->info("Adding signal handler failed: %s\n", strerror(errno));
    }

    Logger::instance()->info("Forwarding data between TCP and USB\n");
    std::atomic<bool> should_exit = false;
    std::thread usb_tcp_thread, tcp_usb_thread;
    {
        // Held until both handles are registered, so a thread that stops
        // immediately still interrupts the other one.
        std::lock_guard<std::mutex> lock(m_forwarding_threads_mutex);
        usb_tcp_thread = std::thread(&AAWProxy::forward, this, ProxyDirection::USB_to_TCP, std::ref(should_exit));
        tcp_usb_thread = std::thread(&AAWProxy::forward, this, ProxyDirection::TCP_to_USB, std::ref(should_exit));
        m_forwarding_threads[ProxyDirection::USB_to_TCP] = usb_tcp_thread.native_handle();
        m_forwarding_threads[ProxyDirection::TCP_to_USB] = tcp_usb_thread.native_handle();
    }

    // Sample from this otherwise idle thread, even while both workers are
    // blocked. Only the existing error/timeout path can cancel forwarding.
    if (m_diagnostics || m_phone_policy) {
        const unsigned attempt = Connection::instance().stamp().id;
        auto report = [](PendingIo& pending, const char* direction, const char* operation) {
            if (auto age = pending.stalledFor()) {
                const auto stamp = Connection::instance().stamp();
                Logger::instance()->info(
                    "Proxy stall %s operation=%s age_ms=%u attempt=%u elapsed_ms=%lld\n",
                    direction, operation, *age, stamp.id, stamp.ms);
            }
        };
        std::unique_lock<std::mutex> lock(m_forwarding_threads_mutex);
        while (!m_forwarding_threads_changed.wait_for(lock, std::chrono::seconds(1),
                                                     [&] { return should_exit.load(); })) {
            lock.unlock();
            if (m_diagnostics) {
                report(m_partial_frame, "TCP->USB", "partial_frame");
                report(m_usb_write, "TCP->USB", "write");
                report(m_tcp_write, "USB->TCP", "write");
            }
            if (m_phone_policy && m_traffic.sample() && !should_exit) {
                BluetoothHandler::instance().confirmPhone(attempt);
                if (!m_diagnostics) break;
            }
            lock.lock();
        }
    }

    usb_tcp_thread.join();
    tcp_usb_thread.join();

    signal(SIGUSR1, SIG_DFL);

    closeDescriptors();

    Logger::instance()->info("Forwarding stopped\n");
}

std::optional<std::thread> AAWProxy::startServer(int32_t port) {
    Logger::instance()->info("Starting tcp server\n");
    int server_sock;
    if ((server_sock = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        Logger::instance()->info("creating socket failed: %s\n", strerror(errno));
        return std::nullopt;
    }

    int opt = 1;
    if (setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt))) {
        Logger::instance()->info("setsockopt failed: %s\n", strerror(errno));
        close(server_sock);
        return std::nullopt;
    }

    struct sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);

    if (bind(server_sock, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) < 0) {
        Logger::instance()->info("bind failed: %s\n", strerror(errno));
        close(server_sock);
        return std::nullopt;
    }

    if (listen(server_sock, 3) < 0) {
        Logger::instance()->info("listen failed: %s\n", strerror(errno));
        close(server_sock);
        return std::nullopt;
    }

    Logger::instance()->info("Tcp server listening on %d\n", port);

    return std::thread(&AAWProxy::handleClient, this, server_sock);
}
