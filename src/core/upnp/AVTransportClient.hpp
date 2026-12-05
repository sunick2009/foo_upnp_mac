#pragma once

#include <optional>
#include <string>
#include <vector>

#include "upnp/SoapAction.hpp"

namespace upnp {

// AVTransport CurrentTransportState values (UPnP AV AVTransport:1 §2.2.1).
enum class TransportState {
    Stopped,
    Playing,
    Transitioning,
    PausedPlayback,
    PausedRecording,
    Recording,
    NoMediaPresent,
    Unknown, // vendor-specific or unrecognized; see TransportInfo::rawState
};

TransportState parseTransportState(const std::string& text);

struct TransportInfo {
    TransportState state = TransportState::Unknown;
    std::string rawState;   // CurrentTransportState as sent
    std::string status;     // CurrentTransportStatus: "OK" / "ERROR_OCCURRED" / ...
    std::string speed;      // CurrentSpeed, normally "1"
};

struct PositionInfo {
    unsigned track = 0;
    std::optional<double> trackDuration; // seconds; nullopt when unknown
    std::optional<double> relTime;       // seconds into the track
    std::string trackUri;
    std::string trackMetadata;           // DIDL-Lite, unescaped
};

struct MediaInfo {
    unsigned nrTracks = 0;
    std::optional<double> mediaDuration;
    std::string currentUri;
    std::string currentUriMetadata;
    std::string nextUri;
    std::string nextUriMetadata;
};

// Seek units this client sends (A_ARG_TYPE_SeekMode).
enum class SeekUnit {
    RelTime, // "REL_TIME": position within the current track
    AbsTime, // "ABS_TIME": position within the whole media
    TrackNr, // "TRACK_NR": target is a 1-based track number
};

// AVTransport:1 actions on InstanceID 0 (ADR-018). Every call is one
// blocking SOAP round trip; exceptions as SoapActionClient::invoke.
class AVTransportClient {
public:
    AVTransportClient(HttpClient& http, std::string controlUrl, std::string serviceType);

    void setAVTransportUri(const std::string& uri, const std::string& metadata);
    void setNextAVTransportUri(const std::string& uri, const std::string& metadata);
    void play(const std::string& speed = "1");
    void pause();
    void stop();
    // REL_TIME / ABS_TIME targets are formatted as H:MM:SS.
    void seek(SeekUnit unit, double target);
    void next();
    void previous();

    TransportInfo getTransportInfo();
    PositionInfo getPositionInfo();
    MediaInfo getMediaInfo();
    // Comma-separated Actions split into names ("Play", "Seek", ...).
    std::vector<std::string> getCurrentTransportActions();

    const std::string& controlUrl() const { return soap_.controlUrl(); }

private:
    SoapValues call(const std::string& action, SoapArguments arguments = {});

    SoapActionClient soap_;
};

} // namespace upnp
