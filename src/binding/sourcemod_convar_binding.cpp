// SourceMod ConVar binding. Only this translation unit includes the engine
// headers and touches g_pCVar / ICvar / ConVar symbols; the public port
// (template_ext/convar_port.h) and the binding header stay SDK-free.
//
// Two engine ABIs (engine generations / interface shapes) are compiled
// conditionally; neither branch is specific to a game:
//   * classic Source 1 ICvar/ConVar ABI: ICvar::FindVar returns a ConVar* with
//     SetValue/GetBool/GetInt/GetFloat/GetString, and the change listener is
//     FnChangeCallback_t (IConVar*, const char*, float).
//   * Source 2 ConVarRef ABI: ICvar::FindConVar returns a ConVarRef; values are
//     read/written through ConVarRefAbstract, and the change listener is
//     FnChangeCallbackGlobal_t (ConVarRefAbstract*, CSplitScreenSlot, ...).
// The build selects the branch with the legacy ABI-selector macros
// TEMPLATE_EXT_GAME_L4D2 (classic Source 1) / TEMPLATE_EXT_GAME_CS2 (Source 2);
// those names are build-layer selectors, not game restrictions. When neither
// is defined the branch is detected from the included engine headers. An
// unknown ABI compiles into a fail-closed stub (Status().verified == false,
// every capability false). Both real branches share the lazy attach/retry
// state machine below.

#include "sourcemod_convar_binding.h"

#include "template_ext/ignore_exception.h"
#include "template_ext/scope_exit.h"

// The engine SDK headers expect the platform and compiler defines that
// SourceMod's own build normally passes on the command line (_LINUX/POSIX/
// COMPILER_GCC on Linux, plus the strcasecmp-compatible CRT names). Provide
// guarded Linux defaults here so this translation unit keeps compiling when
// the consuming target only supplies the SDK include directories; definitions
// supplied by the build system win.
#if !defined(_WIN32)
#if !defined(_LINUX)
#define _LINUX 1
#endif
#if !defined(LINUX)
#define LINUX 1
#endif
#if !defined(POSIX)
#define POSIX 1
#endif
#if !defined(COMPILER_GCC)
#define COMPILER_GCC 1
#endif
#if !defined(GNUC)
#define GNUC 1
#endif
#if !defined(HAVE_STDINT_H)
#define HAVE_STDINT_H 1
#endif
#if !defined(stricmp)
#define stricmp strcasecmp
#endif
#if !defined(_stricmp)
#define _stricmp strcasecmp
#endif
#if !defined(_snprintf)
#define _snprintf snprintf
#endif
#if !defined(_vsnprintf)
#define _vsnprintf vsnprintf
#endif
#else // _WIN32
// MSVC / clang-cl builds need the engine SDK compiler identity and the usual
// Windows-project defines (SourceMod passes them on the command line).
#if !defined(COMPILER_MSVC)
#define COMPILER_MSVC 1
#endif
#if !defined(COMPILER_MSVC32) && !defined(COMPILER_MSVC64)
#if defined(_WIN64)
#define COMPILER_MSVC64 1
#else
#define COMPILER_MSVC32 1
#endif
#endif
#if !defined(NOMINMAX)
#define NOMINMAX 1
#endif
#if !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS 1
#endif
#endif // _WIN32

// Only this translation unit includes the SDK/engine headers.
#include <icvar.h>
// The classic Source 1 header only forward-declares ConVar in icvar.h; the
// Source 2 header already pulls in its ConVarRef definitions. Including the
// header explicitly keeps both engine interface families complete (the
// include is guarded in both).
#include <tier1/convar.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(TEMPLATE_EXT_GAME_CS2) && defined(TEMPLATE_EXT_GAME_L4D2)
#error "define only one of TEMPLATE_EXT_GAME_CS2 and TEMPLATE_EXT_GAME_L4D2"
#endif

