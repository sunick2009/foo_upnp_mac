#include "RendererCommands.hpp"

#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "CliJson.hpp"
#include "http/HttpClient.hpp"
#include "ssdp/SsdpDiscovery.hpp"
#include "upnp/ContentDirectoryClient.hpp"
#include "upnp/DidlLiteParser.hpp"
#include "upnp/DidlLiteWriter.hpp"
#include "upnp/RendererClient.hpp"
#include "upnp/ResourceSelector.hpp"
#include "upnp/ScpdParser.hpp"
#include "upnp/UpnpError.hpp"
#include "upnp/UpnpTime.hpp"
#include "upnp/UrlResolver.hpp"

namespace cli {

namespace {

constexpr int kExitOk = 0;
constexpr int kExitUpnpError = 1;
constexpr int kExitUsage = 2;

// --- argument parsing ----------------------------------------------------------

// "--name value" options and bare "--flag" switches after argv[first].
struct Args {
    std::map<std::string, std::string> values;
    std::set<std::string> flags;

    bool has(const std::string& name) const { return values.count(name) || flags.count(name); }
    std::string get(const std::string& name, const std::string& fallback = "") const {
        auto it = values.find(name);
        return it == values.end() ? fallback : it->second;
    }
};

std::optional<Args> parseArgs(int argc, char** argv, int first,
                              const std::set<std::string>& valueOptions,
                              const std::set<std::string>& flagOptions) {
    Args args;
    for (int i = first; i < argc; ++i) {
        std::string arg = argv[i];
        if (valueOptions.count(arg)) {
            if (i + 1 >= argc) {
                std::cerr << "Error: missing value for " << arg << "\n";
                return std::nullopt;
            }
            args.values[arg] = argv[++i];
        } else if (flagOptions.count(arg)) {
            args.flags.insert(arg);
        } else {
            std::cerr << "Error: unknown option: " << arg << "\n";
            return std::nullopt;
        }
    }
    return args;
}

bool parseLong(const std::string& text, long& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    out = std::strtol(text.c_str(), &end, 10);
    return end && *end == '\0';
}

upnp::HttpClient::Options httpOptions(const Args& args) {
    upnp::HttpClient::Options options;
    long seconds = 0;
    if (parseLong(args.get("--timeout"), seconds) && seconds > 0) {
        options.timeoutSeconds = seconds;
    }
    return options;
}

// Runs body and maps core exceptions to the CLI's error format and exit code.
int guarded(const std::function<void()>& body) {
    try {
        body();
        return kExitOk;
    } catch (const upnp::SoapFaultException& e) {
        std::cerr << "Error [SoapFault " << e.faultCode << "]: " << e.faultString << "\n";
    } catch (const upnp::HttpException& e) {
        if (e.statusCode > 0) {
            std::cerr << "Error [Http " << e.statusCode << "]: " << e.what() << "\n";
        } else {
            std::cerr << "Error [Network]: " << e.what() << "\n";
        }
    } catch (const upnp::UpnpException& e) {
        std::cerr << "Error: " << e.what() << "\n";
    } catch (const std::invalid_argument& e) {
        std::cerr << "Error: " << e.what() << "\n";
    }
    return kExitUpnpError;
}

std::string jsonList(const std::vector<std::string>& items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ", ";
        out += jsonString(items[i]);
    }
    return out + "]";
}

std::string jsonOptionalTime(const std::optional<double>& seconds) {
    return seconds ? jsonString(upnp::formatUpnpTime(*seconds)) : "null";
}

// Fetches a device description; throws HttpException on non-200.
std::string fetch(upnp::HttpClient& http, const std::string& url) {
    auto response = http.get(url);
    if (response.statusCode != 200) {
        throw upnp::HttpException("GET " + url + " returned HTTP " +
                                      std::to_string(response.statusCode),
                                  response.statusCode);
    }
    return response.body;
}

// Title of the first object in a DIDL-Lite string, or "" when absent/invalid.
std::string didlTitle(const std::string& didl) {
    if (didl.empty() || didl == "NOT_IMPLEMENTED") return "";
    try {
        auto objects = upnp::DidlLiteParser::parse(didl);
        return objects.empty() ? "" : objects.front().title;
    } catch (const upnp::UpnpException&) {
        return "";
    }
}

// --- discover ------------------------------------------------------------------

void printDiscoverUsage() {
    std::cout <<
        "Usage: upnp-browser-cli discover [options]\n"
        "\n"
        "Sends an SSDP M-SEARCH and lists the devices that answer.\n"
        "\n"
        "Options:\n"
        "  --target <t>          renderer | server | root | all | <raw ST>\n"
        "                        (default: renderer)\n"
        "  --wait-ms <n>         how long to collect responses (default: 3000)\n"
        "  --interface <ipv4>    local interface address to send from\n"
        "  --ssdp-address <h:p>  send to this address instead of the multicast\n"
        "                        group (testing against a loopback responder)\n"
        "  --describe            fetch each device description and list services\n"
        "  --timeout <seconds>   HTTP timeout for --describe (default: 10)\n";
}

std::string searchTargetFor(const std::string& target) {
    if (target.empty() || target == "renderer") return upnp::kSsdpMediaRenderer;
    if (target == "server") return upnp::kSsdpMediaServer;
    if (target == "root") return upnp::kSsdpRootDevice;
    if (target == "all") return upnp::kSsdpAll;
    return target;
}

struct DiscoveredDevice {
    std::string location;
    std::string usn;
    std::string server;
    std::string fromAddress;
    std::vector<std::string> searchTargets;
};

} // namespace

