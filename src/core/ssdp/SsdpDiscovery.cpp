#include "ssdp/SsdpDiscovery.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <set>
#include <sstream>

#include "upnp/UpnpError.hpp"

namespace upnp {

namespace {

std::string trim(const std::string& text) {
    auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return "";
    auto end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Closes the socket on every exit path.
class Socket {
public:
    Socket() : fd_(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) {}
    ~Socket() {
        if (fd_ >= 0) ::close(fd_);
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    int fd() const { return fd_; }

private:
    int fd_;
};

[[noreturn]] void fail(const std::string& what) {
    throw DiscoveryException("SSDP " + what + ": " + std::strerror(errno));
}

} // namespace

std::string buildMSearchRequest(const std::string& searchTarget, int mxSeconds,
                                const std::string& host) {
    std::ostringstream out;
    out << "M-SEARCH * HTTP/1.1\r\n"
        << "HOST: " << host << "\r\n"
        << "MAN: \"ssdp:discover\"\r\n"
        << "MX: " << mxSeconds << "\r\n"
        << "ST: " << searchTarget << "\r\n"
        << "\r\n";
    return out.str();
}

std::optional<SsdpResponse> parseSsdpResponse(const std::string& datagram) {
    std::istringstream in(datagram);
    std::string statusLine;
    if (!std::getline(in, statusLine)) return std::nullopt;
    statusLine = trim(statusLine);
    // "HTTP/1.1 200 OK"; some devices send "HTTP/1.0 200 OK".
    if (statusLine.rfind("HTTP/1.", 0) != 0 ||
        statusLine.find(" 200") == std::string::npos) {
        return std::nullopt;
    }

    SsdpResponse response;
    std::string line;
    while (std::getline(in, line)) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = lower(trim(line.substr(0, colon)));
        std::string value = trim(line.substr(colon + 1));
        if (name == "location") response.location = value;
        else if (name == "st") response.st = value;
        else if (name == "usn") response.usn = value;
        else if (name == "server") response.server = value;
    }
    if (response.location.empty()) return std::nullopt;
    return response;
}

SsdpDiscovery::SsdpDiscovery() : SsdpDiscovery(Options{}) {}

SsdpDiscovery::SsdpDiscovery(Options options) : options_(std::move(options)) {}

std::vector<SsdpResponse> SsdpDiscovery::search(const std::string& searchTarget) const {
    Socket sock;
    if (sock.fd() < 0) fail("socket()");

    unsigned char ttl = 2; // stay inside the local network
    if (::setsockopt(sock.fd(), IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl) != 0) {
        fail("setsockopt(IP_MULTICAST_TTL)");
    }
    if (!options_.interfaceAddress.empty()) {
        in_addr iface{};
        if (::inet_pton(AF_INET, options_.interfaceAddress.c_str(), &iface) != 1) {
            throw DiscoveryException("SSDP interface address is not IPv4: " +
                                     options_.interfaceAddress);
        }
        if (::setsockopt(sock.fd(), IPPROTO_IP, IP_MULTICAST_IF, &iface, sizeof iface) != 0) {
            fail("setsockopt(IP_MULTICAST_IF)");
        }
    }

    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(options_.targetPort);
    if (::inet_pton(AF_INET, options_.targetAddress.c_str(), &target.sin_addr) != 1) {
        throw DiscoveryException("SSDP target address is not IPv4: " + options_.targetAddress);
    }

    std::string host = options_.targetAddress + ":" + std::to_string(options_.targetPort);
    std::string request = buildMSearchRequest(searchTarget, options_.mxSeconds, host);
    for (int i = 0; i < std::max(1, options_.sendCount); ++i) {
        auto sent = ::sendto(sock.fd(), request.data(), request.size(), 0,
                             reinterpret_cast<const sockaddr*>(&target), sizeof target);
        if (sent < 0) fail("sendto()");
    }

    std::vector<SsdpResponse> responses;
    std::set<std::string> seen;
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(options_.timeoutMs);
    char buffer[8192];

    while (true) {
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                             deadline - std::chrono::steady_clock::now())
                             .count();
        if (remaining <= 0) break;

        pollfd pfd{sock.fd(), POLLIN, 0};
        int ready = ::poll(&pfd, 1, static_cast<int>(remaining));
        if (ready < 0) {
            if (errno == EINTR) continue;
            fail("poll()");
        }
        if (ready == 0) break;

        sockaddr_in from{};
        socklen_t fromLen = sizeof from;
        auto n = ::recvfrom(sock.fd(), buffer, sizeof buffer, 0,
                            reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) continue;

        auto response = parseSsdpResponse(std::string(buffer, static_cast<size_t>(n)));
        if (!response) continue;
        char address[INET_ADDRSTRLEN] = {};
        ::inet_ntop(AF_INET, &from.sin_addr, address, sizeof address);
        response->fromAddress = address;

        const std::string& key = response->usn.empty() ? response->location : response->usn;
        if (seen.insert(key).second) responses.push_back(std::move(*response));
    }
    return responses;
}

} // namespace upnp