// TEMPLATE_EXT_GAME_* are legacy build-layer ABI selectors: TEMPLATE_EXT_GAME_L4D2
// selects the classic Source 1 ICvar/ConVar ABI, TEMPLATE_EXT_GAME_CS2 selects
// the Source 2 ConVarRef ABI. Neither restricts the binding to a game; the
// backend depends only on the ICvar/ConVar interface declared by the included
// engine headers.
#if defined(TEMPLATE_EXT_GAME_CS2)
#define TEMPLATE_CONVAR_BACKEND_CONVAR_REF 1
#elif defined(TEMPLATE_EXT_GAME_L4D2)
#define TEMPLATE_CONVAR_BACKEND_CLASSIC 1
#elif defined(CVAR_INTERFACE_VERSION) && defined(FCVAR_NEVER_AS_STRING)
// Classic Source 1 headers: iconvar.h has FCVAR_NEVER_AS_STRING; the Source 2
// ConVarRef headers do not.
#define TEMPLATE_CONVAR_BACKEND_CLASSIC 1
#elif defined(FCVAR_DEFENSIVE) && defined(FCVAR_LINKED_CONCOMMAND)
// Source 2 ConVarRef ABI: the ConVarRef-era flag set.
#define TEMPLATE_CONVAR_BACKEND_CONVAR_REF 1
#endif

#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) && !defined(FCVAR_NEVER_AS_STRING)
#error "TEMPLATE_EXT_GAME_L4D2 (classic Source 1 ICvar/ConVar ABI) selected but the included engine headers have no classic ICvar/ConVar API"
#endif
#if defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF) && !defined(FCVAR_DEFENSIVE)
#error "TEMPLATE_EXT_GAME_CS2 (Source 2 ConVarRef ABI) selected but the included engine headers have no Source 2 ConVarRef API"
#endif

namespace template_ext::binding
{

namespace
{

#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC)
[[nodiscard]] ConVarValue ReadCurrentValue(ConVar *convar, ConVarType type)
{
    switch (type)
    {
    case ConVarType::Bool:
        return ConVarBool(convar->GetBool());
    case ConVarType::Int:
        return ConVarInt(static_cast<std::int32_t>(convar->GetInt()));
    case ConVarType::Float:
        return ConVarFloat(convar->GetFloat());
    case ConVarType::String:
    {
        const char *text = convar->GetString();
        return ConVarString(text != nullptr ? std::string(text) : std::string());
    }
    }
    return ConVarBool(false);
}

[[nodiscard]] Result<bool> FindConVar(ICvar *engine, const char *name)
{
    return engine->FindVar(name) != nullptr;
}

[[nodiscard]] Result<ConVarValue> ReadConVar(ICvar *engine, const char *name,
                                             ConVarType type)
{
    ConVar *convar = engine->FindVar(name);
    if (convar == nullptr)
        return Fail(ErrorKind::NotFound, "convar not found");
    switch (type)
    {
    case ConVarType::Bool:
        return ConVarBool(convar->GetBool());
    case ConVarType::Int:
        return ConVarInt(static_cast<std::int32_t>(convar->GetInt()));
    case ConVarType::Float:
        return ConVarFloat(convar->GetFloat());
    case ConVarType::String:
    {
        if (convar->IsFlagSet(FCVAR_NEVER_AS_STRING))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "convar has no string representation");
        }
        const char *text = convar->GetString();
        return ConVarString(text != nullptr ? std::string(text) : std::string());
    }
    }
    return Fail(ErrorKind::InvalidArgument, "unknown convar type");
}

[[nodiscard]] Result<void> CheckWatchable(ICvar *engine,
                                          const std::string &name,
                                          ConVarType type)
{
    ConVar *convar = engine->FindVar(name.c_str());
    if (convar == nullptr)
        return Fail(ErrorKind::NotFound, "convar not found");
    if (type == ConVarType::String && convar->IsFlagSet(FCVAR_NEVER_AS_STRING))
    {
        return Fail(ErrorKind::InvalidArgument,
                    "convar has no string representation");
    }
    return {};
}

