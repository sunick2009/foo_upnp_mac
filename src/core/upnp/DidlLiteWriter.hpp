#pragma once

#include <string>

#include "upnp/UpnpObject.hpp"

namespace upnp {

// Serializes one item as a DIDL-Lite document for AVTransport
// CurrentURIMetaData / NextURIMetaData (ADR-018). Some renderers refuse
// to play without metadata or decide playability from the <res>
// protocolInfo, so the chosen resource is always included.
//
// Writes id, parentID, restricted="1", dc:title, upnp:class (audio items
// as object.item.audioItem.musicTrack), artists (with role), album,
// genre, dc:creator, dc:date, originalTrackNumber, albumArtURI and one
// <res> with its protocolInfo and known attributes. Values are
// XML-escaped by the serializer.
class DidlLiteWriter {
public:
    static std::string writeItem(const UpnpObject& item, const UpnpResource& resource);
};

} // namespace upnp
