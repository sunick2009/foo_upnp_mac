#pragma once

#include <optional>
#include <string>
#include <vector>

namespace upnp {

// The parts of a device description we need to talk to ContentDirectory.
// URLs are as found in the document (possibly relative); resolve them
// with UrlResolver before use.
struct DeviceDescription {
    std::string friendlyName;
    std::string urlBase;      // empty when <URLBase> is absent
    std::string serviceType;  // e.g. "urn:schemas-upnp-org:service:ContentDirectory:1"
    std::string controlUrl;
    std::string eventSubUrl;
    std::string scpdUrl;
};

// One <service> of a device description (ADR-018). URLs are unresolved.
struct ServiceInfo {
    std::string serviceType;  // e.g. "urn:schemas-upnp-org:service:AVTransport:1"
    std::string serviceId;
    std::string controlUrl;
    std::string eventSubUrl;
    std::string scpdUrl;
    std::string deviceType;   // type of the (possibly embedded) device owning it
    std::string deviceUdn;
};

// Every device and service in a description, root device first, then
// embedded devices in document order (ADR-018).
struct DeviceInfo {
    std::string deviceType;   // root device type, e.g. "...:device:MediaRenderer:1"
    std::string friendlyName; // root device
    std::string udn;          // root device
    std::string urlBase;      // empty when <URLBase> is absent
    std::vector<std::string> deviceTypes; // root + embedded devices
    std::vector<ServiceInfo> services;

    // First service whose serviceType starts with typePrefix, e.g.
    // "urn:schemas-upnp-org:service:AVTransport:" matches any version.
    std::optional<ServiceInfo> findService(const std::string& typePrefix) const;

    // Like findService, preferring a service of the device with deviceUdn
    // (e.g. the ConnectionManager of the same embedded device as an
    // AVTransport); falls back to any device.
    std::optional<ServiceInfo> findService(const std::string& typePrefix,
                                           const std::string& deviceUdn) const;

    // True if the root or an embedded device has a type starting with typePrefix.
    bool hasDeviceType(const std::string& typePrefix) const;
};

// Service and device type prefixes (version suffix omitted).
inline constexpr const char* kContentDirectoryServicePrefix =
    "urn:schemas-upnp-org:service:ContentDirectory:";
inline constexpr const char* kAVTransportServicePrefix =
    "urn:schemas-upnp-org:service:AVTransport:";
inline constexpr const char* kRenderingControlServicePrefix =
    "urn:schemas-upnp-org:service:RenderingControl:";
inline constexpr const char* kConnectionManagerServicePrefix =
    "urn:schemas-upnp-org:service:ConnectionManager:";
inline constexpr const char* kMediaServerDevicePrefix =
    "urn:schemas-upnp-org:device:MediaServer:";
inline constexpr const char* kMediaRendererDevicePrefix =
    "urn:schemas-upnp-org:device:MediaRenderer:";

// Parses a UPnP device description (rootDesc.xml).
class DeviceDescriptionParser {
public:
    // Locates the ContentDirectory service, searching embedded devices too.
    //
    // Throws XmlParseException on malformed XML,
    // ServiceNotFoundException when no ContentDirectory service exists.
    static DeviceDescription parse(const std::string& xml);

    // Lists every device type and service (ADR-018). Services with an
    // empty controlURL are skipped: nothing can be invoked on them.
    //
    // Throws XmlParseException on malformed XML or a missing <device>.
    static DeviceInfo parseDeviceInfo(const std::string& xml);
};

} // namespace upnp