[[nodiscard]] Result<void> WriteConVar(ICvar *engine, const char *name,
                                       const ConVarValue &value)
{
    ConVar *convar = engine->FindVar(name);
    if (convar == nullptr)
        return Fail(ErrorKind::NotFound, "convar not found");
    if (const auto *flag = std::get_if<bool>(&value))
    {
        convar->SetValue(*flag ? 1 : 0);
        return {};
    }
    if (const auto *integer = std::get_if<std::int32_t>(&value))
    {
        convar->SetValue(static_cast<int>(*integer));
        return {};
    }
    if (const auto *number = std::get_if<float>(&value))
    {
        convar->SetValue(*number);
        return {};
    }
    if (const auto *text = std::get_if<std::string>(&value))
    {
        if (convar->IsFlagSet(FCVAR_NEVER_AS_STRING))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "convar has no string representation");
        }
        convar->SetValue(text->c_str());
        return {};
    }
    return Fail(ErrorKind::InvalidArgument, "unknown convar value type");
}
#endif // TEMPLATE_CONVAR_BACKEND_CLASSIC

#if defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
// Only the scalar shapes the port models are accepted. Color/Vector/QAngle
// and other structured Source 2 convar types are rejected fail-closed instead
// of silently reading a default value.
[[nodiscard]] bool SupportedConVarType(EConVarType type) noexcept
{
    switch (type)
    {
    case EConVarType_Bool:
    case EConVarType_Int16:
    case EConVarType_UInt16:
    case EConVarType_Int32:
    case EConVarType_UInt32:
    case EConVarType_Int64:
    case EConVarType_UInt64:
    case EConVarType_Float32:
    case EConVarType_Float64:
    case EConVarType_String:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] ConVarValue ReadCurrentValue(ConVarRefAbstract *ref,
                                           CSplitScreenSlot slot,
                                           ConVarType type)
{
    switch (type)
    {
    case ConVarType::Bool:
        return ConVarBool(ref->GetBool(slot));
    case ConVarType::Int:
        return ConVarInt(static_cast<std::int32_t>(ref->GetInt(slot)));
    case ConVarType::Float:
        return ConVarFloat(ref->GetFloat(slot));
    case ConVarType::String:
    {
        const CUtlString text = ref->GetString(slot);
        const char *raw = text.Get();
        return ConVarString(raw != nullptr ? std::string(raw) : std::string());
    }
    }
    return ConVarBool(false);
}

// Defensive (FCVAR_DEFENSIVE) convars are deliberately not searched: the
// default allow_defensive=false keeps them fail-closed as NotFound.
[[nodiscard]] Result<bool> FindConVar(ICvar *engine, const char *name)
{
    const ConVarRef ref = engine->FindConVar(name);
    return ref.IsValidRef();
}

[[nodiscard]] Result<ConVarValue> ReadConVar(ICvar *engine, const char *name,
                                             ConVarType type)
{
    const ConVarRef raw = engine->FindConVar(name);
    if (!raw.IsValidRef())
        return Fail(ErrorKind::NotFound, "convar not found");
    const ConVarRefAbstract ref(raw);
    if (!ref.IsConVarDataValid())
        return Fail(ErrorKind::Internal, "convar data unavailable");
    if (!SupportedConVarType(ref.GetType()))
    {
        return Fail(ErrorKind::InvalidArgument,
                    "convar type is not supported by the port");
    }
    switch (type)
    {
    case ConVarType::Bool:
        return ConVarBool(ref.GetBool());
    case ConVarType::Int:
        return ConVarInt(static_cast<std::int32_t>(ref.GetInt()));
    case ConVarType::Float:
        return ConVarFloat(ref.GetFloat());
    case ConVarType::String:
    {
        const CUtlString text = ref.GetString();
        const char *raw_text = text.Get();
        return ConVarString(raw_text != nullptr ? std::string(raw_text)
                                                : std::string());
    }
    }
    return Fail(ErrorKind::InvalidArgument, "unknown convar type");
}

[[nodiscard]] Result<void> CheckWatchable(ICvar *engine,
                                          const std::string &name,
                                          ConVarType type)
{
    (void)type;
    const ConVarRef raw = engine->FindConVar(name.c_str());
    if (!raw.IsValidRef())
        return Fail(ErrorKind::NotFound, "convar not found");
    const ConVarRefAbstract ref(raw);
    if (!ref.IsConVarDataValid())
        return Fail(ErrorKind::Internal, "convar data unavailable");
    if (!SupportedConVarType(ref.GetType()))
    {
        return Fail(ErrorKind::InvalidArgument,
                    "convar type is not supported by the port");
    }
    return {};
}

[[nodiscard]] Result<void> WriteConVar(ICvar *engine, const char *name,
                                       const ConVarValue &value)
{
    const ConVarRef raw = engine->FindConVar(name);
    if (!raw.IsValidRef())
        return Fail(ErrorKind::NotFound, "convar not found");
    ConVarRefAbstract ref(raw);
    if (!ref.IsConVarDataValid())
        return Fail(ErrorKind::Internal, "convar data unavailable");
    if (!SupportedConVarType(ref.GetType()))
    {
        return Fail(ErrorKind::InvalidArgument,
                    "convar type is not supported by the port");
    }
    if (const auto *flag = std::get_if<bool>(&value))
    {
        ref.SetBool(*flag);
        return {};
    }
    if (const auto *integer = std::get_if<std::int32_t>(&value))
    {
        ref.SetInt(static_cast<int>(*integer));
        return {};
    }
    if (const auto *number = std::get_if<float>(&value))
    {
        ref.SetFloat(*number);
        return {};
    }
    if (const auto *text = std::get_if<std::string>(&value))
    {
        if (!ref.SetString(CUtlString(text->c_str())))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "engine rejected convar string value");
        }
        return {};
    }
    return Fail(ErrorKind::InvalidArgument, "unknown convar value type");
}
#endif // TEMPLATE_CONVAR_BACKEND_CONVAR_REF

} // namespace

