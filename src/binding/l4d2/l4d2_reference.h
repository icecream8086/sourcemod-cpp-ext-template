#pragma once

// L4D2 reference binding: the first real inbound hook point.
//
// Hook point: CBaseEntity::TakeDamage(const CTakeDamageInfo&) in the L4D2
// Linux 32-bit server module `server_srv.so`.
//
// Real evidence (CPU-independent, from the L4D2 reference data):
//   * HL2SDK L4D2 game/server/baseentity.h (mounted SM 1.12 L4D2 SDK):
//       void CBaseEntity::TakeDamage(const CTakeDamageInfo& info);
//     Non-virtual, void return; OnTakeDamage (line 883) is the virtual int
//     hook and needs a real CBaseEntity instance, which is why the reference
//     uses the non-virtual symbol-backed entry instead.
//   * Real SourceMod 1.12 L4D2 gamedata l4d2_resolve_collision.txt:87-92:
//       "CBaseEntity::TakeDamage"
//       { "library" "server"
//         "linux" "@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo" ... }
//   * Real L4D2 32-bit server_srv.so (BuildID
//     63d548cd906cf59fea09cf23d729b56d92467d0e, sha256
//     c59ebc75b3cfcb3b6b057aea3bb04131b90258b13dc0ce8968e7deff599c9270):
//     `005f53d0 t _ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo` (FUNC,
//     local in .symtab; not in .dynsym), prologue reads `this` from [ebp+8]
//     and `info` from [ebp+0xc].
//
// Linux i386 C++ ABI: the non-static member function is called like a free
// function with the implicit `this` pointer as the first stack argument, so
// on i386 it matches `void target(const void* self, const void* info)` and on
// x86_64 `this`/info are in RDI/RSI. The typed provider exposes that exact
// signature as TypedInlineVoidPtrPtrSignature. Pointer arguments stay local
// to the detour/thunk: they are forwarded unchanged to the original
// trampoline and never placed into IngressEvent, which remains self-contained
// (arg_count == 0, args all zero).
//
// Platform restriction: only Linux i386 (32-bit, 4-byte pointers). Every
// other host fails closed with ErrorKind::Permission before touching the
// environment or installing a hook. The gamedata parser/ELF helpers are
// host-independent for offline verification.
//
// Fail-closed preparation order (PrepareL4D2TakeDamageHook):
//   1. platform gate (Linux i386 only);
//   2. exact 40-hex expected BuildID validation (empty, wrong length,
//      non-hex and all-identical placeholders rejected);
//   3. L4D2 gamedata validation: game left4dead2, exact hook signature name,
//      library "server", exact reference Linux symbol from the parsed file;
//   4. environment FindServerModule() -> loaded server module + BuildID;
//   5. BuildID gate against the configured expected BuildID (resolver is not
//      called when this fails);
//   6. environment ResolveServerSymbol() with the mangled symbol (without '@');
//   7. /proc/self/maps readable+executable check;
//   8. SafetyHookProvider template Create() (validates again and claims a
//      slot; the hook is NOT patched until Runtime::Install()).
// Every failure leaves no hook, no sink and no claimed provider slot.
//
// Wiring into the real EngineIngress/IngressRuntime (main thread only):
//   auto gamedata_path = GamedataPath::From(".../template.ext.l4d2.txt");
//   auto gamedata = LoadL4D2GamedataFile(*gamedata_path);
//   auto expected = NormalizeL4D2ExpectedBuildId("<exact 40-hex BuildID of server_srv.so>");
//   L4D2TakeDamageConfig hook_config{*expected};
//   auto plan = PrepareL4D2TakeDamageHook(*gamedata, hook_config,
//                                         SystemL4D2Environment{});
//   auto runtime = plan ? MakeL4D2TakeDamageRuntime(std::move(*plan)) : nullptr;
//   auto lease = runtime->Install(MakeL4D2TakeDamageInstallRequest(session, &handler));
//   // ... target calls now deliver synchronous Damage/Intercept events ...
//   // Destroying/unbinding `lease` calls Uninstall(token) and restores the
//   // original bytes; the handler must outlive the lease.
//
// The expected BuildID is always supplied by the caller; this adapter never
// embeds a BuildID or target address and never installs a hook on its own.
// The reference binding is an independent static library and is not linked
// into template_ext/template_runtime by default.

