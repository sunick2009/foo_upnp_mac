#pragma once

#include <string>
#include <vector>

#include "upnp/SoapAction.hpp"

namespace upnp {

struct ProtocolInfoLists {
    std::vector<std::string> source; // formats the device can serve
    std::vector<std::string> sink;   // formats the device can render
};

// Splits a comma-separated protocolInfo list. "\," inside an entry
// (allowed by DLNA in the 4th field) is kept as a literal comma.
std::vector<std::string> splitProtocolInfoList(const std::string& text);

// True when a <res> protocolInfo is accepted by one sink entry: protocol
// and network fields equal or "*", contentFormat equal ignoring case and
// MIME parameters ("audio/L16;rate=44100" matches "audio/L16") or "*".
// The 4th (additional info) field is ignored.
bool protocolInfoMatches(const std::string& resourceProtocolInfo,
                         const std::string& sinkProtocolInfo);

// ConnectionManager:1 (ADR-018). Exceptions as SoapActionClient::invoke.
class ConnectionManagerClient {
public:
    ConnectionManagerClient(HttpClient& http, std::string controlUrl, std::string serviceType);

    ProtocolInfoLists getProtocolInfo();

private:
    SoapActionClient soap_;
};

} // namespace upnp
