#include <catch2/catch_test_macros.hpp>

#include "upnp/DidlLiteParser.hpp"
#include "upnp/DidlLiteWriter.hpp"

TEST_CASE("written item metadata round-trips through the parser",
          "[parser][didl][renderer]") {
    upnp::UpnpObject item;
    item.type = upnp::UpnpObjectType::AudioItem;
    item.id = "0/0/58/0I";
    item.parentId = "0/0/58";
    item.title = "三曲目 & <テスト>";
    item.artists = {{"Track Artist", std::nullopt}, {"Album Artist", "AlbumArtist"}};
    item.album = "Album";
    item.genre = "Genre";
    item.date = "2024-05-06";
    item.originalTrackNumber = "7";
    item.albumArtUri = "http://h/art.png?x=1&y=2";

    upnp::UpnpResource resource;
    resource.url = "http://h/media/t.flac?x=1&y=2";
    resource.protocolInfo = "http-get:*:audio/flac:*";
    resource.mimeType = "audio/flac";
    resource.duration = "0:03:30.000";
    resource.size = 123456;
    resource.sampleFrequency = 44100;

    std::string xml = upnp::DidlLiteWriter::writeItem(item, resource);
    CHECK(xml.rfind("<DIDL-Lite", 0) == 0);
    CHECK(xml.find("<?xml") == std::string::npos);
    CHECK(xml.find("object.item.audioItem.musicTrack") != std::string::npos);

    auto objects = upnp::DidlLiteParser::parse(xml);
    REQUIRE(objects.size() == 1);
    const auto& parsed = objects[0];
    CHECK(parsed.type == upnp::UpnpObjectType::AudioItem);
    CHECK(parsed.id == item.id);
    CHECK(parsed.parentId == item.parentId);
    CHECK(parsed.title == item.title);
    CHECK(parsed.albumArtist == "Album Artist");
    CHECK(parsed.album == "Album");
    CHECK(parsed.originalTrackNumber == "7");
    CHECK(parsed.albumArtUri == item.albumArtUri);
    REQUIRE(parsed.resources.size() == 1);
    CHECK(parsed.resources[0].url == resource.url);
    CHECK(parsed.resources[0].protocolInfo == resource.protocolInfo);
    CHECK(parsed.resources[0].duration == "0:03:30.000");
    CHECK(parsed.resources[0].size == 123456u);
    CHECK(parsed.resources[0].sampleFrequency == 44100u);
}

TEST_CASE("item without a title falls back to the resource url", "[parser][didl][renderer]") {
    upnp::UpnpObject item;
    upnp::UpnpResource resource;
    resource.url = "http://h/x.mp3";
    resource.protocolInfo = "http-get:*:audio/mpeg:*";

    auto objects = upnp::DidlLiteParser::parse(upnp::DidlLiteWriter::writeItem(item, resource));
    REQUIRE(objects.size() == 1);
    CHECK(objects[0].title == "http://h/x.mp3");
    CHECK(objects[0].id == "0");
}
