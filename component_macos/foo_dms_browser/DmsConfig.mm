#include "SDK/foobar2000.h"

#include "DmsConfig.hpp"

namespace dms {

namespace {

// {72A4825B-DDCB-49A5-84BE-E07119105A2D}
const GUID kServersGuid = {0x72a4825b, 0xddcb, 0x49a5,
    {0x84, 0xbe, 0xe0, 0x71, 0x19, 0x10, 0x5a, 0x2d}};

cfg_var_modern::cfg_string g_servers(kServersGuid, "[]");

// {DF085A2C-6502-42F5-B4C3-5EA1EB507C97}
const GUID kRenderersGuid = {0xdf085a2c, 0x6502, 0x42f5,
    {0xb4, 0xc3, 0x5e, 0xa1, 0xeb, 0x50, 0x7c, 0x97}};
// {2C610AF5-26D9-447F-B4BC-C0D4DD894050}
const GUID kSelectedRendererGuid = {0x2c610af5, 0x26d9, 0x447f,
    {0xb4, 0xbc, 0xc0, 0xd4, 0xdd, 0x89, 0x40, 0x50}};

cfg_var_modern::cfg_string g_renderers(kRenderersGuid, "[]");
cfg_var_modern::cfg_string g_selectedRenderer(kSelectedRendererGuid, "");

} // namespace

std::vector<component::ServerEntry> loadServers() {
    return component::parseServerList(g_servers.get().get_ptr());
}

void saveServers(const std::vector<component::ServerEntry>& servers) {
    g_servers.set(component::serializeServerList(servers).c_str());
}

std::vector<component::ServerEntry> loadRenderers() {
    return component::parseServerList(g_renderers.get().get_ptr());
}

void saveRenderers(const std::vector<component::ServerEntry>& renderers) {
    g_renderers.set(component::serializeServerList(renderers).c_str());
}

std::string loadSelectedRendererUrl() { return g_selectedRenderer.get().get_ptr(); }

void saveSelectedRendererUrl(const std::string& url) { g_selectedRenderer.set(url.c_str()); }

} // namespace dms
