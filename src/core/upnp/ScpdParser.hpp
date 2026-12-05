#pragma once

#include <string>
#include <vector>

namespace upnp {

// One <action> of a service description (SCPD).
struct ScpdAction {
    std::string name;
    std::vector<std::string> inArguments;  // in declaration order
    std::vector<std::string> outArguments;
};

// Parses a UPnP service description (SCPD) to learn which actions a
// device actually implements (ADR-018: foo_upnp's renderer actions are
// verified this way rather than assumed).
//
// Throws XmlParseException on malformed XML or a missing <scpd> root.
class ScpdParser {
public:
    static std::vector<ScpdAction> parseActions(const std::string& xml);
};

} // namespace upnp
