#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "upnp/UpnpTime.hpp"

using Catch::Approx;
using upnp::formatUpnpTime;
using upnp::parseUpnpTime;

TEST_CASE("parses UPnP time values", "[parser][time][renderer]") {
    CHECK(*parseUpnpTime("0:00:00") == 0);
    CHECK(*parseUpnpTime("0:03:30") == 210);
    CHECK(*parseUpnpTime("1:02:03.500") == Approx(3723.5));
    CHECK(*parseUpnpTime("00:01:05") == 65);
    CHECK(*parseUpnpTime("123:00:00") == 442800);
    CHECK(*parseUpnpTime("0:00:01.1/4") == Approx(1.25));
    CHECK(*parseUpnpTime("-0:00:10") == -10);
    CHECK(*parseUpnpTime(" 0:00:05 ") == 5);
}

TEST_CASE("rejects non-time values", "[parser][time][renderer]") {
    CHECK_FALSE(parseUpnpTime(""));
    CHECK_FALSE(parseUpnpTime("NOT_IMPLEMENTED"));
    CHECK_FALSE(parseUpnpTime("3:30"));
    CHECK_FALSE(parseUpnpTime("0:60:00"));
    CHECK_FALSE(parseUpnpTime("abc"));
}

TEST_CASE("formats UPnP time values", "[parser][time][renderer]") {
    CHECK(formatUpnpTime(0) == "0:00:00");
    CHECK(formatUpnpTime(65.9) == "0:01:05");
    CHECK(formatUpnpTime(3723) == "1:02:03");
    CHECK(formatUpnpTime(-4) == "0:00:00");
}
