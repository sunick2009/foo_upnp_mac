#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "component/RendererQueue.hpp"
#include "http/HttpClient.hpp"
#include "upnp/DidlLiteWriter.hpp"
#include "upnp/RendererClient.hpp"
#include "upnp/ResourceSelector.hpp"
#include "upnp/ScpdParser.hpp"
#include "upnp/UpnpError.hpp"
#include "upnp/UrlResolver.hpp"

namespace dms {

// One connected MediaRenderer (ADR-018). Like BrowseSession it is not
// thread-safe: every call goes through the renderer bar's own serial
// queue, so the blocking HttpClient is never used concurrently and
// polling never waits behind a long browse.
class RendererSession {
public:
    explicit RendererSession(std::string descriptionUrl)
        : descriptionUrl_(std::move(descriptionUrl)),
          // Renderer actions are small; fail fast so the 1s poll and the
          // transport buttons stay responsive when the renderer vanishes.
          http_(upnp::HttpClient::Options{.timeoutSeconds = 5,
                                          .connectTimeoutSeconds = 3}) {}

    // Fetches the description, the Sink list and the AVTransport SCPD on
    // first use. Throws upnp errors (ServiceNotFound when not a renderer).
    void connectIfNeeded() {
        if (client_) return;
        client_ = std::make_unique<upnp::RendererClient>(
            upnp::RendererClient::connect(http_, descriptionUrl_));
        if (auto* cm = client_->connectionManager()) {
            try {
                sink_ = cm->getProtocolInfo().sink;
            } catch (const upnp::UpnpException&) {
                sink_.clear(); // unknown: fall back to the plain selector
            }
        }
        nextSupported_ = scpdDeclares("SetNextAVTransportURI");
    }

    upnp::RendererClient& client() {
        connectIfNeeded();
        return *client_;
    }

    std::string friendlyName() const {
        return client_ ? client_->device().friendlyName : std::string{};
    }
    const std::string& descriptionUrl() const { return descriptionUrl_; }
    bool nextSupported() const { return nextSupported_; }

    // Queue entries for the playable items, choosing each resource against
    // the renderer's Sink list. skipped counts items with none accepted.
    std::vector<component::QueueEntry> makeEntries(const std::vector<upnp::UpnpObject>& objects,
                                                   size_t& skipped) {
        connectIfNeeded();
        std::vector<component::QueueEntry> entries;
        skipped = 0;
        for (const auto& object : objects) {
            if (object.type == upnp::UpnpObjectType::Container) continue;
            auto resource = upnp::selectBestResourceForSink(object.resources, sink_);
            if (!resource) {
                ++skipped;
                continue;
            }
            entries.push_back({resource->url, upnp::DidlLiteWriter::writeItem(object, *resource),
                               object.title});
        }
        return entries;
    }

private:
    // True when the AVTransport SCPD lists action, or when the SCPD cannot
    // be read (optimistic; a fault later turns it off).
    bool scpdDeclares(const std::string& action) {
        auto avt = client_->device().findService(upnp::kAVTransportServicePrefix);
        if (!avt || avt->scpdUrl.empty()) return true;
        try {
            upnp::UrlResolver resolver(descriptionUrl_, client_->device().urlBase);
            auto response = http_.get(resolver.resolve(avt->scpdUrl));
            if (response.statusCode != 200) return true;
            for (const auto& a : upnp::ScpdParser::parseActions(response.body)) {
                if (a.name == action) return true;
            }
            return false;
        } catch (const std::exception&) {
            return true;
        }
    }

    std::string descriptionUrl_;
    upnp::HttpClient http_;
    std::unique_ptr<upnp::RendererClient> client_;
    std::vector<std::string> sink_;
    bool nextSupported_ = true;
};

} // namespace dms
