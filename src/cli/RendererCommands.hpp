#pragma once

namespace cli {

// `upnp-browser-cli discover ...`: SSDP M-SEARCH (ADR-018).
int runDiscover(int argc, char** argv);

// `upnp-browser-cli renderer <command> ...`: drive a MediaRenderer over
// AVTransport / RenderingControl / ConnectionManager (ADR-018).
//
// Exit codes match `browse`: 0 success, 1 UPnP / network error, 2 usage.
int runRenderer(int argc, char** argv);

} // namespace cli