int runDiscover(int argc, char** argv) {
    auto args = parseArgs(argc, argv, 2,
                          {"--target", "--wait-ms", "--interface", "--ssdp-address", "--timeout"},
                          {"--describe", "--help"});
    if (!args) {
        std::cerr << "\nRun 'upnp-browser-cli discover --help' for usage.\n";
        return kExitUsage;
    }
    if (args->has("--help")) {
        printDiscoverUsage();
        return kExitOk;
    }

    upnp::SsdpDiscovery::Options options;
    long waitMs = 0;
    if (args->has("--wait-ms")) {
        if (!parseLong(args->get("--wait-ms"), waitMs) || waitMs <= 0) {
            std::cerr << "Error: --wait-ms must be a positive number\n";
            return kExitUsage;
        }
        options.timeoutMs = static_cast<int>(waitMs);
    }
    options.interfaceAddress = args->get("--interface");
    if (args->has("--ssdp-address")) {
        std::string address = args->get("--ssdp-address");
        auto colon = address.rfind(':');
        long port = 0;
        if (colon == std::string::npos || !parseLong(address.substr(colon + 1), port) ||
            port <= 0 || port > 65535) {
            std::cerr << "Error: --ssdp-address must be <ipv4>:<port>\n";
            return kExitUsage;
        }
        options.targetAddress = address.substr(0, colon);
        options.targetPort = static_cast<uint16_t>(port);
    }
    std::string searchTarget = searchTargetFor(args->get("--target"));

    return guarded([&] {
        auto responses = upnp::SsdpDiscovery(options).search(searchTarget);

        // One entry per device description URL; ssdp:all yields one
        // response per device/service type.
        std::vector<DiscoveredDevice> devices;
        for (const auto& r : responses) {
            DiscoveredDevice* device = nullptr;
            for (auto& d : devices) {
                if (d.location == r.location) device = &d;
            }
            if (!device) {
                devices.push_back({r.location, r.usn, r.server, r.fromAddress, {}});
                device = &devices.back();
            }
            device->searchTargets.push_back(r.st);
        }

        upnp::HttpClient http(httpOptions(*args));
        std::ostream& out = std::cout;
        out << "{\n  \"search_target\": " << jsonString(searchTarget) << ",\n";
        out << "  \"devices\": [";
        for (size_t i = 0; i < devices.size(); ++i) {
            const auto& d = devices[i];
            out << (i ? ",\n" : "\n") << "    {\n";
            out << "      \"location\": " << jsonString(d.location) << ",\n";
            out << "      \"usn\": " << jsonString(d.usn) << ",\n";
            out << "      \"server\": " << jsonString(d.server) << ",\n";
            out << "      \"from\": " << jsonString(d.fromAddress) << ",\n";
            out << "      \"search_targets\": " << jsonList(d.searchTargets);
            if (args->has("--describe")) {
                try {
                    auto info =
                        upnp::DeviceDescriptionParser::parseDeviceInfo(fetch(http, d.location));
                    std::vector<std::string> services;
                    for (const auto& s : info.services) services.push_back(s.serviceType);
                    out << ",\n      \"friendly_name\": " << jsonString(info.friendlyName);
                    out << ",\n      \"device_types\": " << jsonList(info.deviceTypes);
                    out << ",\n      \"services\": " << jsonList(services);
                } catch (const upnp::UpnpException& e) {
                    out << ",\n      \"describe_error\": " << jsonString(e.what());
                }
            }
            out << "\n    }";
        }
        out << (devices.empty() ? "]\n" : "\n  ]\n") << "}\n";
    });
}

