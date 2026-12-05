#include "upnp/RendererClient.hpp"

#include "upnp/UpnpError.hpp"
#include "upnp/UrlResolver.hpp"

namespace upnp {

RendererClient RendererClient::connect(HttpClient& http, const std::string& descriptionUrl) {
    auto response = http.get(descriptionUrl);
    if (response.statusCode != 200) {
        throw HttpException("fetching device description " + descriptionUrl +
                                " returned HTTP " + std::to_string(response.statusCode),
                            response.statusCode);
    }

    RendererClient client;
    client.descriptionUrl_ = descriptionUrl;
    client.device_ = DeviceDescriptionParser::parseDeviceInfo(response.body);
    UrlResolver resolver(descriptionUrl, client.device_.urlBase);

    auto avTransport = client.device_.findService(kAVTransportServicePrefix);
    if (!avTransport) {
        const auto& name = client.device_.friendlyName;
        throw ServiceNotFoundException(
            "no AVTransport service in device description" +
            (name.empty() ? "" : " of \"" + name + "\"") +
            " (it is not a MediaRenderer, or its renderer is disabled)");
    }
    client.avTransport_ = std::make_unique<AVTransportClient>(
        http, resolver.resolve(avTransport->controlUrl), avTransport->serviceType);

    if (auto rc = client.device_.findService(kRenderingControlServicePrefix, avTransport->deviceUdn)) {
        client.renderingControl_ = std::make_unique<RenderingControlClient>(
            http, resolver.resolve(rc->controlUrl), rc->serviceType);
    }
    if (auto cm = client.device_.findService(kConnectionManagerServicePrefix, avTransport->deviceUdn)) {
        client.connectionManager_ = std::make_unique<ConnectionManagerClient>(
            http, resolver.resolve(cm->controlUrl), cm->serviceType);
    }
    return client;
}

} // namespace upnp