#include "binding/ingress/safetyhook_provider.h"
#include "binding/l4d2/l4d2_elf.h"
#include "binding/l4d2/l4d2_gamedata.h"
#include "ingress/provider.h"
#include "template_ext/build_id.h"
#include "template_ext/engine_ingress.h"
#include "template_ext/lifetime.hpp"
#include "template_ext/path_types.h"
#include "template_ext/result.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace template_ext::binding::l4d2
{

using ingress::SafetyHookProvider;
using ingress::TypedInlineVoidPtrPtrSignature;

inline constexpr std::string_view kL4D2ReferenceGame = "left4dead2";
inline constexpr std::string_view kL4D2TakeDamageSignatureName = "CBaseEntity::TakeDamage";
inline constexpr std::string_view kL4D2TakeDamageLibrary = "server";
inline constexpr std::string_view kL4D2TakeDamageLinuxSignature =
    "@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo";
// Symbol name after stripping gamedata's leading '@' marker.
inline constexpr std::string_view kL4D2TakeDamageLinuxSymbol =
    "_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo";

// Reserved reference hook point and event kind for the L4D2 damage hook.
inline constexpr HookPointId kL4D2TakeDamageHookPoint = HookPointId::Valid(7001);
inline constexpr EventKind kL4D2TakeDamageEventKind = event_kinds::Damage;
inline constexpr IngressCapability kL4D2TakeDamageCapability{
    event_kinds::Damage, IngressMode::Intercept, true};

enum class L4D2HostPlatform : std::uint8_t
{
    LinuxI386 = 0,
    LinuxX86_64 = 1,
    Other = 2,
};

[[nodiscard]] constexpr L4D2HostPlatform CurrentL4D2HostPlatform() noexcept
{
#if defined(__linux__) && defined(__i386__) && defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 4
    return L4D2HostPlatform::LinuxI386;
#elif defined(__linux__) && defined(__x86_64__) && defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
    return L4D2HostPlatform::LinuxX86_64;
#else
    return L4D2HostPlatform::Other;
#endif
}

[[nodiscard]] constexpr bool IsL4D2SupportedPlatform(L4D2HostPlatform platform) noexcept
{
    return platform == L4D2HostPlatform::LinuxI386;
}

[[nodiscard]] constexpr bool IsL4D2ReferencePlatformSupported() noexcept
{
    return IsL4D2SupportedPlatform(CurrentL4D2HostPlatform());
}

// Raw-string boundary for a configured BuildID: parses an exact 40-hex value
// (case-insensitive input, lowercase output) and rejects empty, wrong-length,
// non-hex and all-identical placeholder values with the historical
// "l4d2 expected build id ..." InvalidArgument messages. The typed form is
// BuildId (see template_ext/build_id.h).
[[nodiscard]] Result<BuildId> NormalizeL4D2ExpectedBuildId(std::string_view expected_build_id);

// Typed BuildID gate. The actual value is optional because a loaded module
// without a GNU build-id note has no BuildId at all; malformed notes are
// rejected where the BuildId is constructed (FindServerModule /
// ReadL4D2ElfBuildId), so they never reach this gate as a string.
//   missing actual (nullopt) -> Permission "has no build id"
//   mismatch                 -> Permission "does not match"
//   exact match              -> Ok
[[nodiscard]] Result<void> VerifyL4D2ModuleBuildId(std::optional<BuildId> actual_build_id,
                                                   const BuildId& expected_build_id);

struct L4D2ServerModule
{
    ModulePath path;
    std::uintptr_t load_bias = 0;
    // Loaded module GNU BuildID; nullopt when the loaded module has no note
    // (the gate then fails closed).
    std::optional<BuildId> build_id;
};

// Injectable seam for offline/host verification. Real production wiring is
// SystemL4D2Environment below; tests supply a fake environment whose resolver
// returns a fixture function address and records call counts.
class L4D2Environment
{
public:
    virtual ~L4D2Environment() = default;
    L4D2Environment(const L4D2Environment&) = delete;
    L4D2Environment& operator=(const L4D2Environment&) = delete;

    [[nodiscard]] virtual Result<L4D2ServerModule> FindServerModule() const = 0;
    [[nodiscard]] virtual Result<std::uintptr_t>
    ResolveServerSymbol(const L4D2ServerModule& module, std::string_view linux_symbol) const = 0;

protected:
    L4D2Environment() = default;
};

// Real environment: locates the loaded `server_srv.so` via build_info.h
// (loaded-module program headers + GNU note BuildID), then resolves symbols
// from its ELF .symtab on disk. ResolveServerSymbol cross-checks the on-disk BuildID
// against the loaded module BuildID before returning load_bias + st_value.
// Never resolves or executes anything when the module/BuildID/file is missing.
class SystemL4D2Environment final : public L4D2Environment
{
public:
    [[nodiscard]] Result<L4D2ServerModule> FindServerModule() const override;
    [[nodiscard]] Result<std::uintptr_t>
    ResolveServerSymbol(const L4D2ServerModule& module, std::string_view linux_symbol) const override;
};

struct L4D2TakeDamageConfig
{
    // Required BuildID of the target server_srv.so. BuildId has no default
    // state and this config is an aggregate without a default constructor:
    // initialize it as {build_id} or {build_id, source}. No built-in known
    // BuildID: an unknown build is always fail-closed.
    BuildId expected_build_id;
    // Diagnostic value copied into IngressEvent::source (default 0).
    std::uint32_t source = 0;
};

using L4D2TakeDamageProvider = SafetyHookProvider<TypedInlineVoidPtrPtrSignature>;

// Successful preparation: the typed provider is created and its target/slot
// claimed, but no inline detour is patched until Runtime::Install().
struct L4D2PreparedTakeDamage
{
    std::unique_ptr<L4D2TakeDamageProvider> provider;
    std::uintptr_t target_address = 0;
    BuildId build_id;

    L4D2PreparedTakeDamage(std::unique_ptr<L4D2TakeDamageProvider> provider_,
                           std::uintptr_t target_address_, BuildId build_id_) noexcept
        : provider(std::move(provider_)), target_address(target_address_), build_id(build_id_)
    {
    }
    L4D2PreparedTakeDamage(L4D2PreparedTakeDamage&&) noexcept = default;
    L4D2PreparedTakeDamage& operator=(L4D2PreparedTakeDamage&&) noexcept = default;
    L4D2PreparedTakeDamage(const L4D2PreparedTakeDamage&) = delete;
    L4D2PreparedTakeDamage& operator=(const L4D2PreparedTakeDamage&) = delete;
    ~L4D2PreparedTakeDamage() = default;
};

[[nodiscard]] Result<L4D2PreparedTakeDamage>
PrepareL4D2TakeDamageHook(const L4D2Gamedata& gamedata, const L4D2TakeDamageConfig& config,
                          const L4D2Environment& environment);

[[nodiscard]] Result<L4D2PreparedTakeDamage>
PrepareL4D2TakeDamageHookFromFile(const GamedataPath& gamedata_path,
                                  const L4D2TakeDamageConfig& config,
                                  const L4D2Environment& environment);

// Transfers the prepared provider into a new real IngressRuntime. The caller
// installs with MakeL4D2TakeDamageInstallRequest() on the owning main thread.
[[nodiscard]] std::unique_ptr<IngressRuntime>
MakeL4D2TakeDamageRuntime(L4D2PreparedTakeDamage prepared, IngressRuntimeConfig config = {});

[[nodiscard]] IngressInstallRequest
MakeL4D2TakeDamageInstallRequest(SessionGeneration session, IngressHandler* handler) noexcept;

} // namespace template_ext::binding::l4d2
