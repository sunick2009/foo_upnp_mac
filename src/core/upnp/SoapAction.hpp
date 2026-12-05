#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "http/HttpClient.hpp"
#include "upnp/SoapBrowseRequestBuilder.hpp" // SoapRequest

namespace upnp {

// In arguments of a SOAP action, in the order the SCPD declares them
// (some devices are strict about argument order).
using SoapArguments = std::vector<std::pair<std::string, std::string>>;

// Out arguments of a SOAP action response, by name. Values are
// unescaped text (embedded DIDL-Lite arrives as plain XML).
using SoapValues = std::map<std::string, std::string>;

// Builds the SOAP envelope for any UPnP action (ADR-018). Argument
// values are XML-escaped by the serializer.
class SoapActionRequestBuilder {
public:
    static SoapRequest build(const std::string& serviceType, const std::string& action,
                             const SoapArguments& arguments);
};

// Parses the response of any UPnP action (ADR-018).
//
// Throws SoapFaultException when the body contains a Fault,
// XmlParseException when the document is malformed or has no
// <actionResponse> element.
class SoapActionResponseParser {
public:
    static SoapValues parse(const std::string& soapXml, const std::string& action);
};

// Invokes actions on one service's control URL (ADR-018). Blocking, like
// every core client (ADR-008). The HttpClient must outlive this object.
class SoapActionClient {
public:
    SoapActionClient(HttpClient& http, std::string controlUrl, std::string serviceType);

    // Throws HttpException on transport failure or a non-SOAP error
    // response, SoapFaultException on a UPnP fault, XmlParseException
    // when a 200 response is not a valid action response.
    SoapValues invoke(const std::string& action, const SoapArguments& arguments = {});

    const std::string& controlUrl() const { return controlUrl_; }
    const std::string& serviceType() const { return serviceType_; }

private:
    HttpClient& http_;
    std::string controlUrl_;
    std::string serviceType_;
};

} // namespace upnp
