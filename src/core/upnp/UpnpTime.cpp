#include "upnp/UpnpTime.hpp"

#include <cmath>
#include <cstdio>
#include <regex>

namespace upnp {

std::optional<double> parseUpnpTime(const std::string& text) {
    // Optional sign (allowed by the spec for relative seeks), hours of any
    // width, then minutes/seconds, then an optional decimal or F0/F1 fraction.
    static const std::regex kPattern(
        R"(^\s*([+-]?)(\d+):([0-5]?\d):([0-5]?\d)(?:\.(\d+)(?:/(\d+))?)?\s*$)");
    std::smatch m;
    if (!std::regex_match(text, m, kPattern)) return std::nullopt;

    double seconds = std::stod(m[2]) * 3600 + std::stod(m[3]) * 60 + std::stod(m[4]);
    if (m[5].matched) {
        if (m[6].matched) {
            double denominator = std::stod(m[6]);
            if (denominator > 0) seconds += std::stod(m[5]) / denominator;
        } else {
            seconds += std::stod("0." + m[5].str());
        }
    }
    return m[1] == "-" ? -seconds : seconds;
}

std::string formatUpnpTime(double seconds) {
    long total = seconds > 0 ? static_cast<long>(std::floor(seconds)) : 0;
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%ld:%02ld:%02ld", total / 3600, total % 3600 / 60,
                  total % 60);
    return buffer;
}

} // namespace upnp
