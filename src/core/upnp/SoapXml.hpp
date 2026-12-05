#pragma once

#include <pugixml.hpp>

namespace upnp {

// Helpers shared by the SOAP response parsers (ADR-006). SOAP namespace
// prefixes vary between devices ("s", "SOAP-ENV", ...), so lookups
// match on local name only.

// First descendant of scope whose local name is localName, or null.
pugi::xml_node findByLocalName(const pugi::xml_node& scope, const char* localName);

// Throws SoapFaultException when doc contains a <Fault>, using the UPnP
// errorCode / errorDescription, falling back to faultstring.
void throwIfSoapFault(const pugi::xml_node& doc);

} // namespace upnp
