#include "upnp/DeviceDescriptionParser.hpp"

#include <pugixml.hpp>

#include "upnp/UpnpError.hpp"

namespace upnp {

namespace {

bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
}

pugi::xml_document loadDocument(const std::string& xml) {
    pugi::xml_document doc;
    pugi::xml_parse_result result = doc.load_string(xml.c_str());
    if (!result) {
        throw XmlParseException(
            std::string("device description is not valid XML: ") + result.description());
    }
    return doc;
}

// Depth-first over <device> and its <deviceList>, in document order.
void collectDevice(const pugi::xml_node& device, DeviceInfo& info) {
    std::string deviceType = device.child("deviceType").child_value();
    std::string udn = device.child("UDN").child_value();
    info.deviceTypes.push_back(deviceType);

    for (auto service : device.child("serviceList").children("service")) {
        ServiceInfo s;
        s.serviceType = service.child("serviceType").child_value();
        s.serviceId = service.child("serviceId").child_value();
        s.controlUrl = service.child("controlURL").child_value();
        s.eventSubUrl = service.child("eventSubURL").child_value();
        s.scpdUrl = service.child("SCPDURL").child_value();
        s.deviceType = deviceType;
        s.deviceUdn = udn;
        if (s.controlUrl.empty()) continue;
        info.services.push_back(std::move(s));
    }

    for (auto child : device.child("deviceList").children("device")) {
        collectDevice(child, info);
    }
}

} // namespace

std::optional<ServiceInfo> DeviceInfo::findService(const std::string& typePrefix) const {
    for (const auto& service : services) {
        if (startsWith(service.serviceType, typePrefix)) return service;
    }
    return std::nullopt;
}

std::optional<ServiceInfo> DeviceInfo::findService(const std::string& typePrefix,
                                                   const std::string& deviceUdn) const {
    for (const auto& service : services) {
        if (service.deviceUdn == deviceUdn && startsWith(service.serviceType, typePrefix)) {
            return service;
        }
    }
    return findService(typePrefix);
}

bool DeviceInfo::hasDeviceType(const std::string& typePrefix) const {
    for (const auto& type : deviceTypes) {
        if (startsWith(type, typePrefix)) return true;
    }
    return false;
}

DeviceDescription DeviceDescriptionParser::parse(const std::string& xml) {
    pugi::xml_document doc = loadDocument(xml);

    DeviceDescription desc;
    desc.urlBase = doc.child("root").child("URLBase").child_value();
    desc.friendlyName = doc.child("root").child("device").child("friendlyName").child_value();

    // "//service" also finds services of embedded devices (deviceList).
    for (auto& node : doc.select_nodes("//service")) {
        std::string serviceType = node.node().child("serviceType").child_value();
        if (!startsWith(serviceType, kContentDirectoryServicePrefix)) continue;

        desc.serviceType = serviceType;
        desc.controlUrl = node.node().child("controlURL").child_value();
        desc.eventSubUrl = node.node().child("eventSubURL").child_value();
        desc.scpdUrl = node.node().child("SCPDURL").child_value();

        if (desc.controlUrl.empty()) {
            throw XmlParseException(
                "ContentDirectory service found but its controlURL is empty");
        }
        return desc;
    }

    throw ServiceNotFoundException(
        "no ContentDirectory service in device description" +
        (desc.friendlyName.empty() ? "" : " of \"" + desc.friendlyName + "\""));
}

DeviceInfo DeviceDescriptionParser::parseDeviceInfo(const std::string& xml) {
    pugi::xml_document doc = loadDocument(xml);

    auto root = doc.child("root");
    auto device = root.child("device");
    if (!device) {
        throw XmlParseException("device description has no <root><device> element");
    }

    DeviceInfo info;
    info.urlBase = root.child("URLBase").child_value();
    info.deviceType = device.child("deviceType").child_value();
    info.friendlyName = device.child("friendlyName").child_value();
    info.udn = device.child("UDN").child_value();
    collectDevice(device, info);
    return info;
}

} // namespace upnp
