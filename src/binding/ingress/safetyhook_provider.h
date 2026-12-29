#pragma once

// SafetyHookProvider: typed inline Intercept provider for EngineIngress.
//
// Scope
// -----
// * Only explicitly declared typed inline signatures are supported. The
//   primary TypedInlineHook<Signature> template is intentionally undefined;
//   this phase ships three fixed signatures, all ordinary C++ function pointer
//   types using the platform's default System V calling convention:
//     - std::uint64_t(std::uint64_t, std::uint64_t), alias
//       TypedInlineU64U64Signature;
//     - std::uint32_t(std::uint32_t, std::uint32_t), alias
//       TypedInlineU32U32Signature;
//     - void(const void*, const void*), alias TypedInlineVoidPtrPtrSignature
//       (the Linux i386 C++ member-function ABI passes `this` as the first
//       stack argument, matching this free-function pointer signature).
//   There is no arbitrary-signature runtime JIT, varargs or mid-function hook
//   support, and every hook point is a single typed inline detour installed on
//   explicit request.
// * The provider reports exactly one capability: (event_kind, Intercept,
//   synchronous=true) for the event kind bound at Create(). It never reports
//   Observe; deferred and zero-hook delivery stay with other providers.
// * Supported on Linux x86_64 and Linux x86 32-bit (i386) with the prebuilt
//   SafetyHook/Zydis static archives (lib/linux64 and lib/linux32). Both typed
//   signatures are implemented and verified on both architectures.
//   IsSafetyHookPlatformSupported() is false on every other target and
//   Create() returns ErrorKind::Permission there. This header itself is free
//   of hook-library headers and types; only safetyhook_provider.cpp includes
//   SafetyHook.
//
// Detour slots and lifetime
// -------------------------
// * Every live provider owns one slot of a process-wide fixed registry with
//   kSafetyHookProviderMaxSlots entries. Each slot has its own compile-time
//   static detour destination (a plain function pointer), so the hooked call
//   path performs no allocation, takes no lock, uses no atomics and throws
//   nothing. The detour reads only the slot record (trampoline address, sink,
//   token, event kind, source, sequence); it never dereferences the provider.
// * A slot, its target address and its HookPointId are claimed from Create()
//   until the provider is destroyed. Creating a second live provider for the
//   same target address or the same hook point, or beyond the slot capacity,
//   fails with ErrorKind::Conflict (first provider untouched). Destroying a
//   provider releases its slot so a later Create() for the same target/hook
//   point succeeds. Only one provider can therefore own a given target at a
//   time, which rules out stacked/duplicate inline hooks on one function.
// * Callers must serialise Status/Capabilities/Install/Uninstall and all
//   target calls on the owning main thread (the IngressRuntime contract). The
//   provider uses no locks or atomics. In particular the hooked function must
//   not be executing on another thread while Install, Uninstall or provider
//   destruction patches or restores its bytes.
// * Uninstall and the destructor restore the original function. After a
//   successful Uninstall the slot no longer holds a sink, and the destructor
//   clears the whole slot record, so no sink is reachable from the detour
//   after the provider is gone. Targeted function calls between teardown and
//   reinstalment go straight to the restored original function.
//
// Event mapping
// -------------
// * Each detour invocation calls the install's sink synchronously with:
//     token      = HookToken of the current install
//     kind       = event kind bound at Create()
//     mode       = IngressMode::Intercept
//     source     = source id from the config (diagnostic only, default 0)
//     sequence   = 1, 2, 3, ... per install (reset by Install)
//     arg_count  = 2, args = {a, b} for the U64/U32 signatures;
//                  arg_count = 0, args all zero for the void pointer signature
//     data_size  = 0, data = all zero bytes
//   For the U64 signature a and b are the original 64-bit values. For the U32
//   signature they are zero-extended to uint64_t: args[0] = uint64_t(a),
//   args[1] = uint64_t(b), args[2] = args[3] = 0. No pointer into engine or
//   stack memory is stored in the event. For the void pointer signature the
//   original pointer arguments are forwarded to the original trampoline
//   unchanged, but they are deliberately never placed in the event: the event
//   is self-contained (no engine or stack pointers) and carries only token,
//   kind, mode, source and sequence.
// * Verdict handling (handlers run first, then the original when required):
//     Ignore    - call the original trampoline with the original typed
//                 arguments and return its result.
//     Override  - call the original trampoline with the original typed
//                 arguments (its side effects happen) and return
//                 IngressVerdict::result converted to the signature's Return
//                 type instead of the original result: the U64 signature
//                 returns the full 64 bits unchanged; the U32 signature
//                 returns static_cast<std::uint32_t>(result), i.e. the low 32
//                 bits, dropping the upper 32 bits of IngressVerdict::result.
//     Supercede - do not call the original trampoline; return
//                 IngressVerdict::result with the same Return conversion as
//                 Override (full 64 bits for U64, low 32 bits for U32).
//     For the void pointer signature there is no return value to replace:
//     Ignore calls the original with the original pointers; Override also
//     calls the original (its side effects happen) and ignores result;
//     Supercede skips the original and returns without a result.
//     Error (sink->Emit returned an Error), exception from the sink, or an
//     unknown decision value: fail closed as Ignore - call the original and
//     return its result. Nothing escapes into engine code.
//
// Header include contract: this header includes the private provider seam via
// "ingress/provider.h" (compile with the repository's src/runtime include
// directory) and is meant for binding-side code and its tests.

