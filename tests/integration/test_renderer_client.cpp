#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "TestHelpers.hpp"
#include "upnp/RendererClient.hpp"
#include "upnp/UpnpError.hpp"

namespace {

// Transport that serves one description and answers SOAP calls from a
// queue, recording every request for assertions.
class ScriptedHttpClient : public upnp::HttpClient {
public:
    struct Post {
        std::string url;
        std::string body;
        std::string soapAction;
    };

    Response description;
    std::vector<Response> replies; // consumed in order; default 200 empty-ok
    std::vector<Post> posts;

    Response get(const std::string&) override { return description; }

    Response post(const std::string& url, const std::string& body, const std::string&,
                  const std::map<std::string, std::string>& headers) override {
        auto it = headers.find("SOAPAction");
        posts.push_back({url, body, it == headers.end() ? "" : it->second});
        if (replies.empty()) return ok(actionOf(posts.back().soapAction));
        Response r = replies.front();
        replies.erase(replies.begin());
        return r;
    }

    static std::string actionOf(const std::string& soapAction) {
        auto hash = soapAction.find('#');
        return soapAction.substr(hash + 1, soapAction.size() - hash - 2);
    }

    static Response ok(const std::string& action, const std::string& inner = "",
                       const std::string& service = "AVTransport") {
        Response r;
        r.statusCode = 200;
        r.body = "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"
                 "<u:" + action + "Response xmlns:u=\"urn:schemas-upnp-org:service:" + service +
                 ":1\">" + inner + "</u:" + action + "Response></s:Body></s:Envelope>";
        return r;
    }
};

constexpr const char* kMockUrl = "http://127.0.0.1:18400/description.xml";

ScriptedHttpClient mockRenderer() {
    ScriptedHttpClient http;
    http.description.statusCode = 200;
    http.description.body = readFixture("device_descriptions/mock_renderer_description.xml");
    return http;
}

} // namespace

TEST_CASE("renderer client resolves all three service control urls",
          "[integration][renderer]") {
    auto http = mockRenderer();
    auto renderer = upnp::RendererClient::connect(http, kMockUrl);

    CHECK(renderer.device().friendlyName == "Mock UPnP Renderer");
    CHECK(renderer.avTransport().controlUrl() == "http://127.0.0.1:18400/ctl/AVTransport");
    REQUIRE(renderer.renderingControl());
    CHECK(renderer.renderingControl()->controlUrl() ==
          "http://127.0.0.1:18400/ctl/RenderingControl");
    CHECK(renderer.connectionManager());
}

TEST_CASE("renderer client uses the embedded renderer's services with URLBase",
          "[integration][renderer]") {
    ScriptedHttpClient http;
    http.description.statusCode = 200;
    http.description.body = readFixture("device_descriptions/combo_server_renderer.xml");
    auto renderer = upnp::RendererClient::connect(http, "http://192.168.1.60:5000/desc.xml");

    CHECK(renderer.avTransport().controlUrl() == "http://192.168.1.60:5000/renderer/avt");
    REQUIRE(renderer.connectionManager());
    http.replies.push_back(ScriptedHttpClient::ok(
        "GetProtocolInfo", "<Source></Source><Sink>http-get:*:audio/flac:*</Sink>",
        "ConnectionManager"));
    renderer.connectionManager()->getProtocolInfo();
    CHECK(http.posts.back().url == "http://192.168.1.60:5000/renderer/cm");
}

TEST_CASE("a MediaServer without AVTransport is rejected", "[integration][renderer]") {
    ScriptedHttpClient http;
    http.description.statusCode = 200;
    http.description.body =
        readFixture("device_descriptions/foo_upnp_0.99.49_DeviceDescription.xml");
    CHECK_THROWS_AS(upnp::RendererClient::connect(http, "http://10.0.0.1:2333/d.xml"),
                    upnp::ServiceNotFoundException);

    http.description.statusCode = 404;
    CHECK_THROWS_AS(upnp::RendererClient::connect(http, "http://10.0.0.1:2333/d.xml"),
                    upnp::HttpException);
}

TEST_CASE("transport actions send InstanceID first and the right arguments",
          "[integration][renderer]") {
    auto http = mockRenderer();
    auto renderer = upnp::RendererClient::connect(http, kMockUrl);
    auto& avt = renderer.avTransport();

    avt.setAVTransportUri("http://h/t.flac", "<DIDL-Lite/>");
    const auto& set = http.posts.back();
    CHECK(set.soapAction == "\"urn:schemas-upnp-org:service:AVTransport:1#SetAVTransportURI\"");
    CHECK(set.body.find("<InstanceID>0</InstanceID><CurrentURI>http://h/t.flac</CurrentURI>"
                        "<CurrentURIMetaData>&lt;DIDL-Lite/&gt;</CurrentURIMetaData>") !=
          std::string::npos);

    avt.play();
    CHECK(http.posts.back().body.find("<Speed>1</Speed>") != std::string::npos);

    avt.seek(upnp::SeekUnit::RelTime, 65.4);
    CHECK(http.posts.back().body.find("<Unit>REL_TIME</Unit><Target>0:01:05</Target>") !=
          std::string::npos);

    avt.setNextAVTransportUri("http://h/n.flac", "");
    CHECK(http.posts.back().body.find("<NextURI>http://h/n.flac</NextURI>") != std::string::npos);

    for (auto call : {&upnp::AVTransportClient::pause, &upnp::AVTransportClient::stop,
                      &upnp::AVTransportClient::next, &upnp::AVTransportClient::previous}) {
        (avt.*call)();
    }
    CHECK(ScriptedHttpClient::actionOf(http.posts.back().soapAction) == "Previous");
}

