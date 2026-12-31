#pragma once

#ifndef SMEXT_CONF_NAME
#define SMEXT_CONF_NAME "Template Extension"
#endif
#ifndef SMEXT_CONF_DESCRIPTION
#define SMEXT_CONF_DESCRIPTION "SourceMod C++ extension template"
#endif
#ifndef SMEXT_CONF_VERSION
#define SMEXT_CONF_VERSION "1.0.0"
#endif
#ifndef SMEXT_CONF_AUTHOR
#define SMEXT_CONF_AUTHOR "template"
#endif
#ifndef SMEXT_CONF_URL
#define SMEXT_CONF_URL "https://github.com/icecream8086/sourcemod-cpp-ext-template"
#endif
#ifndef SMEXT_CONF_LOGTAG
#define SMEXT_CONF_LOGTAG "TEMPLATE"
#endif
#ifndef SMEXT_CONF_LICENSE
#define SMEXT_CONF_LICENSE "GPL"
#endif
#define SMEXT_CONF_DATESTRING __DATE__

// Printed only in SDK glue (smsdk_ext.cpp, compiled with -Wno-error) so a
// downstream template copy gets a visible compile warning without breaking
// the strict -Werror build. Set TEMPLATE_EXT_NAME/AUTHOR/URL/... (see
// cmake/TemplateOptions.cmake) to replace the template placeholders;
// `sm exts info` displays these fields and the URL is the GPL source hint.
#if defined(TEMPLATE_EXT_SM_EXTS_INFO_PLACEHOLDER) && \
    defined(TEMPLATE_EXT_SM_EXTS_INFO_WARN_TU)
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wpedantic"
#endif
#warning "sm exts info still uses template metadata: set TEMPLATE_EXT_NAME, TEMPLATE_EXT_VERSION, TEMPLATE_EXT_AUTHOR, TEMPLATE_EXT_URL, TEMPLATE_EXT_DESCRIPTION, TEMPLATE_EXT_LOGTAG and TEMPLATE_EXT_LICENSE (the URL is the GPL source-location hint)"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#endif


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
    SDKExtension *g_pExtensionIface = name;
#else
#define SMEXT_LINK(name) \
    __attribute__((visibility("default"))) SDKExtension *g_pExtensionIface = name;
#endif
