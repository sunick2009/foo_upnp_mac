#include <catch2/catch_test_macros.hpp>

#include <pugixml.hpp>

#include "TestHelpers.hpp"
#include "upnp/SoapAction.hpp"
#include "upnp/UpnpError.hpp"

using upnp::SoapActionRequestBuilder;
using upnp::SoapActionResponseParser;

namespace {
constexpr const char* kAvt = "urn:schemas-upnp-org:service:AVTransport:1";
}

TEST_CASE("action request keeps argument order and escapes values", "[parser][soap][renderer]") {
    auto req = SoapActionRequestBuilder::build(
        kAvt, "SetAVTransportURI",
        {{"InstanceID", "0"},
         {"CurrentURI", "http://h/a?x=1&y=2"},
         {"CurrentURIMetaData", "<DIDL-Lite><item/></DIDL-Lite>"}});

    CHECK(req.soapAction == "\"urn:schemas-upnp-org:service:AVTransport:1#SetAVTransportURI\"");
    CHECK(req.contentType == "text/xml; charset=\"utf-8\"");
    CHECK(req.body.find("<u:SetAVTransportURI xmlns:u=\"" + std::string(kAvt) + "\">") !=
          std::string::npos);
    CHECK(req.body.find("http://h/a?x=1&amp;y=2") != std::string::npos);
    CHECK(req.body.find("&lt;DIDL-Lite&gt;&lt;item/&gt;&lt;/DIDL-Lite&gt;") != std::string::npos);
    auto instance = req.body.find("<InstanceID>");
    auto uri = req.body.find("<CurrentURI>");
    auto meta = req.body.find("<CurrentURIMetaData>");
    CHECK(instance < uri);
    CHECK(uri < meta);
}

TEST_CASE("action request with no arguments has an empty action element",
          "[parser][soap][renderer]") {
    auto req = SoapActionRequestBuilder::build(
        "urn:schemas-upnp-org:service:ConnectionManager:1", "GetProtocolInfo", {});
    CHECK(req.body.find("<u:GetProtocolInfo") != std::string::npos);
}

TEST_CASE("action response values are unescaped", "[parser][soap][renderer]") {
    auto values = SoapActionResponseParser::parse(
        readFixture("soap_responses/avt_get_position_info.xml"), "GetPositionInfo");

    CHECK(values["Track"] == "1");
    CHECK(values["TrackURI"] == "http://192.168.1.10:8200/media/t1.flac?a=1&b=2");
    CHECK(values["TrackMetaData"].rfind("<DIDL-Lite", 0) == 0);
    CHECK(values["TrackMetaData"].find("第二首歌 &amp; more") != std::string::npos);
    CHECK(values["AbsTime"] == "NOT_IMPLEMENTED");
}

TEST_CASE("action response parser ignores namespace prefixes", "[parser][soap][renderer]") {
    auto values = SoapActionResponseParser::parse(
        readFixture("soap_responses/avt_get_transport_info_soapenv.xml"), "GetTransportInfo");
    CHECK(values["CurrentTransportState"] == "PAUSED_PLAYBACK");
}

TEST_CASE("action response fault and mismatch errors", "[parser][soap][renderer]") {
    try {
        SoapActionResponseParser::parse(readFixture("soap_responses/soap_fault.xml"), "Play");
        FAIL("expected SoapFaultException");
    } catch (const upnp::SoapFaultException& e) {
        CHECK(e.faultCode == 701);
    }
    CHECK_THROWS_AS(SoapActionResponseParser::parse(
                        readFixture("soap_responses/avt_get_position_info.xml"), "Play"),
                    upnp::XmlParseException);
    CHECK_THROWS_AS(SoapActionResponseParser::parse("not xml <", "Play"),
                    upnp::XmlParseException);
}

TEST_CASE("action request has exactly one XML declaration and parses",
          "[parser][soap][renderer]") {
    auto req = SoapActionRequestBuilder::build(kAvt, "Play", {{"InstanceID", "0"}, {"Speed", "1"}});
    CHECK(req.body.rfind("<?xml", 0) == 0);
    CHECK(req.body.find("<?xml", 1) == std::string::npos);
    pugi::xml_document doc;
    CHECK(doc.load_string(req.body.c_str()));
}
