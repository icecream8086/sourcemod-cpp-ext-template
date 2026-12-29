// SafetyHook-backed typed inline Intercept provider.
//
// This is the only translation unit that includes the hook library; the
// public ingress port (include/template_ext/engine_ingress.h), the private
// provider seam and safetyhook_provider.h stay free of hook types and
// libraries. The prebuilt SafetyHook/Zydis archives are linked statically by
// the binding target; no extra runtime shared object is introduced.
//
// Expected-header ordering: SafetyHook's headers include the SDK's bundled
// <expected.hpp>, which defines TL_EXPECTED_HPP and (in C++23 mode) aliases
// std::expected to tl::expected. The repository's third_party tl/expected.hpp
// uses the same include guard, so the SDK header must be seen first here;
// otherwise SafetyHook's std::expected would not exist. This TU therefore
// uses the SDK's tl::expected; every other repository TU keeps using the
// repository's tl/expected.hpp. The two header versions have identical
// storage layout, so Result<T> values sent through the IIngressProvider seam
// remain binary compatible in practice. (The archive itself was compiled
// against the SDK header, which is exactly what the order below selects.)
#include <safetyhook.hpp>

#include "binding/ingress/safetyhook_provider.h"
#include "template_ext/ignore_exception.h"

#if !defined(__linux__) || !(defined(__x86_64__) || defined(__i386__))
#error "SafetyHookProvider is implemented only for Linux x86 (32-bit or 64-bit) with the prebuilt SafetyHook/Zydis static assets"
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ios>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>

namespace template_ext::binding::ingress
{
namespace
{

using U64Signature = TypedInlineU64U64Signature;
using U32Signature = TypedInlineU32U32Signature;
using VoidPtrPtrSignature = TypedInlineVoidPtrPtrSignature;

// One entry of the process-wide fixed detour registry. All fields are read
// and written only on the owning main thread (the IngressRuntime contract);
// no locks or atomics are used.
//
// Claim fields exist from Create() until provider destruction.
// Dispatch fields exist between a successful Install() and successful
// Uninstall()/destruction and are the only fields the detour reads besides
// the compile-time detour address.
struct Slot
{
    // Creation-time claim (released only when the provider is destroyed).
    bool claimed = false;
    std::uintptr_t target_address = 0;
    // Absent while the slot is unclaimed; ClaimSlot() fills both.
    std::optional<HookPointId> point;
    std::optional<EventKind> kind;
    std::uint32_t source = 0;
    // Address of the compile-time detour destination for the typed signature
    // the claiming provider was instantiated with (U64 or U32). Function
    // pointers are stored as sufficiently large integers and cast back to the
    // exact same pointer type by the matching detour.
    std::uintptr_t detour = 0;

