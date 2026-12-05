cmake_minimum_required(VERSION 3.20)

# Beta release floor (docs/22): arm64 Macs all run 11.0+, and foobar2000
# v2 for Mac requires newer than that anyway. Must be set before project().
if(APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING
        "Minimum macOS version for the component and CLI")
endif()

project(foo_dms_browser_mac_phase0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ENABLE_MACOS_BUNDLE_SMOKE_TEST
    "Build the minimal ObjC++ macOS bundle smoke target from ADR-013"
    OFF
)
option(ENABLE_FB2K_SDK_CHECK
    "Build the foobar2000 SDK compile/link check from ADR-013 (needs third_party/fb2k_sdk)"
    OFF
)
option(ENABLE_FB2K_COMPONENT
    "Build the foo_dms_browser component (needs third_party/fb2k_sdk)"
    OFF
)

# --- Dependencies (ADR-009, ADR-010) -----------------------------------------
# libcurl: system / Homebrew via find_package
find_package(CURL REQUIRED)

include(FetchContent)

# pugixml: pinned via FetchContent (ADR-010)
FetchContent_Declare(
    pugixml
    GIT_REPOSITORY https://github.com/zeux/pugixml.git
    GIT_TAG        v1.14
)
FetchContent_MakeAvailable(pugixml)

# --- Core library --------------------------------------------------------------
add_library(upnp_core
    src/core/http/HttpClient.cpp
    src/core/ssdp/SsdpDiscovery.cpp
    src/core/upnp/AVTransportClient.cpp
    src/core/upnp/ConnectionManagerClient.cpp
    src/core/upnp/ContentDirectoryClient.cpp
    src/core/upnp/DeviceDescriptionParser.cpp
    src/core/upnp/DidlLiteParser.cpp
    src/core/upnp/DidlLiteWriter.cpp
    src/core/upnp/RendererClient.cpp
    src/core/upnp/RenderingControlClient.cpp
    src/core/upnp/ResourceSelector.cpp
    src/core/upnp/ScpdParser.cpp
    src/core/upnp/SoapAction.cpp
    src/core/upnp/SoapBrowseRequestBuilder.cpp
    src/core/upnp/SoapBrowseResponseParser.cpp
    src/core/upnp/SoapXml.cpp
    src/core/upnp/UpnpTime.cpp
    src/core/upnp/UrlResolver.cpp
)

target_include_directories(upnp_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
)

target_link_libraries(upnp_core
    PUBLIC  pugixml::pugixml
    PRIVATE CURL::libcurl
)

# --- Component adapter layer (platform-neutral, ADR-015/016 + ADR-012 rev) ------
add_library(upnp_adapter
    src/component/BrowsePager.cpp
    src/component/HintFields.cpp
    src/component/RecursiveBrowseCollector.cpp
    src/component/RendererQueue.cpp
    src/component/ServerListStore.cpp
)

target_include_directories(upnp_adapter PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(upnp_adapter PUBLIC upnp_core)

# --- CLI -----------------------------------------------------------------------
add_executable(upnp-browser-cli
    src/cli/main.cpp
    src/cli/RendererCommands.cpp
)

target_link_libraries(upnp-browser-cli PRIVATE upnp_core)

# --- Tests (ADR-011: Catch2 v3) --------------------------------------------------
enable_testing()
add_subdirectory(tests)

# --- macOS component verification targets (ADR-013) -----------------------------
if(APPLE AND (ENABLE_MACOS_BUNDLE_SMOKE_TEST OR ENABLE_FB2K_SDK_CHECK OR ENABLE_FB2K_COMPONENT))
    enable_language(OBJCXX)
    add_subdirectory(component_macos)
endif()
