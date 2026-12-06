#pragma once

#include <string>
#include <vector>

#include "component/ServerListStore.hpp"

namespace dms {

// The manually configured server list, persisted as a JSON array in a
// single fb2k cfg_var (ADR-015).
std::vector<component::ServerEntry> loadServers();
void saveServers(const std::vector<component::ServerEntry>& servers);

// Renderers the user picked before (discovered or entered manually) and
// the last one selected, so the renderer bar comes back as it was
// (ADR-018). Same JSON format as the server list.
std::vector<component::ServerEntry> loadRenderers();
void saveRenderers(const std::vector<component::ServerEntry>& renderers);
std::string loadSelectedRendererUrl();
void saveSelectedRendererUrl(const std::string& url);

} // namespace dms