#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace template_ext::binding::ingress
{

// Compile-time description of one explicitly supported typed inline
// signature. Signature is a function pointer type. The primary template is
// deliberately left undefined: only the specialisations declared below can be
// instantiated, and adding a signature requires an explicit new declaration
// (and its typed detour table) rather than a generic runtime capsule.
template <typename Signature>
struct TypedInlineHook;

// 64-bit typed inline hook point:
//   std::uint64_t target(std::uint64_t a, std::uint64_t b)
// Linux x86_64 System V AMD64: a in RDI, b in RSI, result in RAX (full 64
// bits). Linux x86 32-bit System V i386: a and b on the stack (two 32-bit
// words each), result in EDX:EAX (full 64 bits).
template <>
struct TypedInlineHook<std::uint64_t (*)(std::uint64_t, std::uint64_t)>
{
    using Function = std::uint64_t (*)(std::uint64_t, std::uint64_t);
    using Return = std::uint64_t;
    using Argument = std::uint64_t;
    static constexpr std::size_t kArity = 2;
    static constexpr bool kExposeArguments = true;
    static constexpr const char* kName = "uint64(uint64, uint64)";
};

// 32-bit typed inline hook point:
//   std::uint32_t target(std::uint32_t a, std::uint32_t b)
// Linux x86_64 System V AMD64: a in EDI, b in ESI, result in EAX (the upper
// RAX bits are unspecified by the ABI and not observed by C++ callers).
// Linux x86 32-bit System V i386: a and b on the stack (one 32-bit word each),
// result in EAX.
template <>
struct TypedInlineHook<std::uint32_t (*)(std::uint32_t, std::uint32_t)>
{
    using Function = std::uint32_t (*)(std::uint32_t, std::uint32_t);
    using Return = std::uint32_t;
    using Argument = std::uint32_t;
    static constexpr std::size_t kArity = 2;
    static constexpr bool kExposeArguments = true;
    static constexpr const char* kName = "uint32(uint32, uint32)";
};

// Void-return pointer typed inline hook point:
//   void target(const void* self, const void* argument)
// Linux x86_64 System V AMD64: self in RDI, argument in RSI, no return value.
// Linux x86 32-bit System V i386: self and argument on the stack; the Linux
// i386 C++ member-function ABI passes `this` as the first stack argument,
// matching this free-function pointer signature; no return value.
// Pointer values are forwarded to the original trampoline but are never
// placed in IngressEvent (arg_count == 0, args all zero).
template <>
struct TypedInlineHook<void (*)(const void*, const void*)>
{
    using Function = void (*)(const void*, const void*);
    using Return = void;
    using Argument = const void*;
    static constexpr std::size_t kArity = 2;
    static constexpr bool kExposeArguments = false;
    static constexpr const char* kName = "void(const void*, const void*)";
};

// Convenience aliases naming the three supported signatures.
using TypedInlineU64U64Signature = std::uint64_t (*)(std::uint64_t, std::uint64_t);
using TypedInlineU32U32Signature = std::uint32_t (*)(std::uint32_t, std::uint32_t);
using TypedInlineVoidPtrPtrSignature = void (*)(const void*, const void*);

// Number of live providers the process-wide static detour slot registry can
// hold. Slots are claimed at Create() and released at provider destruction.
inline constexpr std::size_t kSafetyHookProviderMaxSlots = 8;

// True only where this provider is implemented and linkable: Linux x86_64 and
// Linux x86 32-bit (i386) with the prebuilt SafetyHook/Zydis static assets.
// Every other target gets false and never reports verified/available
// capabilities.
[[nodiscard]] constexpr bool IsSafetyHookPlatformSupported() noexcept
{
#if defined(__linux__) && (defined(__x86_64__) || defined(__i386__))
    return true;
#else
    return false;
#endif
}

// Construction-time binding of one typed inline hook point. The target
// function pointer has the exact signature type, so a mismatch is a compile
// error rather than a runtime reinterpretation.
template <typename Signature>
struct SafetyHookProviderConfig
{
    using Function = typename TypedInlineHook<Signature>::Function;

    // Hook point this provider serves. Non-zero; every Install/Uninstall
    // request for this provider must name the same hook point.
    HookPointId hook_point;

    // Event kind reported by Capabilities() and carried by every event.
    EventKind event_kind;

    // Address of the function to patch. Non-null readable executable code;
    // checked against the process memory map at Create() and again at
    // Install().
    Function target = nullptr;

    // Diagnostic value copied into IngressEvent::source (default 0).
    std::uint32_t source = 0;
};

template <typename Signature>
class SafetyHookProvider final : public ingress_detail::IIngressProvider
{
public:
    using Traits = TypedInlineHook<Signature>;
    using Function = typename Traits::Function;
    using Config = SafetyHookProviderConfig<Signature>;

    // Binds hook point, event kind, typed target address and source id, holds
    // the typed target and claims one static detour slot. Stable error
    // messages (ErrorKind in parentheses):
    //   "safetyhook provider is supported only on Linux x86 (32-bit or 64-bit)"
    //       (Permission)
    //   "safetyhook provider requires a non-null target function"
    //       (InvalidArgument)
    //   "safetyhook provider requires a valid hook point" (InvalidArgument)
    //   "safetyhook provider requires a valid event kind" (InvalidArgument)
    //   "safetyhook provider target is not readable executable code"
    //       (InvalidArgument)
    //   "safetyhook target address is already claimed by another live provider"
    //       (Conflict)
    //   "safetyhook hook point is already claimed by another live provider"
    //       (Conflict)
    //   "safetyhook provider slot table is full" (Conflict)
    //   "safetyhook provider creation failed with an exception" (Internal)
    // On every error path no slot, target or hook point remains claimed.
    [[nodiscard]] static Result<std::unique_ptr<SafetyHookProvider>> Create(const Config& config);

    SafetyHookProvider(const SafetyHookProvider&) = delete;
    SafetyHookProvider& operator=(const SafetyHookProvider&) = delete;
    SafetyHookProvider(SafetyHookProvider&&) = delete;
    SafetyHookProvider& operator=(SafetyHookProvider&&) = delete;
    ~SafetyHookProvider() override;

    // verified=true/available=true for every successfully created provider:
    // the target was validated and the detour slot is owned. Reports what the
    // provider can actually do; never synthesises capabilities. Other
    // platforms report verified=false/available=false.
    [[nodiscard]] IngressStatus Status() const override;

    // Always exactly one capability:
    //   {config.event_kind, IngressMode::Intercept, synchronous=true}.
    // Never reports Observe and never reports a second event kind.
    [[nodiscard]] std::vector<IngressCapability> Capabilities() const override;

    // Installs the typed inline hook for request.token and only then starts
    // delivery through request.sink. Validation order and stable errors
    // (ErrorKind in parentheses):
    //   "safetyhook provider is not configured" (Internal)
    //   "safetyhook provider is already installed" (Conflict; the existing
    //       install, its token and its sink remain untouched)
    //   "safetyhook install hook point does not match the configured hook point"
    //       (InvalidArgument)
    //   "safetyhook install requires a valid hook token for the configured hook
    //    point" (InvalidArgument)
    //   "safetyhook install requires an event sink" (InvalidArgument)
    //   "safetyhook install requires at least one capability"
    //       (InvalidArgument)
    //   "safetyhook provider does not offer the requested capability"
    //       (Permission; covers unknown kinds, Observe and synchronous=false)
    //   "safetyhook provider target is not readable executable code"
    //       (InvalidArgument)
    //   "safetyhook InlineHook::create failed: <REASON>" (Internal)
    //   "safetyhook InlineHook has no trampoline" (Internal)
    //   "safetyhook InlineHook::enable failed: <REASON>" (Internal)
    //   "safetyhook install failed with an exception" (Internal)
    // <REASON> is one of the SafetyHook InlineHook::Error names
    // (BAD_ALLOCATION, FAILED_TO_DECODE_INSTRUCTION,
    // SHORT_JUMP_IN_TRAMPOLINE, IP_RELATIVE_INSTRUCTION_OUT_OF_RANGE,
    // UNSUPPORTED_INSTRUCTION_IN_TRAMPOLINE, FAILED_TO_UNPROTECT,
    // NOT_ENOUGH_SPACE) or UNKNOWN. Any failure after InlineHook::create has
    // run resets that hook (restoring the original bytes) and clears the
    // dispatch state, so a failed Install leaves no hook and no sink; the
    // provider can be installed again later.
    [[nodiscard]] Result<void> Install(const ingress_detail::IngressProviderInstallRequest& request) override;

    // Disables and resets the inline hook only when request.token equals the
    // token of the current active install. HookToken carries the hook point,
    // session and install generation, so a token from another hook point can
    // never match. Any other token - never installed, already uninstalled,
    // stale, or an older generation - is an idempotent no-op success that
    // never tears down a newer install. On the matching token: SafetyHook
    // disable is called first; on success delivery stops immediately, the
    // trampoline is freed and the original function is restored. A disable
    // error leaves the install record (token, sink) in place, returns
    // Internal with message
    // "safetyhook InlineHook::disable failed: <REASON>" and is retryable with
    // the same token; "safetyhook InlineHook::disable threw an exception" is
    // likewise retryable.
    [[nodiscard]] Result<void> Uninstall(const ingress_detail::IngressProviderUninstallRequest& request) override;

private:
    struct Impl;
    explicit SafetyHookProvider(const Config& config);
    std::unique_ptr<Impl> impl_;
};

// Only the explicitly declared signatures are instantiated; their definitions
// (including the SafetyHook include) live in safetyhook_provider.cpp.
extern template class SafetyHookProvider<TypedInlineU64U64Signature>;
extern template class SafetyHookProvider<TypedInlineU32U32Signature>;
extern template class SafetyHookProvider<TypedInlineVoidPtrPtrSignature>;

// Read-only audit snapshot of one entry of the process-wide static detour
// slot registry. Intended for host tests/audits that must prove the dispatch
// record is fully cleared after Uninstall/destruction and that no sink stays
// reachable from the detour (no control-flow path of the provider calls this).
// Main-thread only, like the registry itself.
struct SafetyHookSlotAudit
{
    // Creation-time claim (released only when the provider is destroyed).
    bool claimed = false;
    std::uintptr_t target_address = 0;
    // Absent while the slot is unclaimed.
    std::optional<HookPointId> point;
    std::optional<EventKind> kind;
    std::uint32_t source = 0;
    std::uintptr_t detour = 0;

    // Install-time dispatch state.
    bool installed = false;
    std::uintptr_t original = 0;
    bool has_sink = false;
    std::optional<HookToken> token;
    std::uint64_t sequence = 0;
};

// Snapshot of all static slot records (creation-order indices are stable).
[[nodiscard]] std::array<SafetyHookSlotAudit, kSafetyHookProviderMaxSlots>
AuditSafetyHookSlots() noexcept;

} // namespace template_ext::binding::ingress
