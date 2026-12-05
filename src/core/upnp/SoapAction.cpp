#include "upnp/SoapAction.hpp"

#include <sstream>

#include <pugixml.hpp>

#include "upnp/SoapXml.hpp"
#include "upnp/UpnpError.hpp"

namespace upnp {

SoapRequest SoapActionRequestBuilder::build(const std::string& serviceType,
                                            const std::string& action,
                                            const SoapArguments& arguments) {
    pugi::xml_document doc;

    auto envelope = doc.append_child("s:Envelope");
    envelope.append_attribute("xmlns:s") = "http://schemas.xmlsoap.org/soap/envelope/";
    envelope.append_attribute("s:encodingStyle") = "http://schemas.xmlsoap.org/soap/encoding/";

    auto body = envelope.append_child("s:Body");
    auto actionNode = body.append_child(("u:" + action).c_str());
    actionNode.append_attribute("xmlns:u") = serviceType.c_str();
    for (const auto& [name, value] : arguments) {
        actionNode.append_child(name.c_str()).text().set(value.c_str());
    }

    std::ostringstream out;
    out << R"(<?xml version="1.0" encoding="utf-8"?>)" << "\n";
    // The declaration is written above; without format_no_declaration
    // pugixml would emit a second one and strict parsers reject the body.
    doc.save(out, "", pugi::format_raw | pugi::format_no_declaration);

    SoapRequest req;
    req.body = out.str();
    req.soapAction = "\"" + serviceType + "#" + action + "\"";
    req.contentType = "text/xml; charset=\"utf-8\"";
    return req;
}

SoapValues SoapActionResponseParser::parse(const std::string& soapXml,
                                           const std::string& action) {
    pugi::xml_document doc;
    pugi::xml_parse_result result = doc.load_string(soapXml.c_str());
    if (!result) {
        throw XmlParseException(
            std::string("SOAP response is not valid XML: ") + result.description());
    }

    throwIfSoapFault(doc);

    std::string responseName = action + "Response";
    auto response = findByLocalName(doc, responseName.c_str());
    if (!response) {
        throw XmlParseException("SOAP body contains neither " + responseName + " nor Fault");
    }

    SoapValues values;
    for (auto child : response.children()) {
        if (child.type() != pugi::node_element) continue;
        std::string name = child.name();
        auto colon = name.find(':');
        if (colon != std::string::npos) name = name.substr(colon + 1);
        values[name] = child.child_value();
    }
    return values;
}

SoapActionClient::SoapActionClient(HttpClient& http, std::string controlUrl,
                                   std::string serviceType)
    : http_(http), controlUrl_(std::move(controlUrl)), serviceType_(std::move(serviceType)) {}

SoapValues SoapActionClient::invoke(const std::string& action, const SoapArguments& arguments) {
    SoapRequest request = SoapActionRequestBuilder::build(serviceType_, action, arguments);
    auto httpResponse = http_.post(controlUrl_, request.body, request.contentType,
                                   {{"SOAPAction", request.soapAction}});

    // Same policy as ContentDirectoryClient::browse: a fault in an HTTP
    // 500 body beats a generic HTTP error; a non-SOAP body on a non-200
    // status is an HttpException.
    try {
        return SoapActionResponseParser::parse(httpResponse.body, action);
    } catch (const XmlParseException&) {
        if (httpResponse.statusCode != 200) {
            throw HttpException(action + " request to " + controlUrl_ + " returned HTTP " +
                                    std::to_string(httpResponse.statusCode),
                                httpResponse.statusCode);
        }
        throw;
    }
}

} // namespace upnp
