#include <catch2/catch_test_macros.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <thread>

#include "ssdp/SsdpDiscovery.hpp"

TEST_CASE("builds an M-SEARCH request", "[ssdp]") {
    auto request = upnp::buildMSearchRequest(upnp::kSsdpMediaRenderer, 2);
    CHECK(request ==
          "M-SEARCH * HTTP/1.1\r\n"
          "HOST: 239.255.255.250:1900\r\n"
          "MAN: \"ssdp:discover\"\r\n"
          "MX: 2\r\n"
          "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n"
          "\r\n");
}

TEST_CASE("parses a real foo_upnp SSDP response", "[ssdp]") {
    // Captured verbatim from foo_upnp 0.99.49 on a zh-CN Windows
    // (2026-12-05). Quirk: the SERVER header name is localized to
    // "服务器", so the server field stays empty.
    auto response = upnp::parseSsdpResponse(
        "HTTP/1.1 200 OK\r\n"
        "Location: http://10.102.0.10:2333/DeviceDescription.xml\r\n"
        "Cache-Control: max-age=1800\r\n"
        "服务器: UPnP/1.0 DLNADOC/1.50 Platinum/1.0.4.2-bb\r\n"
        "EXT: \r\n"
        "USN: uuid:2c70f272-fc91-4c7f-419a-2d7b6858b559::upnp:rootdevice\r\n"
        "ST: upnp:rootdevice\r\n"
        "Date: Sat, 05 Dec 2026 08:05:37 GMT\r\n"
        "\r\n");
    REQUIRE(response);
    CHECK(response->location == "http://10.102.0.10:2333/DeviceDescription.xml");
    CHECK(response->st == "upnp:rootdevice");
    CHECK(response->usn == "uuid:2c70f272-fc91-4c7f-419a-2d7b6858b559::upnp:rootdevice");
    CHECK(response->server.empty());
}

TEST_CASE("parses SSDP headers case-insensitively", "[ssdp]") {
    auto response = upnp::parseSsdpResponse(
        "HTTP/1.1 200 OK\r\nlocation: http://h/d.xml\r\nst: x\r\nusn: u\r\n"
        "SERVER: Linux UPnP/1.0 test\r\n\r\n");
    REQUIRE(response);
    CHECK(response->location == "http://h/d.xml");
    CHECK(response->server == "Linux UPnP/1.0 test");
}

TEST_CASE("ignores non-response datagrams", "[ssdp]") {
    CHECK_FALSE(upnp::parseSsdpResponse("NOTIFY * HTTP/1.1\r\nLOCATION: http://x/\r\n\r\n"));
    CHECK_FALSE(upnp::parseSsdpResponse(upnp::buildMSearchRequest("ssdp:all", 1)));
    CHECK_FALSE(upnp::parseSsdpResponse("HTTP/1.1 200 OK\r\nST: x\r\n\r\n"));
    CHECK_FALSE(upnp::parseSsdpResponse(""));
}

TEST_CASE("search collects and deduplicates responses over loopback", "[ssdp]") {
    // A fake device on 127.0.0.1 answers each M-SEARCH twice (one
    // duplicate USN) plus once with a second USN, then a junk datagram.
    int device = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    REQUIRE(device >= 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    REQUIRE(::bind(device, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
    socklen_t len = sizeof addr;
    REQUIRE(::getsockname(device, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    uint16_t port = ntohs(addr.sin_port);

    std::atomic<bool> sawSearchTarget{false};
    std::thread responder([&] {
        char buffer[2048];
        sockaddr_in from{};
        socklen_t fromLen = sizeof from;
        auto n = ::recvfrom(device, buffer, sizeof buffer, 0,
                            reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) return;
        std::string request(buffer, static_cast<size_t>(n));
        sawSearchTarget = request.find("ST: urn:schemas-upnp-org:device:MediaRenderer:1") !=
                          std::string::npos;
        auto reply = [&](const std::string& usn) {
            std::string datagram = "HTTP/1.1 200 OK\r\nLOCATION: http://127.0.0.1:18400/"
                                   "description.xml\r\nST: urn:schemas-upnp-org:device:"
                                   "MediaRenderer:1\r\nUSN: " + usn + "\r\n\r\n";
            ::sendto(device, datagram.data(), datagram.size(), 0,
                     reinterpret_cast<sockaddr*>(&from), fromLen);
        };
        reply("uuid:mock::urn:schemas-upnp-org:device:MediaRenderer:1");
        reply("uuid:mock::urn:schemas-upnp-org:device:MediaRenderer:1");
        reply("uuid:other::urn:schemas-upnp-org:device:MediaRenderer:1");
        std::string junk = "garbage";
        ::sendto(device, junk.data(), junk.size(), 0, reinterpret_cast<sockaddr*>(&from),
                 fromLen);
    });

    upnp::SsdpDiscovery::Options options;
    options.timeoutMs = 500;
    options.sendCount = 1;
    options.targetAddress = "127.0.0.1";
    options.targetPort = port;
    auto responses = upnp::SsdpDiscovery(options).search(upnp::kSsdpMediaRenderer);

    responder.join();
    ::close(device);

    CHECK(sawSearchTarget);
    REQUIRE(responses.size() == 2);
    CHECK(responses[0].usn == "uuid:mock::urn:schemas-upnp-org:device:MediaRenderer:1");
    CHECK(responses[0].location == "http://127.0.0.1:18400/description.xml");
    CHECK(responses[0].fromAddress == "127.0.0.1");
    CHECK(responses[1].usn == "uuid:other::urn:schemas-upnp-org:device:MediaRenderer:1");
}

TEST_CASE("search with nobody answering returns empty after the timeout", "[ssdp]") {
    upnp::SsdpDiscovery::Options options;
    options.timeoutMs = 200;
    options.sendCount = 1;
    options.targetAddress = "127.0.0.1";
    options.targetPort = 9; // discard port; nothing replies
    CHECK(upnp::SsdpDiscovery(options).search(upnp::kSsdpAll).empty());
}

TEST_CASE("search rejects a non-IPv4 target", "[ssdp]") {
    upnp::SsdpDiscovery::Options options;
    options.targetAddress = "not-an-ip";
    CHECK_THROWS(upnp::SsdpDiscovery(options).search(upnp::kSsdpAll));
}
