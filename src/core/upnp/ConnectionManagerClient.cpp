#include "upnp/ConnectionManagerClient.hpp"

#include <algorithm>
#include <array>
#include <cctype>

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

// protocol:network:contentFormat:additionalInfo; missing fields are "".
std::array<std::string, 4> fields(const std::string& protocolInfo) {
    std::array<std::string, 4> out;
    size_t start = 0;
    for (size_t i = 0; i < 4; ++i) {
        size_t colon = (i < 3) ? protocolInfo.find(':', start) : std::string::npos;
        if (colon == std::string::npos) {
            out[i] = protocolInfo.substr(std::min(start, protocolInfo.size()));
            break;
        }
        out[i] = protocolInfo.substr(start, colon - start);
        start = colon + 1;
    }
    return out;
}

std::string baseMime(const std::string& contentFormat) {
    return lower(trim(contentFormat.substr(0, contentFormat.find(';'))));
}

bool fieldMatches(const std::string& resource, const std::string& sink) {
    return sink == "*" || resource == "*" || lower(resource) == lower(sink);
}

} // namespace

std::vector<std::string> splitProtocolInfoList(const std::string& text) {
    std::vector<std::string> entries;
    std::string current;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == ',') {
            current += ',';
            ++i;
        } else if (text[i] == ',') {
            if (auto entry = trim(current); !entry.empty()) entries.push_back(entry);
            current.clear();
        } else {
            current += text[i];
        }
    }
    if (auto entry = trim(current); !entry.empty()) entries.push_back(entry);
    return entries;
}

bool protocolInfoMatches(const std::string& resourceProtocolInfo,
                         const std::string& sinkProtocolInfo) {
    auto res = fields(trim(resourceProtocolInfo));
    auto sink = fields(trim(sinkProtocolInfo));
    if (!fieldMatches(res[0], sink[0])) return false;
    if (!fieldMatches(res[1], sink[1])) return false;
    return trim(sink[2]) == "*" || baseMime(res[2]) == baseMime(sink[2]);
}

ConnectionManagerClient::ConnectionManagerClient(HttpClient& http, std::string controlUrl,
                                                 std::string serviceType)
    : soap_(http, std::move(controlUrl), std::move(serviceType)) {}

ProtocolInfoLists ConnectionManagerClient::getProtocolInfo() {
    auto values = soap_.invoke("GetProtocolInfo");
    ProtocolInfoLists lists;
    lists.source = splitProtocolInfoList(values["Source"]);
    lists.sink = splitProtocolInfoList(values["Sink"]);
    return lists;
}

} // namespace upnp
