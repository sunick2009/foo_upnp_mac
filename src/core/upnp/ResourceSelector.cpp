#include "upnp/ResourceSelector.hpp"

#include <limits>

#include "upnp/ConnectionManagerClient.hpp"

namespace upnp {

const std::vector<std::string>& defaultMimeTypePriority() {
    static const std::vector<std::string> kPriority = {
        "audio/flac",
        "audio/x-flac",
        "audio/wav",
        "audio/x-wav",
        "audio/aiff",
        "audio/mpeg",
        "audio/mp4",
        "audio/ogg",
        "audio/x-ms-wma",
    };
    return kPriority;
}

namespace {

bool isHttpGet(const UpnpResource& resource) {
    return resource.protocolInfo.rfind("http-get", 0) == 0;
}

size_t priorityRank(const std::string& mimeType,
                    const std::vector<std::string>& priority) {
    for (size_t i = 0; i < priority.size(); ++i) {
        if (priority[i] == mimeType) return i;
    }
    return std::numeric_limits<size_t>::max();
}

} // namespace

std::optional<UpnpResource> selectBestResource(
    const std::vector<UpnpResource>& resources,
    const std::vector<std::string>& mimeTypePriority) {
    const UpnpResource* best = nullptr;
    size_t bestRank = std::numeric_limits<size_t>::max();

    for (const auto& resource : resources) {
        if (!isHttpGet(resource)) continue;
        size_t rank = priorityRank(resource.mimeType, mimeTypePriority);
        if (!best || rank < bestRank) {
            best = &resource;
            bestRank = rank;
        }
    }

    if (!best) return std::nullopt;
    return *best;
}

std::optional<UpnpResource> selectBestResourceForSink(
    const std::vector<UpnpResource>& resources,
    const std::vector<std::string>& sinkProtocolInfo,
    const std::vector<std::string>& mimeTypePriority) {
    if (sinkProtocolInfo.empty()) return selectBestResource(resources, mimeTypePriority);

    std::vector<UpnpResource> accepted;
    for (const auto& resource : resources) {
        for (const auto& sink : sinkProtocolInfo) {
            if (protocolInfoMatches(resource.protocolInfo, sink)) {
                accepted.push_back(resource);
                break;
            }
        }
    }
    return selectBestResource(accepted, mimeTypePriority);
}

} // namespace upnp
