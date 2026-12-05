#include "upnp/SoapXml.hpp"

#include <cstdlib>
#include <string>

#include "upnp/UpnpError.hpp"

namespace upnp {

pugi::xml_node findByLocalName(const pugi::xml_node& scope, const char* localName) {
    std::string expr = std::string(".//*[local-name()='") + localName + "']";
    return scope.select_node(expr.c_str()).node();
}

void throwIfSoapFault(const pugi::xml_node& doc) {
    auto fault = findByLocalName(doc, "Fault");
    if (!fault) return;

    auto errorCode = findByLocalName(fault, "errorCode");
    auto errorDesc = findByLocalName(fault, "errorDescription");
    std::string description = errorDesc ? errorDesc.child_value() : "";
    if (description.empty()) {
        auto faultString = findByLocalName(fault, "faultstring");
        description = faultString ? faultString.child_value() : "unknown SOAP fault";
    }
    const char* code = errorCode.child_value();
    int faultCode = (code && *code) ? static_cast<int>(std::strtol(code, nullptr, 10)) : 0;
    throw SoapFaultException(faultCode, description);
}

} // namespace upnp
