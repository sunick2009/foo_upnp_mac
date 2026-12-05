#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace upnp {

// One SSDP M-SEARCH response (UPnP Device Architecture 1.1 §1.3.3).
struct SsdpResponse {
    std::string location; // device description URL
    std::string st;       // search target the response answers
    std::string usn;      // unique service name, "uuid:...::urn:..."
    std::string server;
    std::string fromAddress; // IPv4 address the datagram came from
};

// Common search targets.
inline constexpr const char* kSsdpAll = "ssdp:all";
inline constexpr const char* kSsdpRootDevice = "upnp:rootdevice";
inline constexpr const char* kSsdpMediaRenderer = "urn:schemas-upnp-org:device:MediaRenderer:1";
inline constexpr const char* kSsdpMediaServer = "urn:schemas-upnp-org:device:MediaServer:1";

// Builds the M-SEARCH request datagram for searchTarget.
std::string buildMSearchRequest(const std::string& searchTarget, int mxSeconds,
                                const std::string& host = "239.255.255.250:1900");

// Parses a response datagram. nullopt unless it is an "HTTP/1.1 200"
// response with a LOCATION header. Header names are case-insensitive.
std::optional<SsdpResponse> parseSsdpResponse(const std::string& datagram);

// Active SSDP discovery over UDP multicast (ADR-018). Blocking for
// `timeoutMs`; run it off the main thread.
class SsdpDiscovery {
public:
    struct Options {
        int timeoutMs = 3000;   // how long to collect responses
        int mxSeconds = 2;      // MX header: max response delay devices may use
        int sendCount = 2;      // UDP is lossy; send the request this many times
        std::string targetAddress = "239.255.255.250"; // tests may use 127.0.0.1
        uint16_t targetPort = 1900;
        // IPv4 address of the local interface to send multicast from;
        // empty uses the system default route.
        std::string interfaceAddress;
    };

    SsdpDiscovery();
    explicit SsdpDiscovery(Options options);

    // Responses deduplicated by USN (by LOCATION when USN is missing), in
    // arrival order. Throws DiscoveryException when the socket cannot be
    // set up or the request cannot be sent.
    std::vector<SsdpResponse> search(const std::string& searchTarget) const;

private:
    Options options_;
};

} // namespace upnp