    // Install-time dispatch state.
    bool installed = false;
    std::uintptr_t original = 0;   // SafetyHook trampoline for the target
    ingress_detail::IIngressEventSink* sink = nullptr;
    // Absent while no install is dispatching (0 is never a valid token).
    // optional<> keeps the dispatch record clearable without assuming a
    // default-constructible HookToken.
    std::optional<HookToken> token;
    std::uint64_t sequence = 0;
};

std::array<Slot, kSafetyHookProviderMaxSlots> g_slots{};

// Clears only the install-time dispatch state; the creation-time claim stays
// with the provider until it is destroyed.
void ClearDispatch(Slot& slot) noexcept
{
    slot.installed = false;
    slot.original = 0;
    slot.sink = nullptr;
    slot.token.reset();
    slot.sequence = 0;
}

// Shared dispatch body for one installed hook point, typed by the explicitly
// declared signature of the owning provider. It must be callable with the
// target's exact signature and must never allocate, lock or throw into engine
// code. Only the static slot record is consulted; the provider object is never
// dereferenced here, so a destroyed provider cannot be touched through a stale
// detour. The slot's stored trampoline and detour always belong to the same
// signature because the slot is claimed by one SafetyHookProvider<Signature>
// instantiation and released only when that provider is destroyed.
template <typename Signature>
typename TypedInlineHook<Signature>::Return DispatchSlot(
    Slot& slot, typename TypedInlineHook<Signature>::Argument a,
    typename TypedInlineHook<Signature>::Argument b) noexcept
{
    using Traits = TypedInlineHook<Signature>;
    using Return = typename Traits::Return;

    const Signature original = reinterpret_cast<Signature>(slot.original);
    const auto call_original = [&]() -> Return
    {
        if (original == nullptr)
        {
            // Defensive only: a slot always records its trampoline before the
            // hook is enabled, and clears it after the hook has been reset.
            if constexpr (std::is_void_v<Return>)
            {
                return;
            }
            else
            {
                return static_cast<Return>(0);
            }
        }
        if constexpr (std::is_void_v<Return>)
        {
            original(a, b);
        }
        else
        {
            return original(a, b);
        }
    };
    if (original == nullptr)
    {
        return call_original();
    }
    ingress_detail::IIngressEventSink* const sink = slot.sink;
    const std::optional<HookToken>& token = slot.token;
    const std::optional<EventKind>& kind = slot.kind;
    if (!slot.installed || sink == nullptr || !token.has_value() ||
        !kind.has_value())
    {
        // No active install (disabled by Uninstall or provider teardown):
        // fall back to the original function without touching any sink.
        return call_original();
    }

    ++slot.sequence;
    IngressEvent event{*token, *kind, IngressMode::Intercept};
    event.source = slot.source;
    event.sequence = slot.sequence;
    // U64 arguments pass through unchanged; U32 arguments are zero-extended
    // to uint64_t (never sign-extended). The void pointer signature forwards
    // its pointers to the trampoline but never exposes engine/stack pointers
    // through the self-contained event envelope.
    if constexpr (Traits::kExposeArguments)
    {
        event.arg_count = 2;
        event.args = {static_cast<std::uint64_t>(a), static_cast<std::uint64_t>(b),
                      std::uint64_t{0}, std::uint64_t{0}};
    }
    else
    {
        event.arg_count = 0;
        event.args = {std::uint64_t{0}, std::uint64_t{0}, std::uint64_t{0},
                      std::uint64_t{0}};
    }
    event.data_size = 0;

    bool have_verdict = false;
    IngressVerdict verdict{};
    try
    {
        const Result<IngressVerdict> emitted = sink->Emit(event);
        if (emitted)
        {
            verdict = *emitted;
            have_verdict = true;
        }
    }
    catch (...)
    {
        // Nothing from the sink may unwind into engine code; fail closed.
        have_verdict = false;
    }
    if (!have_verdict)
    {
        return call_original();
    }

    switch (verdict.decision)
    {
    case IngressDecision::Ignore:
        break;
    case IngressDecision::Override:
        if constexpr (std::is_void_v<Return>)
        {
            // No return value exists to replace; the original still runs.
            original(a, b);
            return;
        }
        // The original still runs (its side effects happen) but its result is
        // replaced by the handler-supplied value converted to the signature's
        // Return type (full 64 bits for U64, low 32 bits for U32).
        (void)original(a, b);
        return static_cast<Return>(verdict.result);
    case IngressDecision::Supercede:
        if constexpr (std::is_void_v<Return>)
        {
            // The original is skipped entirely; there is no return value.
            return;
        }
        // The original is skipped entirely.
        return static_cast<Return>(verdict.result);
    }
    // Unknown decision value: fail closed as Ignore.
    return call_original();
}

// One static detour destination per slot. The function has the exact typed
// signature, so SafetyHook's InlineHook::original<Function>() and this
// destination agree on the calling convention and argument/return widths.
template <typename Signature, std::size_t SlotIndex>
typename TypedInlineHook<Signature>::Return TypedInlineDetour(
    typename TypedInlineHook<Signature>::Argument a,
    typename TypedInlineHook<Signature>::Argument b) noexcept
{
    return DispatchSlot<Signature>(std::get<SlotIndex>(g_slots), a, b);
}

// Maps the address of one registry entry back to its compile-time detour
// destination (for the signature of the claiming provider) without runtime
// indexing into the slot table.
template <typename Signature, std::size_t SlotIndex>
[[nodiscard]] Signature DetourForSlot(const Slot* slot) noexcept
{
    if (slot == &std::get<SlotIndex>(g_slots))
    {
        return &TypedInlineDetour<Signature, SlotIndex>;
    }
    if constexpr (SlotIndex + 1 < kSafetyHookProviderMaxSlots)
    {
        return DetourForSlot<Signature, SlotIndex + 1>(slot);
    }
    return nullptr;
}

// Probes the target before it is handed to Zydis: decoding an unmapped or
// non-readable address would fault inside the decoder, and a non-executable
// page cannot be a function entry point. Parses /proc/self/maps directly
// instead of using the archive's vm_is_readable/vm_is_executable helpers:
// in the prebuilt archive those helpers report mapped data pages as
// executable and unmapped addresses as readable/executable, so they cannot
// reject a bad hook address. This runs only on the slow path (Create and
// Install), never from the detour.
template <typename Signature>
[[nodiscard]] bool IsReadableExecutable(Signature target) noexcept
{
    if (target == nullptr)
    {
        return false;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(target);
    if (address == 0)
    {
        return false;
    }
    try
    {
        std::ifstream maps("/proc/self/maps");
        if (!maps.is_open())
        {
            return false;
        }
        std::string line;
        while (std::getline(maps, line))
        {
            // Format: start-end perms offset dev inode [pathname].
            std::istringstream stream(line);
            std::uintptr_t start = 0;
            std::uintptr_t end = 0;
            char dash = '\0';
            std::string perms;
            if (!(stream >> std::hex >> start >> dash >> end >> perms))
            {
                continue;
            }
            if (dash != '-' || address < start || address >= end)
            {
                continue;
            }
            // r-xp / rwxp are hookable; ---p, rw-p, --xp etc. are not.
            return perms.size() >= 4 && perms.at(0) == 'r' && perms.at(2) == 'x';
        }
        return false;
    }
    catch (...)
    {
        return false;
    }
}

[[nodiscard]] const char* InlineHookErrorName(const safetyhook::InlineHook::Error& error) noexcept
{
    switch (error.type)
    {
    case safetyhook::InlineHook::Error::BAD_ALLOCATION:
        return "BAD_ALLOCATION";
    case safetyhook::InlineHook::Error::FAILED_TO_DECODE_INSTRUCTION:
        return "FAILED_TO_DECODE_INSTRUCTION";
    case safetyhook::InlineHook::Error::SHORT_JUMP_IN_TRAMPOLINE:
        return "SHORT_JUMP_IN_TRAMPOLINE";
    case safetyhook::InlineHook::Error::IP_RELATIVE_INSTRUCTION_OUT_OF_RANGE:
        return "IP_RELATIVE_INSTRUCTION_OUT_OF_RANGE";
    case safetyhook::InlineHook::Error::UNSUPPORTED_INSTRUCTION_IN_TRAMPOLINE:
        return "UNSUPPORTED_INSTRUCTION_IN_TRAMPOLINE";
    case safetyhook::InlineHook::Error::FAILED_TO_UNPROTECT:
        return "FAILED_TO_UNPROTECT";
    case safetyhook::InlineHook::Error::NOT_ENOUGH_SPACE:
        return "NOT_ENOUGH_SPACE";
    }
    return "UNKNOWN";
}

// Claims one free slot for a live provider after checking, over every live
// provider, that neither the target address nor the hook point is already
// owned. Returns the claimed slot or a Conflict error; on error nothing is
// modified.
template <typename Signature>
[[nodiscard]] Result<Slot*> ClaimSlot(HookPointId point, Signature target, EventKind kind, std::uint32_t source)
{
    const auto target_address = reinterpret_cast<std::uintptr_t>(target);
    Slot* free_slot = nullptr;
    for (Slot& slot : g_slots)
    {
        if (!slot.claimed)
        {
            if (free_slot == nullptr)
            {
                free_slot = &slot;
            }
            continue;
        }
        if (slot.target_address == target_address)
        {
            return Fail(ErrorKind::Conflict, "safetyhook target address is already claimed by another live provider");
        }
        if (slot.point == point)
        {
            return Fail(ErrorKind::Conflict, "safetyhook hook point is already claimed by another live provider");
        }
    }
    if (free_slot == nullptr)
    {
        return Fail(ErrorKind::Conflict, "safetyhook provider slot table is full");
    }
    const Signature detour = DetourForSlot<Signature, 0>(free_slot);
    if (detour == nullptr)
    {
        return Fail(ErrorKind::Internal, "safetyhook provider slot table is inconsistent");
    }
    *free_slot = Slot{};
    free_slot->claimed = true;
    free_slot->target_address = target_address;
    free_slot->point = point;
    free_slot->kind = kind;
    free_slot->source = source;
    free_slot->detour = reinterpret_cast<std::uintptr_t>(detour);
    return free_slot;
}

} // namespace

template <typename Signature>
struct SafetyHookProvider<Signature>::Impl
{
    explicit Impl(const Config& config) noexcept
        : hook_point(config.hook_point), event_kind(config.event_kind), target(config.target), source(config.source)
    {
    }

