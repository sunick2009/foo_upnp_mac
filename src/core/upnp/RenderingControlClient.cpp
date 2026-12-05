#include "upnp/RenderingControlClient.hpp"

#include <cstdlib>

namespace upnp {

namespace {

const SoapArguments kMaster = {{"InstanceID", "0"}, {"Channel", "Master"}};

SoapArguments withMaster(std::string name, std::string value) {
    SoapArguments args = kMaster;
    args.emplace_back(std::move(name), std::move(value));
    return args;
}

} // namespace

RenderingControlClient::RenderingControlClient(HttpClient& http, std::string controlUrl,
                                               std::string serviceType)
    : soap_(http, std::move(controlUrl), std::move(serviceType)) {}

unsigned RenderingControlClient::getVolume() {
    auto values = soap_.invoke("GetVolume", kMaster);
    return static_cast<unsigned>(std::strtoul(values["CurrentVolume"].c_str(), nullptr, 10));
}

void RenderingControlClient::setVolume(unsigned volume) {
    soap_.invoke("SetVolume", withMaster("DesiredVolume", std::to_string(volume)));
}

bool RenderingControlClient::getMute() {
    auto values = soap_.invoke("GetMute", kMaster);
    const std::string& mute = values["CurrentMute"];
    return mute == "1" || mute == "true" || mute == "True" || mute == "yes";
}

void RenderingControlClient::setMute(bool mute) {
    soap_.invoke("SetMute", withMaster("DesiredMute", mute ? "1" : "0"));
}

} // namespace upnp
