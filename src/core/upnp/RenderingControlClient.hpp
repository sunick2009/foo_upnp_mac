#pragma once

#include <string>

#include "upnp/SoapAction.hpp"

namespace upnp {

// RenderingControl:1 volume and mute on InstanceID 0, Channel "Master"
// (ADR-018). Exceptions as SoapActionClient::invoke.
class RenderingControlClient {
public:
    RenderingControlClient(HttpClient& http, std::string controlUrl, std::string serviceType);

    // Volume is device-defined 0..max (ui2); most renderers use 0-100.
    unsigned getVolume();
    void setVolume(unsigned volume);
    bool getMute();
    void setMute(bool mute);

    const std::string& controlUrl() const { return soap_.controlUrl(); }

private:
    SoapActionClient soap_;
};

} // namespace upnp