namespace {

// --- renderer ------------------------------------------------------------------

void printRendererUsage() {
    std::cout <<
        "Usage: upnp-browser-cli renderer <command> --renderer <description URL> [options]\n"
        "\n"
        "Commands:\n"
        "  info [--scpd]        device, services, sink formats, transport actions;\n"
        "                       --scpd also lists each service's SCPD actions.\n"
        "                       Works on any device, renderer or not.\n"
        "  status               transport state, position, track, volume\n"
        "  load                 set the transport URI (SetAVTransportURI) from:\n"
        "                         --uri <url> [--title <text>] [--protocol-info <pi>]\n"
        "                         --server <rootDesc URL> --object-id <id>\n"
        "                       --next     use SetNextAVTransportURI instead\n"
        "                       --play     send Play afterwards\n"
        "                       --any-resource  ignore the renderer's Sink list\n"
        "  play [--speed <s>]   Play (default speed 1)\n"
        "  pause | stop | next | previous\n"
        "  seek --to <H:MM:SS> [--unit rel|abs]\n"
        "  volume [--set <n>]   get or set RenderingControl volume\n"
        "  mute [--set on|off]  get or set mute\n"
        "\n"
        "Common options:\n"
        "  --renderer <url>     MediaRenderer device description URL (required)\n"
        "  --timeout <seconds>  HTTP timeout (default: 10)\n"
        "\n"
        "Output is JSON. Exit codes: 0 ok, 1 UPnP/network error, 2 usage.\n";
}

void commandInfo(upnp::HttpClient& http, const std::string& url, bool withScpd) {
    std::string xml = fetch(http, url);
    auto info = upnp::DeviceDescriptionParser::parseDeviceInfo(xml);
    upnp::UrlResolver resolver(url, info.urlBase);

    std::ostream& out = std::cout;
    out << "{\n";
    out << "  \"description_url\": " << jsonString(url) << ",\n";
    out << "  \"friendly_name\": " << jsonString(info.friendlyName) << ",\n";
    out << "  \"device_type\": " << jsonString(info.deviceType) << ",\n";
    out << "  \"udn\": " << jsonString(info.udn) << ",\n";
    out << "  \"device_types\": " << jsonList(info.deviceTypes) << ",\n";
    out << "  \"is_renderer\": "
        << (info.findService(upnp::kAVTransportServicePrefix) ? "true" : "false") << ",\n";
    out << "  \"services\": [";
    for (size_t i = 0; i < info.services.size(); ++i) {
        const auto& s = info.services[i];
        out << (i ? ",\n" : "\n") << "    {\n";
        out << "      \"service_type\": " << jsonString(s.serviceType) << ",\n";
        out << "      \"device_type\": " << jsonString(s.deviceType) << ",\n";
        out << "      \"control_url\": " << jsonString(resolver.resolve(s.controlUrl));
        if (!s.scpdUrl.empty()) {
            std::string scpdUrl = resolver.resolve(s.scpdUrl);
            out << ",\n      \"scpd_url\": " << jsonString(scpdUrl);
            if (withScpd) {
                try {
                    std::vector<std::string> names;
                    for (const auto& a : upnp::ScpdParser::parseActions(fetch(http, scpdUrl))) {
                        names.push_back(a.name);
                    }
                    out << ",\n      \"actions\": " << jsonList(names);
                } catch (const upnp::UpnpException& e) {
                    out << ",\n      \"scpd_error\": " << jsonString(e.what());
                }
            }
        }
        out << "\n    }";
    }
    out << (info.services.empty() ? "]" : "\n  ]");

    // Live queries only for a renderer; each failure is reported, not fatal,
    // so one unsupported action does not hide the rest (real-device survey).
    if (info.findService(upnp::kAVTransportServicePrefix)) {
        auto renderer = upnp::RendererClient::connect(http, url);
        if (auto* cm = renderer.connectionManager()) {
            // Query first, then write the key: with `out << key << query()`
            // the key is already written when the query throws (C++17
            // sequencing), leaving invalid JSON.
            try {
                auto sink = cm->getProtocolInfo().sink;
                out << ",\n  \"sink\": " << jsonList(sink);
            } catch (const upnp::UpnpException& e) {
                out << ",\n  \"sink_error\": " << jsonString(e.what());
            }
        }
        try {
            auto actions = renderer.avTransport().getCurrentTransportActions();
            out << ",\n  \"transport_actions\": " << jsonList(actions);
        } catch (const upnp::UpnpException& e) {
            out << ",\n  \"transport_actions_error\": " << jsonString(e.what());
        }
    }
    out << "\n}\n";
}

void commandStatus(upnp::RendererClient& renderer) {
    auto& avt = renderer.avTransport();
    auto transport = avt.getTransportInfo();
    auto position = avt.getPositionInfo();

    std::ostream& out = std::cout;
    out << "{\n";
    out << "  \"transport_state\": " << jsonString(transport.rawState) << ",\n";
    out << "  \"transport_status\": " << jsonString(transport.status) << ",\n";
    out << "  \"track\": " << position.track << ",\n";
    out << "  \"track_uri\": " << jsonString(position.trackUri) << ",\n";
    out << "  \"track_title\": " << jsonString(didlTitle(position.trackMetadata)) << ",\n";
    out << "  \"rel_time\": " << jsonOptionalTime(position.relTime) << ",\n";
    out << "  \"track_duration\": " << jsonOptionalTime(position.trackDuration);
    try {
        auto media = avt.getMediaInfo();
        out << ",\n  \"next_uri\": " << jsonString(media.nextUri);
    } catch (const upnp::UpnpException& e) {
        out << ",\n  \"media_info_error\": " << jsonString(e.what());
    }
    if (auto* rc = renderer.renderingControl()) {
        // Each value is fetched before its key is written (see commandInfo).
        try {
            unsigned volume = rc->getVolume();
            out << ",\n  \"volume\": " << volume;
        } catch (const upnp::UpnpException& e) {
            out << ",\n  \"volume_error\": " << jsonString(e.what());
        }
        try {
            bool mute = rc->getMute();
            out << ",\n  \"mute\": " << (mute ? "true" : "false");
        } catch (const upnp::UpnpException& e) {
            out << ",\n  \"mute_error\": " << jsonString(e.what());
        }
    }
    out << "\n}\n";
}

struct LoadSource {
    std::string uri;
    std::string metadata;
    std::string protocolInfo;
    std::string title;
};

// Resolves --server/--object-id into a resource the renderer accepts,
// plus DIDL-Lite metadata (ADR-018 §7, §8).
LoadSource sourceFromServer(upnp::HttpClient& http, upnp::RendererClient& renderer,
                            const Args& args) {
    auto server = upnp::ContentDirectoryClient::connect(http, args.get("--server"));
    upnp::BrowseParams params;
    params.objectId = args.get("--object-id");
    params.browseFlag = upnp::BrowseFlag::Metadata;
    params.requestedCount = 0;
    auto response = server.browse(params);
    if (response.objects.empty()) {
        throw upnp::NoResourceException("BrowseMetadata returned no object for " +
                                        params.objectId);
    }
    const auto& item = response.objects.front();
    if (item.type == upnp::UpnpObjectType::Container) {
        throw upnp::NoResourceException(params.objectId + " is a container, not an item");
    }

    std::vector<std::string> sink;
    if (!args.has("--any-resource")) {
        if (auto* cm = renderer.connectionManager()) {
            try {
                sink = cm->getProtocolInfo().sink;
            } catch (const upnp::UpnpException&) {
                // No usable Sink list: fall back to the plain selector.
            }
        }
    }
    auto resource = upnp::selectBestResourceForSink(item.resources, sink);
    if (!resource) {
        throw upnp::NoResourceException(
            "the renderer accepts none of the item's resources (use --any-resource to "
            "push the best one anyway)");
    }
    return {resource->url, upnp::DidlLiteWriter::writeItem(item, *resource),
            resource->protocolInfo, item.title};
}

LoadSource sourceFromUri(const Args& args) {
    upnp::UpnpObject item;
    item.type = upnp::UpnpObjectType::AudioItem;
    item.title = args.get("--title");
    upnp::UpnpResource resource;
    resource.url = args.get("--uri");
    resource.protocolInfo = args.get("--protocol-info", "http-get:*:*:*");
    return {resource.url, upnp::DidlLiteWriter::writeItem(item, resource),
            resource.protocolInfo, item.title.empty() ? resource.url : item.title};
}

void printOk(const std::string& action, const std::string& extra = "") {
    std::cout << "{\n  \"action\": " << jsonString(action) << ",\n  \"ok\": true" << extra
              << "\n}\n";
}

} // namespace