    ~Impl() noexcept
    {
        // Best-effort teardown; no error can be reported here and nothing may
        // throw. Stop delivery before touching the hook so the detour can
        // never reach a sink that belonged to a destroyed runtime. While the
        // target is still patched the detour would keep falling back to the
        // recorded trampoline. Then disable the hook (restores the original
        // bytes) and free the trampoline, and finally release the whole slot
        // so a later Create() can reuse it.
        if (slot != nullptr)
        {
            slot->installed = false;
            slot->sink = nullptr;
        }
        try
        {
            hook.reset();
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
        if (slot != nullptr)
        {
            *slot = Slot{};
            slot = nullptr;
        }
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    HookPointId hook_point;
    EventKind event_kind;
    Function target = nullptr;
    std::uint32_t source = 0;
    Slot* slot = nullptr;
    safetyhook::InlineHook hook{};
    bool installed = false;
    std::optional<HookToken> installed_token;
};

template <typename Signature>
SafetyHookProvider<Signature>::SafetyHookProvider(const Config& config)
    : impl_(std::make_unique<Impl>(config))
{
}

template <typename Signature>
SafetyHookProvider<Signature>::~SafetyHookProvider() = default;

template <typename Signature>
auto SafetyHookProvider<Signature>::Create(const Config& config)
    -> Result<std::unique_ptr<SafetyHookProvider<Signature>>>
{
    if (!IsSafetyHookPlatformSupported())
    {
        return Fail(ErrorKind::Permission, "safetyhook provider is supported only on Linux x86 (32-bit or 64-bit)");
    }
    if (config.target == nullptr)
    {
        return Fail(ErrorKind::InvalidArgument, "safetyhook provider requires a non-null target function");
    }
    if (config.hook_point.value() == 0)
    {
        return Fail(ErrorKind::InvalidArgument, "safetyhook provider requires a valid hook point");
    }
    if (config.event_kind.value() == 0)
    {
        return Fail(ErrorKind::InvalidArgument, "safetyhook provider requires a valid event kind");
    }
    if (!IsReadableExecutable(config.target))
    {
        return Fail(ErrorKind::InvalidArgument, "safetyhook provider target is not readable executable code");
    }
    try
    {
        std::unique_ptr<SafetyHookProvider> provider(new SafetyHookProvider(config));
        Result<Slot*> claimed =
            ClaimSlot<Signature>(config.hook_point, config.target, config.event_kind, config.source);
        if (!claimed)
        {
            return Fail(claimed.error());
        }
        provider->impl_->slot = *claimed;
        return provider;
    }
    catch (...)
    {
        // No slot has been claimed if anything above threw; the partially
        // built provider is destroyed by unwinding without touching a slot.
        return Fail(ErrorKind::Internal, "safetyhook provider creation failed with an exception");
    }
}

template <typename Signature>
IngressStatus SafetyHookProvider<Signature>::Status() const
{
    if (!IsSafetyHookPlatformSupported())
    {
        return IngressStatus{false, false, "safetyhook provider is supported only on Linux x86 (32-bit or 64-bit)"};
    }
    const Impl* const impl = impl_.get();
    if (impl == nullptr || impl->slot == nullptr || impl->target == nullptr)
    {
        return IngressStatus{false, false, "safetyhook provider is not configured"};
    }
    return IngressStatus{true, true, "safetyhook typed inline provider ready"};
}

template <typename Signature>
std::vector<IngressCapability> SafetyHookProvider<Signature>::Capabilities() const
{
    std::vector<IngressCapability> capabilities;
    const Impl* const impl = impl_.get();
    if (IsSafetyHookPlatformSupported() && impl != nullptr && impl->slot != nullptr &&
        impl->event_kind.value() != 0)
    {
        capabilities.push_back(IngressCapability{impl->event_kind, IngressMode::Intercept, true});
    }
    return capabilities;
}

template <typename Signature>
Result<void> SafetyHookProvider<Signature>::Install(const ingress_detail::IngressProviderInstallRequest& request)
{
    if (!IsSafetyHookPlatformSupported())
    {
        return Fail(ErrorKind::Permission, "safetyhook provider is supported only on Linux x86 (32-bit or 64-bit)");
    }
    Impl& impl = *impl_;
    if (impl.slot == nullptr || impl.target == nullptr)
    {
        return Fail(ErrorKind::Internal, "safetyhook provider is not configured");
    }
    if (impl.installed)
    {
        // Duplicate installs never disturb the live token, sink or hook.
        return Fail(ErrorKind::Conflict, "safetyhook provider is already installed");
    }
    if (request.hook_point.value() == 0 || !(request.hook_point == impl.hook_point))
    {
        return Fail(ErrorKind::InvalidArgument,
                    "safetyhook install hook point does not match the configured hook point");
    }
    if (request.token.point.value() == 0 || request.token.session.value() == 0 ||
        request.token.install.value() == 0 || !(request.token.point == impl.hook_point))
    {
        return Fail(ErrorKind::InvalidArgument,
                    "safetyhook install requires a valid hook token for the configured hook point");
    }
    if (request.sink == nullptr)
    {
        return Fail(ErrorKind::InvalidArgument, "safetyhook install requires an event sink");
    }
    if (request.capabilities.empty())
    {
        return Fail(ErrorKind::InvalidArgument, "safetyhook install requires at least one capability");
    }
    const IngressCapability supported{impl.event_kind, IngressMode::Intercept, true};
    for (const IngressCapability& capability : request.capabilities)
    {
        if (!(capability == supported))
        {
            // Exact capability match only: no other kind, no Observe and no
            // asynchronous Intercept can be installed through this provider.
            return Fail(ErrorKind::Permission, "safetyhook provider does not offer the requested capability");
        }
    }
    if (!IsReadableExecutable(impl.target))
    {
        return Fail(ErrorKind::InvalidArgument, "safetyhook provider target is not readable executable code");
    }

    try
    {
        auto created = safetyhook::InlineHook::create(impl.target,
                                                     reinterpret_cast<void*>(impl.slot->detour),
                                                     safetyhook::InlineHook::StartDisabled);
        if (!created)
        {
            // create() cleans up its own trampoline on failure; the slot and
            // provider stay untouched and uninstalled.
            return Fail(ErrorKind::Internal,
                        std::string("safetyhook InlineHook::create failed: ") +
                            InlineHookErrorName(created.error()));
        }
        safetyhook::InlineHook created_hook = std::move(*created);
        const Function original = created_hook.original<Function>();
        if (original == nullptr)
        {
            created_hook.reset();
            return Fail(ErrorKind::Internal, "safetyhook InlineHook has no trampoline");
        }

        // Publish the dispatch record before enabling, but keep installed
        // false: the detour only forwards to the sink once enable() has
        // returned success below.
        Slot& slot = *impl.slot;
        slot.installed = false;
        slot.original = reinterpret_cast<std::uintptr_t>(original);
        slot.sink = request.sink;
        slot.token = request.token;
        slot.kind = impl.event_kind;
        slot.source = impl.source;
        slot.sequence = 0;

        auto enabled = created_hook.enable();
        if (!enabled)
        {
            // Restore the original bytes and free the trampoline; no sink was
            // reachable and no dispatch state remains.
            created_hook.reset();
            ClearDispatch(slot);
            return Fail(ErrorKind::Internal,
                        std::string("safetyhook InlineHook::enable failed: ") +
                            InlineHookErrorName(enabled.error()));
        }

        impl.hook = std::move(created_hook);
        impl.installed = true;
        impl.installed_token = request.token;
        slot.installed = true;
        return {};
    }
    catch (...)
    {
        if (!impl.installed)
        {
            ClearDispatch(*impl.slot);
        }
        return Fail(ErrorKind::Internal, "safetyhook install failed with an exception");
    }
}

template <typename Signature>
Result<void> SafetyHookProvider<Signature>::Uninstall(const ingress_detail::IngressProviderUninstallRequest& request)
{
    Impl& impl = *impl_;
    if (impl.slot == nullptr || !impl.installed)
    {
        // Never installed, already uninstalled or torn down: idempotent no-op.
        return {};
    }
    if (!impl.installed_token.has_value() || !(request.token == *impl.installed_token))
    {
        // Stale, old or unknown token: no-op success. HookToken carries the
        // hook point, session and install generation, so a token from another
        // hook point can never match. A newer install is never affected by an
        // old token.
        return {};
    }

    try
    {
        const auto disabled = impl.hook.disable();
        if (!disabled)
        {
            // The target is still patched and may still enter the detour, so
            // keep the sink and token in place for the retry and keep failing
            // closed to the original for any call that arrives meanwhile.
            return Fail(ErrorKind::Internal,
                        std::string("safetyhook InlineHook::disable failed: ") +
                            InlineHookErrorName(disabled.error()));
        }
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "safetyhook InlineHook::disable threw an exception");
    }

    // disable() restored the original bytes. Stop delivery immediately, then
    // release the trampoline and clear the install record.
    Slot& slot = *impl.slot;
    slot.installed = false;
    slot.sink = nullptr;
    slot.token.reset();
    try
    {
        impl.hook.reset();
    }
    catch (...)
    {
        // reset() is nothrow in practice (move-assign from an empty hook); if
        // it ever threw, the hook is already disabled and its trampoline stays
        // owned by impl.hook until provider destruction. Only clear the
        // dispatch record below.
        IgnoreCaughtException();
    }
    slot.original = 0;
    slot.sequence = 0;
    impl.installed = false;
    impl.installed_token.reset();
    return {};
}

// Explicit instantiations for the three supported typed signatures. Any other
// signature fails to compile because TypedInlineHook is left undefined. Both
// integer signatures and the void pointer signature share the single fixed
// slot registry, so target/hook-point
// conflicts and the slot capacity apply across signatures.
template class SafetyHookProvider<U64Signature>;
template class SafetyHookProvider<U32Signature>;
template class SafetyHookProvider<VoidPtrPtrSignature>;

std::array<SafetyHookSlotAudit, kSafetyHookProviderMaxSlots> AuditSafetyHookSlots() noexcept
{
    std::array<SafetyHookSlotAudit, kSafetyHookProviderMaxSlots> records{};
    for (std::size_t index = 0; index < g_slots.size(); ++index)
    {
        const Slot& slot = g_slots[index];
        SafetyHookSlotAudit& record = records[index];
        record.claimed = slot.claimed;
        record.target_address = slot.target_address;
        record.point = slot.point;
        record.kind = slot.kind;
        record.source = slot.source;
        record.detour = slot.detour;
        record.installed = slot.installed;
        record.original = slot.original;
        record.has_sink = slot.sink != nullptr;
        record.token = slot.token;
        record.sequence = slot.sequence;
    }
    return records;
}

} // namespace template_ext::binding::ingress
