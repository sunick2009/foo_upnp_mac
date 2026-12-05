#include "upnp/AVTransportClient.hpp"

#include <cstdlib>

#include "upnp/UpnpTime.hpp"

namespace upnp {

namespace {

unsigned toUnsigned(const std::string& text) {
    return static_cast<unsigned>(std::strtoul(text.c_str(), nullptr, 10));
}

std::string valueOf(const SoapValues& values, const char* name) {
    auto it = values.find(name);
    return it == values.end() ? std::string() : it->second;
}

std::string trim(const std::string& text) {
    auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return "";
    auto end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

} // namespace

TransportState parseTransportState(const std::string& text) {
    if (text == "STOPPED") return TransportState::Stopped;
    if (text == "PLAYING") return TransportState::Playing;
    if (text == "TRANSITIONING") return TransportState::Transitioning;
    if (text == "PAUSED_PLAYBACK") return TransportState::PausedPlayback;
    if (text == "PAUSED_RECORDING") return TransportState::PausedRecording;
    if (text == "RECORDING") return TransportState::Recording;
    if (text == "NO_MEDIA_PRESENT") return TransportState::NoMediaPresent;
    return TransportState::Unknown;
}

AVTransportClient::AVTransportClient(HttpClient& http, std::string controlUrl,
                                     std::string serviceType)
    : soap_(http, std::move(controlUrl), std::move(serviceType)) {}

SoapValues AVTransportClient::call(const std::string& action, SoapArguments arguments) {
    arguments.insert(arguments.begin(), {"InstanceID", "0"});
    return soap_.invoke(action, arguments);
}

void AVTransportClient::setAVTransportUri(const std::string& uri, const std::string& metadata) {
    call("SetAVTransportURI", {{"CurrentURI", uri}, {"CurrentURIMetaData", metadata}});
}

void AVTransportClient::setNextAVTransportUri(const std::string& uri,
                                              const std::string& metadata) {
    call("SetNextAVTransportURI", {{"NextURI", uri}, {"NextURIMetaData", metadata}});
}

void AVTransportClient::play(const std::string& speed) { call("Play", {{"Speed", speed}}); }
void AVTransportClient::pause() { call("Pause"); }
void AVTransportClient::stop() { call("Stop"); }
void AVTransportClient::next() { call("Next"); }
void AVTransportClient::previous() { call("Previous"); }

void AVTransportClient::seek(SeekUnit unit, double target) {
    switch (unit) {
        case SeekUnit::RelTime:
            call("Seek", {{"Unit", "REL_TIME"}, {"Target", formatUpnpTime(target)}});
            return;
        case SeekUnit::AbsTime:
            call("Seek", {{"Unit", "ABS_TIME"}, {"Target", formatUpnpTime(target)}});
            return;
        case SeekUnit::TrackNr:
            call("Seek", {{"Unit", "TRACK_NR"},
                          {"Target", std::to_string(static_cast<long>(target))}});
            return;
    }
}

TransportInfo AVTransportClient::getTransportInfo() {
    auto values = call("GetTransportInfo");
    TransportInfo info;
    info.rawState = valueOf(values, "CurrentTransportState");
    info.state = parseTransportState(info.rawState);
    info.status = valueOf(values, "CurrentTransportStatus");
    info.speed = valueOf(values, "CurrentSpeed");
    return info;
}

PositionInfo AVTransportClient::getPositionInfo() {
    auto values = call("GetPositionInfo");
    PositionInfo info;
    info.track = toUnsigned(valueOf(values, "Track"));
    info.trackDuration = parseUpnpTime(valueOf(values, "TrackDuration"));
    info.relTime = parseUpnpTime(valueOf(values, "RelTime"));
    info.trackUri = valueOf(values, "TrackURI");
    info.trackMetadata = valueOf(values, "TrackMetaData");
    return info;
}

MediaInfo AVTransportClient::getMediaInfo() {
    auto values = call("GetMediaInfo");
    MediaInfo info;
    info.nrTracks = toUnsigned(valueOf(values, "NrTracks"));
    info.mediaDuration = parseUpnpTime(valueOf(values, "MediaDuration"));
    info.currentUri = valueOf(values, "CurrentURI");
    info.currentUriMetadata = valueOf(values, "CurrentURIMetaData");
    info.nextUri = valueOf(values, "NextURI");
    info.nextUriMetadata = valueOf(values, "NextURIMetaData");
    return info;
}

std::vector<std::string> AVTransportClient::getCurrentTransportActions() {
    std::string text = valueOf(call("GetCurrentTransportActions"), "Actions");
    std::vector<std::string> actions;
    size_t start = 0;
    while (start <= text.size()) {
        size_t comma = text.find(',', start);
        if (comma == std::string::npos) comma = text.size();
        std::string name = trim(text.substr(start, comma - start));
        if (!name.empty()) actions.push_back(name);
        start = comma + 1;
    }
    return actions;
}

} // namespace upnp
