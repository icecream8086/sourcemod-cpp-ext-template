#pragma once

// Minimal SourceMod SDK stand-in used ONLY by the host test that compiles the
// real src/binding/sourcemod_log_sink.cpp without the SourceMod/HL2 SDK.
// It models just the surface that sourcemod_log_sink.cpp uses:
//   * SourceMod::ISourceMod::{LogMessage, LogError, AddGameFrameHook,
//     RemoveGameFrameHook}
//   * SourceMod::GAME_FRAME_HOOK
//   * globals g_pSM and myself
// It is never compiled into template_binding or the extension; the real build
// uses the SDK headers from SM_SDK_DIR/HL2SDK_DIR.

#include <cstdarg>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace SourceMod
{

class IExtension
{
public:
    virtual ~IExtension() = default;
};

typedef void (*GAME_FRAME_HOOK)(bool simulating);

class ISourceMod
{
public:
    virtual ~ISourceMod() = default;
    virtual void LogMessage(IExtension *pExt, const char *format, ...) = 0;
    virtual void LogError(IExtension *pExt, const char *format, ...) = 0;
    virtual void AddGameFrameHook(GAME_FRAME_HOOK hook) = 0;
    virtual void RemoveGameFrameHook(GAME_FRAME_HOOK hook) = 0;
};

} // namespace SourceMod

using namespace SourceMod;

extern IExtension *myself;
extern ISourceMod *g_pSM;

namespace fake_sdk
{

struct RecordedLog
{
    bool error_log = false;
    std::string text;
};

struct State
{
    std::vector<RecordedLog> sourcemod_log;
    std::vector<std::string> console;
    std::vector<SourceMod::GAME_FRAME_HOOK> hooks;
    int add_hook_calls = 0;
    int remove_hook_calls = 0;
    int null_extension_calls = 0;
    int off_main_thread_calls = 0;
    bool throw_on_add_hook = false;

    // Calls every registered hook the way SourceMod's ProcessGameFrameHooks
    // does. Iterates a snapshot so a hook may unregister another hook.
    void FireFrames(bool simulating = true)
    {
        const std::vector<SourceMod::GAME_FRAME_HOOK> snapshot = hooks;
        for (SourceMod::GAME_FRAME_HOOK hook : snapshot)
        {
            if (hook != nullptr)
                hook(simulating);
        }
    }
};

State &GetState();
void ResetState();

} // namespace fake_sdk