int runRenderer(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) == "--help") {
        printRendererUsage();
        return argc < 3 ? kExitUsage : kExitOk;
    }
    std::string command = argv[2];

    static const std::map<std::string, std::pair<std::set<std::string>, std::set<std::string>>>
        kCommands = {
            {"info", {{}, {"--scpd"}}},
            {"status", {{}, {}}},
            {"load",
             {{"--uri", "--title", "--protocol-info", "--server", "--object-id"},
              {"--next", "--play", "--any-resource"}}},
            {"play", {{"--speed"}, {}}},
            {"pause", {{}, {}}},
            {"stop", {{}, {}}},
            {"next", {{}, {}}},
            {"previous", {{}, {}}},
            {"seek", {{"--to", "--unit"}, {}}},
            {"volume", {{"--set"}, {}}},
            {"mute", {{"--set"}, {}}},
        };
    auto spec = kCommands.find(command);
    if (spec == kCommands.end()) {
        std::cerr << "Error: unknown renderer command: " << command << "\n"
                  << "\nRun 'upnp-browser-cli renderer --help' for usage.\n";
        return kExitUsage;
    }

    auto valueOptions = spec->second.first;
    valueOptions.insert({"--renderer", "--timeout"});
    auto args = parseArgs(argc, argv, 3, valueOptions, spec->second.second);
    auto usage = [](const std::string& message) {
        if (!message.empty()) std::cerr << "Error: " << message << "\n";
        std::cerr << "\nRun 'upnp-browser-cli renderer --help' for usage.\n";
        return kExitUsage;
    };
    if (!args) return usage("");
    if (!args->has("--renderer")) return usage("--renderer is required");
    const std::string url = args->get("--renderer");

    // Validate command-specific arguments before touching the network.
    std::optional<double> seekTarget;
    long setValue = 0;
    if (command == "load") {
        bool fromUri = args->has("--uri");
        bool fromServer = args->has("--server") || args->has("--object-id");
        if (fromUri == fromServer) {
            return usage("load needs either --uri or --server with --object-id");
        }
        if (fromServer && !(args->has("--server") && args->has("--object-id"))) {
            return usage("--server and --object-id must be given together");
        }
    } else if (command == "seek") {
        seekTarget = upnp::parseUpnpTime(args->get("--to"));
        if (!seekTarget || *seekTarget < 0) return usage("--to must be H:MM:SS");
        std::string unit = args->get("--unit", "rel");
        if (unit != "rel" && unit != "abs") return usage("--unit must be rel or abs");
    } else if (command == "volume" && args->has("--set")) {
        if (!parseLong(args->get("--set"), setValue) || setValue < 0 || setValue > 65535) {
            return usage("--set must be a volume number");
        }
    } else if (command == "mute" && args->has("--set")) {
        std::string value = args->get("--set");
        if (value != "on" && value != "off") return usage("--set must be on or off");
    }

    upnp::HttpClient http(httpOptions(*args));
    return guarded([&] {
        if (command == "info") {
            commandInfo(http, url, args->has("--scpd"));
            return;
        }

        auto renderer = upnp::RendererClient::connect(http, url);
        auto& avt = renderer.avTransport();

        if (command == "status") {
            commandStatus(renderer);
        } else if (command == "load") {
            LoadSource source = args->has("--uri") ? sourceFromUri(*args)
                                                   : sourceFromServer(http, renderer, *args);
            bool next = args->has("--next");
            if (next) {
                avt.setNextAVTransportUri(source.uri, source.metadata);
            } else {
                avt.setAVTransportUri(source.uri, source.metadata);
            }
            if (args->has("--play")) avt.play();
            printOk(next ? "SetNextAVTransportURI" : "SetAVTransportURI",
                    ",\n  \"uri\": " + jsonString(source.uri) +
                        ",\n  \"protocol_info\": " + jsonString(source.protocolInfo) +
                        ",\n  \"title\": " + jsonString(source.title) +
                        ",\n  \"played\": " + (args->has("--play") ? "true" : "false"));
        } else if (command == "play") {
            avt.play(args->get("--speed", "1"));
            printOk("Play");
        } else if (command == "pause") {
            avt.pause();
            printOk("Pause");
        } else if (command == "stop") {
            avt.stop();
            printOk("Stop");
        } else if (command == "next") {
            avt.next();
            printOk("Next");
        } else if (command == "previous") {
            avt.previous();
            printOk("Previous");
        } else if (command == "seek") {
            bool abs = args->get("--unit", "rel") == "abs";
            avt.seek(abs ? upnp::SeekUnit::AbsTime : upnp::SeekUnit::RelTime, *seekTarget);
            printOk("Seek", ",\n  \"target\": " + jsonString(upnp::formatUpnpTime(*seekTarget)));
        } else if (command == "volume" || command == "mute") {
            auto* rc = renderer.renderingControl();
            if (!rc) throw upnp::ServiceNotFoundException("renderer has no RenderingControl");
            if (command == "volume") {
                if (args->has("--set")) rc->setVolume(static_cast<unsigned>(setValue));
                std::cout << "{\n  \"volume\": " << rc->getVolume() << "\n}\n";
            } else {
                if (args->has("--set")) rc->setMute(args->get("--set") == "on");
                std::cout << "{\n  \"mute\": " << (rc->getMute() ? "true" : "false") << "\n}\n";
            }
        }
    });
}

} // namespace cli
