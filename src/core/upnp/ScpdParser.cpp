#include "upnp/ScpdParser.hpp"

#include <pugixml.hpp>

#include "upnp/UpnpError.hpp"

namespace upnp {

std::vector<ScpdAction> ScpdParser::parseActions(const std::string& xml) {
    pugi::xml_document doc;
    pugi::xml_parse_result result = doc.load_string(xml.c_str());
    if (!result) {
        throw XmlParseException(std::string("SCPD is not valid XML: ") + result.description());
    }
    auto scpd = doc.child("scpd");
    if (!scpd) throw XmlParseException("SCPD has no <scpd> root element");

    std::vector<ScpdAction> actions;
    for (auto action : scpd.child("actionList").children("action")) {
        ScpdAction a;
        a.name = action.child("name").child_value();
        if (a.name.empty()) continue;
        for (auto argument : action.child("argumentList").children("argument")) {
            std::string name = argument.child("name").child_value();
            std::string direction = argument.child("direction").child_value();
            (direction == "out" ? a.outArguments : a.inArguments).push_back(name);
        }
        actions.push_back(std::move(a));
    }
    return actions;
}

} // namespace upnp
