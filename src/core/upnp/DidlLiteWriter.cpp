#include "upnp/DidlLiteWriter.hpp"

#include <sstream>

#include <pugixml.hpp>

namespace upnp {

namespace {

void addText(pugi::xml_node parent, const char* name, const std::string& value) {
    if (!value.empty()) parent.append_child(name).text().set(value.c_str());
}

void addOptional(pugi::xml_node parent, const char* name,
                 const std::optional<std::string>& value) {
    if (value) addText(parent, name, *value);
}

template <typename T>
void addAttribute(pugi::xml_node node, const char* name, const std::optional<T>& value) {
    if (value) node.append_attribute(name) = std::to_string(*value).c_str();
}

} // namespace

std::string DidlLiteWriter::writeItem(const UpnpObject& item, const UpnpResource& resource) {
    pugi::xml_document doc;
    auto didl = doc.append_child("DIDL-Lite");
    didl.append_attribute("xmlns") = "urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/";
    didl.append_attribute("xmlns:dc") = "http://purl.org/dc/elements/1.1/";
    didl.append_attribute("xmlns:upnp") = "urn:schemas-upnp-org:metadata-1-0/upnp/";

    auto node = didl.append_child("item");
    node.append_attribute("id") = item.id.empty() ? "0" : item.id.c_str();
    node.append_attribute("parentID") = item.parentId.empty() ? "-1" : item.parentId.c_str();
    node.append_attribute("restricted") = "1";

    addText(node, "dc:title", item.title.empty() ? resource.url : item.title);
    addText(node, "upnp:class", item.type == UpnpObjectType::AudioItem
                                    ? "object.item.audioItem.musicTrack"
                                    : "object.item");

    if (!item.artists.empty()) {
        for (const auto& artist : item.artists) {
            auto a = node.append_child("upnp:artist");
            a.text().set(artist.name.c_str());
            if (artist.role) a.append_attribute("role") = artist.role->c_str();
        }
    } else {
        addOptional(node, "upnp:artist", item.artist);
    }
    addOptional(node, "dc:creator", item.creator);
    addOptional(node, "upnp:album", item.album);
    addOptional(node, "upnp:genre", item.genre);
    addOptional(node, "dc:date", item.date);
    addOptional(node, "upnp:originalTrackNumber", item.originalTrackNumber);
    addOptional(node, "upnp:albumArtURI", item.albumArtUri);

    auto res = node.append_child("res");
    res.append_attribute("protocolInfo") = resource.protocolInfo.c_str();
    if (!resource.duration.empty()) {
        res.append_attribute("duration") = resource.duration.c_str();
    }
    addAttribute(res, "size", resource.size);
    addAttribute(res, "bitrate", resource.bitrate);
    addAttribute(res, "bitsPerSample", resource.bitsPerSample);
    addAttribute(res, "sampleFrequency", resource.sampleFrequency);
    addAttribute(res, "nrAudioChannels", resource.nrAudioChannels);
    res.text().set(resource.url.c_str());

    std::ostringstream out;
    doc.save(out, "", pugi::format_raw | pugi::format_no_declaration);
    return out.str();
}

} // namespace upnp
