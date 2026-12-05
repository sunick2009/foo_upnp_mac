#include <catch2/catch_test_macros.hpp>

#include "upnp/ScpdParser.hpp"
#include "upnp/UpnpError.hpp"

TEST_CASE("parses SCPD actions with argument directions", "[parser][scpd][renderer]") {
    auto actions = upnp::ScpdParser::parseActions(R"(<?xml version="1.0"?>
<scpd xmlns="urn:schemas-upnp-org:service-1-0">
  <actionList>
    <action><name>Seek</name><argumentList>
      <argument><name>InstanceID</name><direction>in</direction></argument>
      <argument><name>Unit</name><direction>in</direction></argument>
      <argument><name>Target</name><direction>in</direction></argument>
    </argumentList></action>
    <action><name>GetVolume</name><argumentList>
      <argument><name>InstanceID</name><direction>in</direction></argument>
      <argument><name>CurrentVolume</name><direction>out</direction></argument>
    </argumentList></action>
    <action><name>Restart</name><argumentList/></action>
    <action><name></name></action>
  </actionList>
</scpd>)");
    REQUIRE(actions.size() == 3);
    CHECK(actions[0].name == "Seek");
    CHECK(actions[0].inArguments == std::vector<std::string>{"InstanceID", "Unit", "Target"});
    CHECK(actions[1].outArguments == std::vector<std::string>{"CurrentVolume"});
    CHECK(actions[2].name == "Restart");
    CHECK(actions[2].inArguments.empty());
}

TEST_CASE("SCPD without actionList yields no actions; bad XML throws",
          "[parser][scpd][renderer]") {
    CHECK(upnp::ScpdParser::parseActions("<scpd/>").empty());
    CHECK_THROWS_AS(upnp::ScpdParser::parseActions("<root/>"), upnp::XmlParseException);
    CHECK_THROWS_AS(upnp::ScpdParser::parseActions("<scpd>"), upnp::XmlParseException);
}
