#pragma once

#include <memory>
#include <string>

#include "http/HttpClient.hpp"
#include "upnp/AVTransportClient.hpp"
#include "upnp/ConnectionManagerClient.hpp"
#include "upnp/DeviceDescriptionParser.hpp"
#include "upnp/RenderingControlClient.hpp"

namespace upnp {

// A connected MediaRenderer (ADR-018): fetches the device description,
// resolves the service control URLs and owns one client per service.
// AVTransport is required; RenderingControl and ConnectionManager are
// optional (nullptr when the renderer lacks them).
//
// Blocking (ADR-008). The HttpClient must outlive the client.
class RendererClient {
public:
    // Throws HttpException on network or non-200 failures,
    // XmlParseException when the description is unusable,
    // ServiceNotFoundException when there is no AVTransport service.
    static RendererClient connect(HttpClient& http, const std::string& descriptionUrl);

    const DeviceInfo& device() const { return device_; }
    const std::string& descriptionUrl() const { return descriptionUrl_; }

    AVTransportClient& avTransport() { return *avTransport_; }
    RenderingControlClient* renderingControl() { return renderingControl_.get(); }
    ConnectionManagerClient* connectionManager() { return connectionManager_.get(); }

private:
    RendererClient() = default;

    DeviceInfo device_;
    std::string descriptionUrl_;
    std::unique_ptr<AVTransportClient> avTransport_;
    std::unique_ptr<RenderingControlClient> renderingControl_;
    std::unique_ptr<ConnectionManagerClient> connectionManager_;
};

} // namespace upnp
