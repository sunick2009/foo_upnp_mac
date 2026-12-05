#include <catch2/catch_test_macros.hpp>

#include "upnp/ConnectionManagerClient.hpp"
#include "upnp/ResourceSelector.hpp"

using upnp::protocolInfoMatches;
using upnp::splitProtocolInfoList;

namespace {
upnp::UpnpResource res(const std::string& mime, const std::string& url,
                       const std::string& protocol = "http-get") {
    upnp::UpnpResource r;
    r.url = url;
    r.mimeType = mime;
    r.protocolInfo = protocol + ":*:" + mime + ":*";
    return r;
}
} // namespace

TEST_CASE("splits protocolInfo lists with escaped commas", "[parser][protocolinfo][renderer]") {
    auto list = splitProtocolInfoList(
        "http-get:*:audio/flac:*, http-get:*:audio/L16:DLNA.ORG_FLAGS=01\\,02,,");
    REQUIRE(list.size() == 2);
    CHECK(list[0] == "http-get:*:audio/flac:*");
    CHECK(list[1] == "http-get:*:audio/L16:DLNA.ORG_FLAGS=01,02");
    CHECK(splitProtocolInfoList("").empty());
}

TEST_CASE("matches resources against sink entries", "[parser][protocolinfo][renderer]") {
    CHECK(protocolInfoMatches("http-get:*:audio/flac:*", "http-get:*:audio/flac:*"));
    CHECK(protocolInfoMatches("http-get:*:audio/FLAC:DLNA.ORG_PN=X", "http-get:*:audio/flac:*"));
    // MIME parameters are ignored (foo_upnp sends audio/L16;rate=...).
    CHECK(protocolInfoMatches("http-get:*:audio/L16;rate=44100;channels=2:*",
                              "http-get:*:audio/L16:DLNA.ORG_PN=LPCM"));
    CHECK(protocolInfoMatches("http-get:*:audio/mpeg:*", "http-get:*:*:*"));
    CHECK(protocolInfoMatches("http-get:*:audio/mpeg:*", "*:*:*:*"));
    CHECK_FALSE(protocolInfoMatches("http-get:*:audio/mpeg:*", "http-get:*:audio/flac:*"));
    CHECK_FALSE(protocolInfoMatches("rtsp-rtp-udp:*:audio/flac:*", "http-get:*:audio/flac:*"));
}

TEST_CASE("selects the best resource the renderer accepts", "[parser][selector][renderer]") {
    std::vector<upnp::UpnpResource> resources = {
        res("audio/flac", "http://h/a.flac"),
        res("audio/mpeg", "http://h/a.mp3"),
    };

    SECTION("sink without flac picks mp3 although flac ranks higher") {
        auto chosen = upnp::selectBestResourceForSink(resources, {"http-get:*:audio/mpeg:*"});
        REQUIRE(chosen);
        CHECK(chosen->url == "http://h/a.mp3");
    }
    SECTION("sink accepting both keeps the priority order") {
        auto chosen = upnp::selectBestResourceForSink(
            resources, {"http-get:*:audio/mpeg:*", "http-get:*:audio/flac:*"});
        REQUIRE(chosen);
        CHECK(chosen->url == "http://h/a.flac");
    }
    SECTION("empty sink falls back to the plain selector") {
        auto chosen = upnp::selectBestResourceForSink(resources, {});
        REQUIRE(chosen);
        CHECK(chosen->url == "http://h/a.flac");
    }
    SECTION("nothing accepted yields nullopt") {
        CHECK_FALSE(upnp::selectBestResourceForSink(resources, {"http-get:*:audio/ogg:*"}));
    }
}
