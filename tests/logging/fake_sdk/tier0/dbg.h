#pragma once

// Fake tier0 console entry point for the host test of
// src/binding/sourcemod_log_sink.cpp. Mirrors the HL2SDK declaration
//   void ConMsg(const tchar *pMsg, ...);
// from public/tier0/dbg.h (l4d2 and cs2 branches both declare it) with
// tchar == char, and forwards the formatted text to the test observation
// sink in fake_sdk::RecordConsole.

#include <cstdarg>
#include <cstdio>

namespace fake_sdk
{
void RecordConsole(const char *text);
}

inline void ConMsg(const char *format, ...)
{
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#endif
    char buffer[8192];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    fake_sdk::RecordConsole(buffer);
}
