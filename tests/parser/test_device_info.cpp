#include <catch2/catch_test_macros.hpp>

#include "TestHelpers.hpp"
#include "upnp/DeviceDescriptionParser.hpp"
#include "upnp/UpnpError.hpp"

using upnp::DeviceDescriptionParser;

TEST_CASE("device info lists every service of a real foo_upnp server",
          "[parser][device][renderer]") {
    auto info = DeviceDescriptionParser::parseDeviceInfo(
        readFixture("device_descriptions/foo_upnp_0.99.49_DeviceDescription.xml"));

    CHECK(info.deviceType == "urn:schemas-upnp-org:device:MediaServer:1");
    CHECK(info.udn == "uuid:2c70f272-fc91-4c7f-419a-2d7b6858b559");
    REQUIRE(info.services.size() == 4);
    CHECK(info.services[3].serviceType == "urn:bubblesoft-com:service:Control:1");
    CHECK(info.hasDeviceType(upnp::kMediaServerDevicePrefix));
    // The Windows instance had its renderer disabled when captured.
    CHECK_FALSE(info.hasDeviceType(upnp::kMediaRendererDevicePrefix));
    CHECK_FALSE(info.findService(upnp::kAVTransportServicePrefix));
    CHECK(info.findService(upnp::kContentDirectoryServicePrefix));
}

TEST_CASE("device info of the mock renderer has all three AV services",
          "[parser][device][renderer]") {
    auto info = DeviceDescriptionParser::parseDeviceInfo(
        readFixture("device_descriptions/mock_renderer_description.xml"));

    CHECK(info.friendlyName == "Mock UPnP Renderer");
    CHECK(info.hasDeviceType(upnp::kMediaRendererDevicePrefix));
    auto avt = info.findService(upnp::kAVTransportServicePrefix);
    REQUIRE(avt);
    CHECK(avt->controlUrl == "/ctl/AVTransport");
    CHECK(avt->serviceType == "urn:schemas-upnp-org:service:AVTransport:1");
    CHECK(info.findService(upnp::kRenderingControlServicePrefix));
    CHECK(info.findService(upnp::kConnectionManagerServicePrefix));
}

TEST_CASE("device info walks embedded devices and prefers the owning device",
          "[parser][device][renderer]") {
    auto info = DeviceDescriptionParser::parseDeviceInfo(
        readFixture("device_descriptions/combo_server_renderer.xml"));

    CHECK(info.urlBase == "http://192.168.1.60:5000/");
    REQUIRE(info.deviceTypes.size() == 2);
    CHECK(info.deviceTypes[1] == "urn:schemas-upnp-org:device:MediaRenderer:1");
    // The service with an empty controlURL is skipped.
    CHECK(info.services.size() == 5);

    auto avt = info.findService(upnp::kAVTransportServicePrefix);
    REQUIRE(avt);
    CHECK(avt->deviceUdn == "uuid:aaaaaaaa-0000-0000-0000-000000000002");

    // Plain lookup finds the root server's ConnectionManager first...
    CHECK(info.findService(upnp::kConnectionManagerServicePrefix)->controlUrl == "server/cm");
    // ...the device-scoped lookup finds the renderer's own.
    CHECK(info.findService(upnp::kConnectionManagerServicePrefix, avt->deviceUdn)->controlUrl ==
          "renderer/cm");
    // Falls back to any device when the scoped device lacks the service.
    CHECK(info.findService(upnp::kContentDirectoryServicePrefix, avt->deviceUdn)->controlUrl ==
          "server/cd");
}

TEST_CASE("device info rejects malformed or deviceless documents", "[parser][device]") {
    CHECK_THROWS_AS(DeviceDescriptionParser::parseDeviceInfo("<root><unclosed>"),
                    upnp::XmlParseException);
    CHECK_THROWS_AS(DeviceDescriptionParser::parseDeviceInfo(
                        R"(<root xmlns="urn:schemas-upnp-org:device-1-0"/>)"),
                    upnp::XmlParseException);
}
