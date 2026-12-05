#pragma once

#include <optional>
#include <string>

namespace upnp {

// UPnP AV time values ("H+:MM:SS[.F+]" or "H+:MM:SS[.F0/F1]"), as used by
// AVTransport RelTime / TrackDuration / Seek targets and DIDL <res duration>.

// Seconds, or nullopt for empty, "NOT_IMPLEMENTED" or malformed text.
std::optional<double> parseUpnpTime(const std::string& text);

// "H:MM:SS", whole seconds, negative values clamped to 0.
std::string formatUpnpTime(double seconds);

} // namespace upnp
