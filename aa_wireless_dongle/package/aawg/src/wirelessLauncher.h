#pragma once

#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <vector>
#include <limits>

#include "common.h"
#include "connection.h"

#include <google/protobuf/message_lite.h>
#include "proto/WifiStartRequest.pb.h"
#include "proto/WifiReplies.pb.h"
#include "proto/WifiInfoResponse.pb.h"

// The launch sequence runs on the D-Bus dispatcher thread. Bound every read and
// write so an unresponsive phone cannot stall all other D-Bus callbacks. Long
// enough to cover the phone joining the WiFi network before it reports status.
static constexpr time_t LAUNCH_IO_TIMEOUT_SECONDS = 30;


class AAWirelessLauncher {
public:
    AAWirelessLauncher(int fd): m_fd(fd) {};

    void launch(timeval timeout = {LAUNCH_IO_TIMEOUT_SECONDS, 0}) {
        Connection::instance().event(Connection::Step::Bluetooth, m_attempt);
        // Make fd blocking
        int fd_flags = fcntl(m_fd, F_GETFL);
        fcntl(m_fd, F_SETFL, fd_flags & ~O_NONBLOCK);

        if (setsockopt(m_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
            setsockopt(m_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) {
            Logger::instance()->info("Setting bluetooth socket timeout failed: %s. Abort.\n", strerror(errno));
            return;
        }

        WifiInfo wifiInfo = Config::instance()->getWifiInfo();

        Logger::instance()->info("Sending WifiStartRequest (ip: %s, port: %d)\n", wifiInfo.ipAddress.c_str(), wifiInfo.port);
        WifiStartRequest wifiStartRequest;
        wifiStartRequest.set_ip_address(wifiInfo.ipAddress);
        wifiStartRequest.set_port(wifiInfo.port);

        if (!SendMessage(MessageId::WifiStartRequest, &wifiStartRequest)) {
            return;
        }

        // Some phones send their start status before requesting credentials.
        MessageId messageId = ReadMessage();
        const bool earlyStart = messageId == MessageId::WifiStartResponse;
        if (earlyStart) messageId = ReadMessage();

        if (messageId != MessageId::WifiInfoRequest) {
            if (messageId != MessageId::Invalid)
                Connection::instance().event(Connection::Step::WifiUnknown, m_attempt, static_cast<int>(messageId));
            Logger::instance()->info("Expected WifiInfoRequest, got %s (%d). Abort.\n", MessageName(messageId).c_str(), static_cast<int>(messageId));
            return;
        }

        WifiInfoResponse wifiInfoResponse;
        wifiInfoResponse.set_ssid(wifiInfo.ssid);
        wifiInfoResponse.set_key(wifiInfo.key);
        wifiInfoResponse.set_bssid(wifiInfo.bssid);
        wifiInfoResponse.set_security_mode(wifiInfo.securityMode);
        wifiInfoResponse.set_access_point_type(wifiInfo.accessPointType);

        if (!SendMessage(MessageId::WifiInfoResponse, &wifiInfoResponse)) {
            return;
        }

        Connection::instance().event(Connection::Step::WifiInfo, m_attempt);
        // Keep the original bound of three incoming frames. Reports never
        // close the TCP socket, even if an older phone uses a different format.
        for (int i = 0; i < (earlyStart ? 1 : 2); ++i) {
            const auto response = ReadMessage();
            if (response == MessageId::Invalid) break;
            if (response != MessageId::WifiStartResponse && response != MessageId::WifiConnectStatus)
                Connection::instance().event(Connection::Step::WifiUnknown, m_attempt, static_cast<int>(response));
        }
    }

private:
    enum class MessageId {
        Invalid = -1,
        WifiStartRequest = 1,
        WifiInfoRequest = 2,
        WifiInfoResponse = 3,
        WifiVersionRequest = 4,
        WifiVersionResponse = 5,
        WifiConnectStatus = 6,
        WifiStartResponse = 7,
    };
    std::string MessageName(MessageId messageId) {
        switch (messageId) {
            case MessageId::WifiStartRequest:
                return "WifiStartRequest";
            case MessageId::WifiInfoRequest:
                return "WifiInfoRequest";
            case MessageId::WifiInfoResponse:
                return "WifiInfoResponse";
            case MessageId::WifiVersionRequest:
                return "WifiVersionRequest";
            case MessageId::WifiVersionResponse:
                return "WifiVersionResponse";
            case MessageId::WifiConnectStatus:
                return "WifiConnectStatus";
            case MessageId::WifiStartResponse:
                return "WifiStartResponse";
            default:
                return "UNKNOWN";
        }
    }

    bool WriteFully(const unsigned char* buffer, size_t length) {
        size_t remainingBytes = length;
        while (remainingBytes > 0) {
            ssize_t wrote = write(m_fd, buffer, remainingBytes);

            if (wrote < 0 && errno == EINTR) {
                continue;
            }
            if (wrote < 0) {
                return false;
            }
            if (wrote == 0) {
                errno = EIO;
                return false;
            }

            buffer += wrote;
            remainingBytes -= wrote;
        }

        return true;
    }

    bool ReadFully(unsigned char* buffer, size_t length) {
        size_t remainingBytes = length;
        while (remainingBytes > 0) {
            ssize_t readBytes = read(m_fd, buffer, remainingBytes);

            if (readBytes < 0 && errno == EINTR) {
                continue;
            }
            if (readBytes < 0) {
                return false;
            }
            if (readBytes == 0) {
                errno = ECONNRESET;
                return false;
            }

            buffer += readBytes;
            remainingBytes -= readBytes;
        }

        return true;
    }

    bool SendMessage(MessageId messageId, google::protobuf::MessageLite* message) {
        const size_t messageSize = message->ByteSizeLong();
        if (messageSize > std::numeric_limits<uint16_t>::max()) {
            Logger::instance()->info("%s too large to send: %zu bytes\n", MessageName(messageId).c_str(), messageSize);
            return false;
        }

        std::vector<unsigned char> buffer(messageSize + 4);

        uint16_t networkShort = 0;
        networkShort = htons(static_cast<uint16_t>(messageSize));
        memcpy(buffer.data(), &networkShort, sizeof(networkShort));

        networkShort = htons(static_cast<uint16_t>(messageId));
        memcpy(buffer.data() + 2, &networkShort, sizeof(networkShort));

        if (!message->SerializeToArray(buffer.data() + 4, static_cast<int>(messageSize))) {
            Logger::instance()->info("Error serializing %s, messageId: %d\n", MessageName(messageId).c_str(), static_cast<int>(messageId));
            return false;
        }

        if (!WriteFully(buffer.data(), buffer.size())) {
            Logger::instance()->info("Error sending %s, messageId: %d: %s\n", MessageName(messageId).c_str(), static_cast<int>(messageId), strerror(errno));
            return false;
        }

        Logger::instance()->info("Sent %s, messageId: %d, wrote %zu bytes\n", MessageName(messageId).c_str(), static_cast<int>(messageId), buffer.size());
        return true;
    }

    template<class Reply>
    void Observe(const std::vector<unsigned char>& payload, Connection::Step success) {
        using Step = Connection::Step;
        Reply reply;
        if (!reply.ParseFromArray(payload.data(), static_cast<int>(payload.size()))) {
            Connection::instance().event(Step::WifiMalformed, m_attempt);
            return;
        }
        // Zero and negative results belong to the legacy status convention.
        // Leave unrecognised values advisory, never infer success from absence.
        const int code = reply.status();
        Step result = Step::WifiUnknown;
        if (reply.has_status()) {
            if (code == 0) result = success;
            else if (code < 0) result = Step::WifiRejected;
        }
        Connection::instance().event(result, m_attempt, code);
    }

    MessageId ReadFailure() {
        const int error = errno;
        using Step = Connection::Step;
        Step reason = Step::WifiIoError;
        if (error == EAGAIN || error == EWOULDBLOCK) reason = Step::WifiTimeout;
        if (error == ECONNRESET) reason = Step::WifiTruncated;
        Connection::instance().event(reason, m_attempt, error);
        return MessageId::Invalid;
    }

    MessageId ReadMessage() {
        uint16_t networkShort = 0;
        if (!ReadFully(reinterpret_cast<unsigned char*>(&networkShort), sizeof(networkShort))) {
            return ReadFailure();
        }
        uint16_t length = ntohs(networkShort);

        if (!ReadFully(reinterpret_cast<unsigned char*>(&networkShort), sizeof(networkShort))) {
            return ReadFailure();
        }
        MessageId messageId = static_cast<MessageId>(ntohs(networkShort));

        Logger::instance()->info("Read %s. length: %d, messageId: %d\n", MessageName(messageId).c_str(), length, static_cast<int>(messageId));

        std::vector<unsigned char> buffer(length);
        if (length > 0 && !ReadFully(buffer.data(), buffer.size())) {
            return ReadFailure();
        }

        if (messageId == MessageId::WifiStartResponse)
            Observe<WifiStartResponse>(buffer, Connection::Step::WifiStart);
        if (messageId == MessageId::WifiConnectStatus)
            Observe<WifiConnectStatus>(buffer, Connection::Step::WifiConnected);

        return messageId;
    }

    int m_fd;
    const unsigned m_attempt = Connection::instance().stamp().id;
};