TEST_CASE("transport queries parse state, position and actions", "[integration][renderer]") {
    auto http = mockRenderer();
    auto renderer = upnp::RendererClient::connect(http, kMockUrl);
    auto& avt = renderer.avTransport();

    http.replies.push_back(ScriptedHttpClient::ok(
        "GetTransportInfo", "<CurrentTransportState>PLAYING</CurrentTransportState>"
                            "<CurrentTransportStatus>OK</CurrentTransportStatus>"
                            "<CurrentSpeed>1</CurrentSpeed>"));
    auto info = avt.getTransportInfo();
    CHECK(info.state == upnp::TransportState::Playing);
    CHECK(info.status == "OK");

    upnp::HttpClient::Response position;
    position.statusCode = 200;
    position.body = readFixture("soap_responses/avt_get_position_info.xml");
    http.replies.push_back(position);
    auto pos = avt.getPositionInfo();
    CHECK(pos.track == 1);
    CHECK(pos.trackDuration == 210.5);
    CHECK(pos.relTime == 65);
    CHECK(pos.trackUri == "http://192.168.1.10:8200/media/t1.flac?a=1&b=2");

    http.replies.push_back(ScriptedHttpClient::ok(
        "GetCurrentTransportActions", "<Actions>Play, Stop,Seek</Actions>"));
    CHECK(avt.getCurrentTransportActions() == std::vector<std::string>{"Play", "Stop", "Seek"});

    http.replies.push_back(ScriptedHttpClient::ok(
        "GetTransportInfo", "<CurrentTransportState>X_VENDOR_BUFFERING</CurrentTransportState>"));
    auto vendor = avt.getTransportInfo();
    CHECK(vendor.state == upnp::TransportState::Unknown);
    CHECK(vendor.rawState == "X_VENDOR_BUFFERING");
}

TEST_CASE("faults and non-SOAP errors surface as typed exceptions", "[integration][renderer]") {
    auto http = mockRenderer();
    auto renderer = upnp::RendererClient::connect(http, kMockUrl);

    upnp::HttpClient::Response fault;
    fault.statusCode = 500;
    fault.body = readFixture("soap_responses/soap_fault.xml");
    http.replies.push_back(fault);
    try {
        renderer.avTransport().play();
        FAIL("expected SoapFaultException");
    } catch (const upnp::SoapFaultException& e) {
        CHECK(e.faultCode == 701);
    }

    upnp::HttpClient::Response html;
    html.statusCode = 503;
    html.body = "<html><body>busy</body></html>";
    http.replies.push_back(html);
    try {
        renderer.avTransport().stop();
        FAIL("expected HttpException");
    } catch (const upnp::HttpException& e) {
        CHECK(e.statusCode == 503);
    }
}

TEST_CASE("rendering control and connection manager calls", "[integration][renderer]") {
    auto http = mockRenderer();
    auto renderer = upnp::RendererClient::connect(http, kMockUrl);
    auto* rc = renderer.renderingControl();
    REQUIRE(rc);

    rc->setVolume(33);
    CHECK(http.posts.back().body.find(
              "<InstanceID>0</InstanceID><Channel>Master</Channel>"
              "<DesiredVolume>33</DesiredVolume>") != std::string::npos);
    rc->setMute(true);
    CHECK(http.posts.back().body.find("<DesiredMute>1</DesiredMute>") != std::string::npos);

    http.replies.push_back(ScriptedHttpClient::ok("GetVolume", "<CurrentVolume>42</CurrentVolume>",
                                                  "RenderingControl"));
    CHECK(rc->getVolume() == 42);
    http.replies.push_back(ScriptedHttpClient::ok("GetMute", "<CurrentMute>0</CurrentMute>",
                                                  "RenderingControl"));
    CHECK_FALSE(rc->getMute());

    upnp::HttpClient::Response protocol;
    protocol.statusCode = 200;
    protocol.body = readFixture("soap_responses/cm_get_protocol_info.xml");
    http.replies.push_back(protocol);
    auto lists = renderer.connectionManager()->getProtocolInfo();
    CHECK(lists.source.empty());
    REQUIRE(lists.sink.size() == 3);
    CHECK(lists.sink[2] == "http-get:*:audio/L16:DLNA.ORG_PN=LPCM;DLNA.ORG_FLAGS=01,02");
}
