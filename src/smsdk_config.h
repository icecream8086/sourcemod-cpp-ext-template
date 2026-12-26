#pragma once

#define SMEXT_CONF_NAME "Template Extension"
#define SMEXT_CONF_DESCRIPTION "SourceMod C++ extension template"
#define SMEXT_CONF_VERSION "1.0.0"
#define SMEXT_CONF_AUTHOR "template"
#define SMEXT_CONF_URL "https://github.com/icecream8086/sourcemod-cpp-ext-template"
#define SMEXT_CONF_LOGTAG "TEMPLATE"
#define SMEXT_CONF_LICENSE "GPL"
#define SMEXT_CONF_DATESTRING __DATE__


// Optional SourceMod SDK interfaces.
// IMPORTANT: define these HERE, not in extension.cpp. smsdk_ext.cpp is a
// separate translation unit and must see the same macros; otherwise symbols
// such as playerhelpers/forwards are only declared and sm exts load fails.
//
// #define SMEXT_ENABLE_PLAYERHELPERS
// #define SMEXT_ENABLE_FORWARDSYS
// #define SMEXT_ENABLE_HANDLESYS
// #define SMEXT_ENABLE_TIMERSYS
// #define SMEXT_ENABLE_GAMECONF

// Optional engine-interaction reference binding. When CMake option
// TEMPLATE_EXT_ENGINE_BINDING=ON, the template's src/binding/ implementation
// installs a SourceMod client listener through playerhelpers. Only that
// binding translation unit touches the SDK global; kernel/platform code never
// sees this macro or the engine headers.
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
#define SMEXT_ENABLE_PLAYERHELPERS
#endif

// Exposes the extension's main interface (required by SMEXT_LINK).
// SourceMod resolves this symbol with dlsym(); the extension is built with
// -fvisibility=hidden, so it must be explicitly exported.
#if defined(_WIN32)
#define SMEXT_LINK(name) \
    extern "C" __declspec(dllexport) SDKExtension *g_pExtensionIface = name;
#else
#define SMEXT_LINK(name) \
    __attribute__((visibility("default"))) SDKExtension *g_pExtensionIface = name;
#endif