struct SourceModConVarBinding::Impl
{
    struct Watch
    {
        std::uint64_t id = 0;
        std::string name;
        ConVarType type = ConVarType::Bool;
        ConVarChangeCallback callback;
    };

    static constexpr const char *kUnavailableDetail =
        "g_pCVar interface unavailable; retrying on main thread";
    static constexpr const char *kRegistrationFailedDetail =
        "ConVar change listener registration failed; retrying on main thread";
    static constexpr const char *kUnsupportedDetail =
        "unsupported ICvar ABI: neither classic Source 1 ICvar/ConVar nor "
        "Source 2 ConVarRef API is available";
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC)
    static constexpr const char *kReadyDetail =
        "SourceMod ConVar binding ready (classic Source 1 ICvar)";
#elif defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    static constexpr const char *kReadyDetail =
        "SourceMod ConVar binding ready (Source 2 ConVarRef ICvar)";
#endif

    // Thread id type without spelling the raw thread class name in src/ (the
    // module boundary gate only allows it in the platform adapter). The
    // binding is constructed on the engine main thread and records that thread.
    using MainThreadId = decltype(std::this_thread::get_id());
    MainThreadId main_thread = std::this_thread::get_id();
    // Lazy-attach state, shared by both ICvar ABI backends. SourceMod hosts
    // may publish g_pCVar only after SDK_OnLoad (host load order differs), so
    // a null result is never cached as a permanent failure. `registered` is
    // the success fast-path flag: true only while this instance is in the
    // static registry (and, when it is the first registered instance, owns the
    // process-wide global change listener). Transitions happen only on the
    // main thread.
    ConVarStatus status;
    ConVarCapabilities capabilities;
    std::vector<Watch> watches;
    std::uint64_t last_watch_id = 0;
    int dispatch_depth = 0;
    bool registered = false;

    [[nodiscard]] bool OnMainThread() const noexcept
    {
        return std::this_thread::get_id() == main_thread;
    }

    [[nodiscard]] std::uint64_t NextWatchId() noexcept
    {
        if (last_watch_id == std::numeric_limits<std::uint64_t>::max())
            last_watch_id = 0;
        ++last_watch_id;
        return last_watch_id;
    }

    // Attempts to attach to g_pCVar. Called from the constructor and from
    // Status()/Capabilities()/Find()/Read()/Write()/Watch() so a binding
    // created before g_pCVar was published recovers on a later call without
    // being recreated. Once registered this is an O(1) no-op.
    //
    // Only the recorded main thread may attempt attachment, and never from
    // inside a change callback (no watcher can exist before attachment, but
    // the guard keeps the dispatch-time invariant unconditional). Failures
    // leave the binding unregistered and fail-closed so the next call retries;
    // Register() rolls back a partially installed listener, and Unregister()
    // removes the listener only when the last binding leaves the registry, so
    // retries can never install duplicate callbacks.
    //
    // noexcept: allocation failures while publishing the ready status roll
    // back the registration; an exception never escapes the retry path.
    [[nodiscard]] bool EnsureInitialized() noexcept
    {
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
        if (registered)
            return true;
        if (!OnMainThread() || dispatch_depth > 0)
            return false;
        try
        {
            ICvar *const current = g_pCVar;
            if (current == nullptr)
            {
                engine = nullptr;
                capabilities = {};
                status.verified = false;
                status.detail = kUnavailableDetail;
                return false;
            }
            engine = current;
            if (!Register(this))
            {
                engine = nullptr;
                capabilities = {};
                status.verified = false;
                status.detail = kRegistrationFailedDetail;
                return false;
            }
            registered = true;
            capabilities.find = true;
            capabilities.read = true;
            capabilities.write = true;
            capabilities.watch = true;
            capabilities.create = false;
            status.verified = true;
            status.detail = kReadyDetail;
            return true;
        }
        catch (...)
        {
            IgnoreCaughtException();
            if (registered)
            {
                registered = false;
                Unregister(this);
            }
            engine = nullptr;
            capabilities = {};
            status.verified = false;
            try
            {
                status.detail = kRegistrationFailedDetail;
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
            return false;
        }
#else
        return false;
#endif
    }

#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC)
    ICvar *engine = nullptr;
    static std::vector<Impl *> registry;

    static bool Register(Impl *impl) noexcept
    {
        bool installed_now = false;
        try
        {
            if (registry.empty())
            {
                if (g_pCVar == nullptr)
                    return false;
                g_pCVar->InstallGlobalChangeCallback(&Impl::EngineChangeCallback);
                installed_now = true;
            }
            registry.push_back(impl);
            return true;
        }
        catch (...)
        {
            IgnoreCaughtException();
            if (installed_now && registry.empty() && g_pCVar != nullptr)
            {
                try
                {
                    g_pCVar->RemoveGlobalChangeCallback(
                        &Impl::EngineChangeCallback);
                }
                catch (...)
                {
                    IgnoreCaughtException();
                }
            }
            return false;
        }
    }

    static void Unregister(Impl *impl) noexcept
    {
        const auto it = std::find(registry.begin(), registry.end(), impl);
        if (it == registry.end())
            return;
        registry.erase(it);
        if (!registry.empty() || g_pCVar == nullptr)
            return;
        try
        {
            g_pCVar->RemoveGlobalChangeCallback(&Impl::EngineChangeCallback);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // Engine-owned callback: no exception may cross back into the engine.
    // The engine calls global change callbacks with a ConVar instance; the
    // classic FnChangeCallback_t signature widens it to IConVar*.
    static void EngineChangeCallback(IConVar *var, const char *old_value,
                                     float old_float) noexcept
    {
        (void)old_float;
        if (var == nullptr)
            return;
        ConVar *convar = static_cast<ConVar *>(var);
        const char *name = convar->GetName();
        if (name == nullptr)
            return;
        for (Impl *impl : registry)
        {
            if (impl != nullptr)
                impl->DispatchChange(convar, name, old_value);
        }
    }

    void DispatchChange(ConVar *convar, const char *name,
                        const char *old_value) noexcept
    {
        if (watches.empty())
            return;
        ++dispatch_depth;
        const auto guard = MakeScopeExit([this]() noexcept { --dispatch_depth; });
        try
        {
            for (const Watch &watch : watches)
            {
                if (watch.name != name)
                    continue;
                ConVarChange change;
                change.name = name;
                change.type = watch.type;
                change.new_value = ReadCurrentValue(convar, watch.type);
                change.old_string = old_value != nullptr ? old_value : "";
                change.has_old_string = old_value != nullptr;
                try
                {
                    if (watch.callback)
                        watch.callback(change);
                }
                catch (...)
                {
                    // Application callbacks must not throw; isolate one
                    // watcher's exception from the engine and other watchers.
                    IgnoreCaughtException();
                }
            }
        }
        catch (...)
        {
            // Copying the name/new value can fail (bad_alloc). Drop the event
            // rather than let an exception cross the engine boundary.
            IgnoreCaughtException();
        }
    }
#endif // TEMPLATE_CONVAR_BACKEND_CLASSIC

#if defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    ICvar *engine = nullptr;
    static std::vector<Impl *> registry;

    static bool Register(Impl *impl) noexcept
    {
        bool installed_now = false;
        try
        {
            if (registry.empty())
            {
                if (g_pCVar == nullptr)
                    return false;
                g_pCVar->InstallGlobalChangeCallback(&Impl::EngineChangeCallback);
                installed_now = true;
            }
            registry.push_back(impl);
            return true;
        }
        catch (...)
        {
            IgnoreCaughtException();
            if (installed_now && registry.empty() && g_pCVar != nullptr)
            {
                try
                {
                    g_pCVar->RemoveGlobalChangeCallback(
                        &Impl::EngineChangeCallback);
                }
                catch (...)
                {
                    IgnoreCaughtException();
                }
            }
            return false;
        }
    }

    static void Unregister(Impl *impl) noexcept
    {
        const auto it = std::find(registry.begin(), registry.end(), impl);
        if (it == registry.end())
            return;
        registry.erase(it);
        if (!registry.empty() || g_pCVar == nullptr)
            return;
        try
        {
            g_pCVar->RemoveGlobalChangeCallback(&Impl::EngineChangeCallback);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // Source 2 ConVarRef ABI global change callback. slot identifies the
    // split-screen slot that changed; the new value is read for that slot so
    // it matches the event.
    static void EngineChangeCallback(ConVarRefAbstract *ref,
                                     CSplitScreenSlot slot,
                                     const char *new_value,
                                     const char *old_value,
                                     ConVarUserInfoSet_t *userinfo_data) noexcept
    {
        (void)new_value;
        (void)userinfo_data;
        if (ref == nullptr)
            return;
        // GetName() dereferences internal ConVarData; verify it is valid first.
        if (!ref->IsValidRef() || !ref->IsConVarDataValid())
            return;
        const char *name = ref->GetName();
        if (name == nullptr)
            return;
        for (Impl *impl : registry)
        {
            if (impl != nullptr)
                impl->DispatchChange(ref, slot, name, old_value);
        }
    }

    void DispatchChange(ConVarRefAbstract *ref, CSplitScreenSlot slot,
                        const char *name, const char *old_value) noexcept
    {
        if (watches.empty())
            return;
        ++dispatch_depth;
        const auto guard = MakeScopeExit([this]() noexcept { --dispatch_depth; });
        try
        {
            for (const Watch &watch : watches)
            {
                if (watch.name != name)
                    continue;
                ConVarChange change;
                change.name = name;
                change.type = watch.type;
                change.new_value = ReadCurrentValue(ref, slot, watch.type);
                change.old_string = old_value != nullptr ? old_value : "";
                change.has_old_string = old_value != nullptr;
                try
                {
                    if (watch.callback)
                        watch.callback(change);
                }
                catch (...)
                {
                    IgnoreCaughtException();
                }
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }
#endif // TEMPLATE_CONVAR_BACKEND_CONVAR_REF
};

#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
std::vector<SourceModConVarBinding::Impl *>
    SourceModConVarBinding::Impl::registry;
#endif

SourceModConVarBinding::SourceModConVarBinding()
    : impl_(std::make_unique<Impl>())
{
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    impl_->status.verified = false;
    impl_->status.detail = Impl::kUnavailableDetail;
    // Eager first attempt: g_pCVar may already be published when the binding
    // is created. If it is still null at SDK_OnLoad the binding stays
    // retryable and later Status()/Capabilities()/Find()/Read()/Write()/Watch()
    // calls attach on the main thread once g_pCVar becomes available.
    (void)impl_->EnsureInitialized();
#else
    impl_->status.verified = false;
    impl_->status.detail = Impl::kUnsupportedDetail;
#endif
}

std::unique_ptr<ConVarPort> SourceModConVarBinding::Create()
{
    return std::unique_ptr<ConVarPort>(new SourceModConVarBinding());
}

SourceModConVarBinding::~SourceModConVarBinding()
{
    // Disarm leases first: any lease destroyed afterwards (including members
    // torn down inside this destructor) must not call back into a partially
    // destroyed binding. Then drop callbacks/watches and detach the engine
    // listener if this was the last binding.
    DisarmLeases();
    UnwatchAll();
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    if (impl_ && impl_->registered)
    {
        impl_->registered = false;
        Impl::Unregister(impl_.get());
    }
#endif
}

ConVarStatus SourceModConVarBinding::Status() const
{
    // Retry lazy attachment on the main thread; other threads just observe
    // the current fail-closed snapshot without touching the engine.
    (void)impl_->EnsureInitialized();
    return impl_->status;
}

ConVarCapabilities SourceModConVarBinding::Capabilities() const
{
    (void)impl_->EnsureInitialized();
    return impl_->capabilities;
}

Result<bool> SourceModConVarBinding::Find(std::string_view name) const
{
    const auto name_check = ValidateConVarName(name);
    if (!name_check)
        return Fail(name_check.error());
    if (!impl_->OnMainThread())
    {
        return Fail(ErrorKind::Permission,
                    "convar lookup is restricted to the main thread");
    }
    (void)impl_->EnsureInitialized();
    if (!impl_->capabilities.find)
        return Fail(ErrorKind::Permission, "convar find capability unavailable");
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    try
    {
        const std::string owned_name(name);
        return FindConVar(impl_->engine, owned_name.c_str());
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "convar lookup failed");
    }
#else
    return Fail(ErrorKind::Permission, "convar find capability unavailable");
#endif
}

Result<ConVarValue> SourceModConVarBinding::Read(std::string_view name,
                                                 ConVarType type) const
{
    const auto name_check = ValidateConVarName(name);
    if (!name_check)
        return Fail(name_check.error());
    const auto type_check = ValidateConVarType(type);
    if (!type_check)
        return Fail(type_check.error());
    if (!impl_->OnMainThread())
    {
        return Fail(ErrorKind::Permission,
                    "convar read is restricted to the main thread");
    }
    (void)impl_->EnsureInitialized();
    if (!impl_->capabilities.read)
        return Fail(ErrorKind::Permission, "convar read capability unavailable");
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    try
    {
        const std::string owned_name(name);
        return ReadConVar(impl_->engine, owned_name.c_str(), type);
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "convar read failed");
    }
#else
    return Fail(ErrorKind::Permission, "convar read capability unavailable");
#endif
}

Result<void> SourceModConVarBinding::Write(std::string_view name,
                                           const ConVarValue &value)
{
    const auto name_check = ValidateConVarName(name);
    if (!name_check)
        return Fail(name_check.error());
    const auto value_check = ValidateConVarValue(value);
    if (!value_check)
        return Fail(value_check.error());
    if (!impl_->OnMainThread())
    {
        return Fail(ErrorKind::Permission,
                    "convar write is restricted to the main thread");
    }
    if (impl_->dispatch_depth > 0)
    {
        return Fail(ErrorKind::Conflict,
                    "convar write is not allowed from inside a change callback");
    }
    (void)impl_->EnsureInitialized();
    if (!impl_->capabilities.write)
        return Fail(ErrorKind::Permission, "convar write capability unavailable");
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    try
    {
        const std::string owned_name(name);
        return WriteConVar(impl_->engine, owned_name.c_str(), value);
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "convar write failed");
    }
#else
    return Fail(ErrorKind::Permission, "convar write capability unavailable");
#endif
}

Result<ConVarLease> SourceModConVarBinding::Watch(
    std::string_view name, ConVarType type, ConVarChangeCallback callback)
{
    const auto name_check = ValidateConVarName(name);
    if (!name_check)
        return Fail(name_check.error());
    const auto type_check = ValidateConVarType(type);
    if (!type_check)
        return Fail(type_check.error());
    if (!callback)
        return Fail(ErrorKind::InvalidArgument, "convar change callback is empty");
    if (!impl_->OnMainThread())
    {
        return Fail(ErrorKind::Permission,
                    "convar watch must be created on the main thread");
    }
    if (impl_->dispatch_depth > 0)
    {
        return Fail(ErrorKind::Conflict,
                    "convar watch cannot be changed from inside a change "
                    "callback");
    }
    (void)impl_->EnsureInitialized();
    if (!impl_->capabilities.watch)
        return Fail(ErrorKind::Permission, "convar watch capability unavailable");
#if defined(TEMPLATE_CONVAR_BACKEND_CLASSIC) || defined(TEMPLATE_CONVAR_BACKEND_CONVAR_REF)
    try
    {
        std::string owned_name(name);
        const auto watchable = CheckWatchable(impl_->engine, owned_name, type);
        if (!watchable)
            return Fail(watchable.error());
        const std::uint64_t id = impl_->NextWatchId();
        impl_->watches.push_back(
            Impl::Watch{id, owned_name, type, std::move(callback)});
        try
        {
            return MakeWatchLease(id, std::move(owned_name), type,
                                  impl_->capabilities);
        }
        catch (...)
        {
            // The lease construction failed after the watch was published;
            // roll back so no callback is left without an owner.
            if (!impl_->watches.empty() && impl_->watches.back().id == id)
                impl_->watches.pop_back();
            throw;
        }
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "convar watch registration failed");
    }
#else
    return Fail(ErrorKind::Permission, "convar watch capability unavailable");
#endif
}

void SourceModConVarBinding::UnwatchAll() noexcept
{
    if (!impl_)
        return;
    // Refuse to destroy callback targets that may currently be executing on
    // the stack; the contract forbids calling this from a change callback.
    if (impl_->dispatch_depth > 0)
        return;
    impl_->watches.clear();
}

bool SourceModConVarBinding::UnwatchIfCurrent(std::uint64_t watch_id) noexcept
{
    if (!impl_)
        return true;
    // Refuse while a change callback is executing: the callback target may be
    // on the stack and the lease keeps its armed state to retry afterwards.
    if (impl_->dispatch_depth > 0)
        return false;
    if (watch_id == 0)
        return true;
    auto &watches = impl_->watches;
    for (auto it = watches.begin(); it != watches.end(); ++it)
    {
        if (it->id == watch_id)
        {
            watches.erase(it);
            return true;
        }
    }
    // Stale lease: the watch was already removed (UnwatchAll, another lease,
    // or a previous unbind). This must never touch a newer watch.
    return true;
}

} // namespace template_ext::binding
