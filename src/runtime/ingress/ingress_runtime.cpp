#include "template_ext/engine_ingress.h"

#include "ingress/hot_dispatch.h"
#include "ingress/provider.h"
#include "template_ext/ignore_exception.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace template_ext
{
namespace
{

[[nodiscard]] constexpr bool IsWellFormedMode(IngressMode mode) noexcept
{
    return mode == IngressMode::Observe || mode == IngressMode::Intercept;
}

// Defensive raw-field check for forged/decoded values: the strong types cannot
// represent zero, so HookToken::valid() is a constant true compatibility
// predicate. The runtime still rejects a zero token when one is smuggled in
// through raw memory or a future FFI boundary.
[[nodiscard]] constexpr bool HasNonZeroTokenFields(const HookToken& token) noexcept
{
    return token.point.value() != 0 && token.session.value() != 0 &&
           token.install.value() != 0;
}

[[nodiscard]] const char* ModeName(IngressMode mode) noexcept
{
    switch (mode)
    {
    case IngressMode::Observe:
        return "Observe";
    case IngressMode::Intercept:
        return "Intercept";
    }
    return "Invalid";
}

[[nodiscard]] constexpr bool IsWellFormedCapability(const IngressCapability& capability) noexcept
{
    return capability.event_kind.value() != 0 && IsWellFormedMode(capability.mode) &&
           !(capability.mode == IngressMode::Intercept && !capability.synchronous);
}

[[nodiscard]] constexpr bool IsWellFormedEvent(const IngressEvent& event) noexcept
{
    return HasNonZeroTokenFields(event.token) && event.kind.value() != 0 &&
           IsWellFormedMode(event.mode) &&
           event.arg_count <= kIngressMaxArgs && event.data_size <= kIngressInlineBytes;
}

[[nodiscard]] std::string CapabilityLabel(const IngressCapability& capability)
{
    return "event_kind=" + std::to_string(capability.event_kind.value()) +
           " mode=" + ModeName(capability.mode) +
           " synchronous=" + (capability.synchronous ? "true" : "false");
}

// Legacy handler trampoline: the old IngressHandler* API stays fully supported
// and is stored in the hot table as a context+callback reference. The single
// virtual call happens inside this non-capturing function.
[[nodiscard]] IngressVerdict LegacyHandlerThunk(void* context, const IngressEvent& event)
{
    return static_cast<IngressHandler*>(context)->OnEvent(event);
}

[[nodiscard]] IngressHandlerRef LegacyHandlerRef(IngressHandler* handler) noexcept
{
    return IngressHandlerRef{static_cast<void*>(handler), &LegacyHandlerThunk};
}

// Key of the single-primary-provider rule: one provider per (event_kind, mode),
// independent of the synchronous flag.
struct CapabilityKey
{
    std::uint32_t kind = 0;
    std::uint8_t mode = 0;

    friend constexpr auto operator<=>(CapabilityKey, CapabilityKey) noexcept = default;
};

struct CapabilityResolution
{
    enum class Kind : std::uint8_t
    {
        Unsupported,
        Unique,
        Conflict,
    };

    Kind kind = Kind::Unsupported;
    std::size_t provider_index = 0;
    std::optional<IngressCapability> capability;
};

struct CapabilityView
{
    IngressStatus status;
    std::vector<IngressCapability> capabilities;
    std::map<CapabilityKey, CapabilityResolution> resolutions;
};

// While alive, rejects every reentrant mutating entry point of the runtime.
// Handlers may still use the read-only queries.
class DispatchScope
{
public:
    explicit DispatchScope(bool& flag) noexcept : flag_(flag) { flag_ = true; }
    ~DispatchScope() noexcept { flag_ = false; }
    DispatchScope(const DispatchScope&) = delete;
    DispatchScope& operator=(const DispatchScope&) = delete;

private:
    bool& flag_;
};

} // namespace

struct IngressRuntime::Impl
{
    struct Subscription
    {
        IngressCapability capability;
        // Legacy IngressHandler* pointer (nullptr for handler-reference
        // subscriptions); raw Unsubscribe(token, handler) matches only these.
        IngressHandler* legacy_handler = nullptr;
        // Hot dispatch form: legacy handlers go through LegacyHandlerThunk,
        // handler references call their callback directly.
        IngressHandlerRef handler_ref{};
        // Monotonic per-runtime entry id (never 0). IngressSubscription
        // unbinds exactly its own entry; raw Unsubscribe(token, handler) keeps
        // the aggregate "remove every entry of this handler" semantics.
        std::uint64_t entry_id = 0;
    };

    struct ProviderGroup
    {
        std::size_t provider_index = 0;
        std::vector<IngressCapability> capabilities;
    };

    struct Installed
    {
        explicit Installed(HookToken token_) noexcept : token(token_) {}

        HookToken token;
        std::vector<IngressCapability> capabilities;
        std::vector<ProviderGroup> groups;
        std::vector<Subscription> subscriptions;
        // Derived hot-dispatch slot; kHotNoIndex for a quarantined record that
        // never became active (failed install with failed rollback).
        ingress_detail::HotIndex hot_slot = ingress_detail::kHotNoIndex;
        bool active = false;
    };

    // One fixed-capacity ring cell: raw storage for the trivially copyable
    // IngressEvent plus the (slot, group) resolution cached at PostEvent time.
    // A cell is occupied while its slot index is not kHotNoIndex (set on
    // enqueue, cleared on pop); the queue never grows after construction.
    struct QueueCell
    {
        alignas(IngressEvent) std::array<std::byte, sizeof(IngressEvent)> storage{};
        ingress_detail::HotIndex slot = ingress_detail::kHotNoIndex;
        ingress_detail::HotIndex group = ingress_detail::kHotNoIndex;
    };

    class Sink final : public ingress_detail::IIngressEventSink
    {
    public:
        explicit Sink(Impl* owner) noexcept : owner_(owner) {}

        [[nodiscard]] Result<IngressVerdict> Emit(const IngressEvent& event) override
        {
            return owner_->EmitEvent(event);
        }

        [[nodiscard]] Result<void> Post(const IngressEvent& event) override
        {
            return owner_->PostEvent(event);
        }

    private:
        Impl* owner_;
    };

    Impl(IngressRuntimeConfig config, std::vector<std::unique_ptr<ingress_detail::IIngressProvider>> providers)
        : config_(config), sink_(this), providers_(std::move(providers))
    {
        // Cold, one-time allocation of the bounded FIFO ring. Capacity 0
        // disables deferred delivery and allocates nothing.
        queue_cells_.resize(config_.queue_capacity);
    }

    ~Impl() noexcept
    {
        // Best effort teardown of both active and quarantined installs. No
        // handlers may run during destruction; subscriptions are dropped first.
        for (auto& entry : hooks_)
        {
            entry.second.active = false;
            entry.second.subscriptions.clear();
        }
        // Withdraw the derived hot table before any provider teardown can
        // re-enter the sink: the old map-based lookup observed inactive hooks
        // during destruction, so hot lookups must observe the same.
        hot_.Reset();
        for (auto& entry : hooks_)
        {
            for (auto group = entry.second.groups.rbegin(); group != entry.second.groups.rend(); ++group)
            {
                TeardownGroupNoThrow(*group, entry.second.token);
            }
        }
        hooks_.clear();
        providers_.clear();
    }

    // Destructor-only teardown: never builds error strings or lets exceptions
    // escape, because destruction is noexcept and best-effort.
    void TeardownGroupNoThrow(const ProviderGroup& group, const HookToken& token) noexcept
    {
        try
        {
            const ingress_detail::IngressProviderUninstallRequest request{
                token.point, token, std::span<const IngressCapability>(group.capabilities)};
            (void)providers_[group.provider_index]->Uninstall(request);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // ------------------------------------------------------------------
    // Provider capability view
    // ------------------------------------------------------------------

    [[nodiscard]] CapabilityView ComputeCapabilityView() const
    {
        CapabilityView view;
        if (providers_.empty())
        {
            view.status.detail = "no ingress providers registered";
            return view;
        }

        bool verified = true;
        std::string detail = "providers=" + std::to_string(providers_.size());

        struct Claim
        {
            std::size_t provider_index = 0;
            bool synchronous = false;
        };
        std::map<CapabilityKey, std::vector<Claim>> claims;

        for (std::size_t index = 0; index < providers_.size(); ++index)
        {
            IngressStatus provider_status;
            std::vector<IngressCapability> provider_caps;
            bool threw = false;
            try
            {
                provider_status = providers_[index]->Status();
                provider_caps = providers_[index]->Capabilities();
            }
            catch (...)
            {
                IgnoreCaughtException();
                threw = true;
            }

            const std::string label = "provider[" + std::to_string(index) + "]";
            if (threw)
            {
                verified = false;
                detail += "; " + label + " threw from Status/Capabilities";
                continue;
            }
            if (!provider_status.verified || !provider_status.available)
            {
                verified = false;
                detail += "; " + label + " not usable (verified=" +
                          (provider_status.verified ? "true" : "false") + ", available=" +
                          (provider_status.available ? "true" : "false") + ")";
                if (!provider_status.detail.empty())
                {
                    detail += ": " + provider_status.detail;
                }
                continue;
            }

            bool malformed = false;
            std::map<CapabilityKey, bool> provider_claims;
            for (const IngressCapability& capability : provider_caps)
            {
                if (!IsWellFormedCapability(capability))
                {
                    malformed = true;
                    break;
                }
                const CapabilityKey key{capability.event_kind.value(),
                                        static_cast<std::uint8_t>(capability.mode)};
                const auto [it, inserted] = provider_claims.emplace(key, capability.synchronous);
                if (!inserted && it->second != capability.synchronous)
                {
                    malformed = true;
                    break;
                }
            }
            if (malformed)
            {
                verified = false;
                detail += "; " + label + " reported malformed or ambiguous capabilities";
                continue;
            }
            for (const auto& entry : provider_claims)
            {
                claims[entry.first].push_back(Claim{index, entry.second});
            }
        }

        std::size_t conflicts = 0;
        for (const auto& entry : claims)
        {
            const CapabilityKey& key = entry.first;
            const std::vector<Claim>& owners = entry.second;
            const IngressCapability capability{EventKind::Valid(key.kind),
                                               static_cast<IngressMode>(key.mode),
                                               owners.front().synchronous};
            CapabilityResolution resolution;
            if (owners.size() == 1)
            {
                resolution.kind = CapabilityResolution::Kind::Unique;
                resolution.provider_index = owners.front().provider_index;
                resolution.capability = capability;
                view.capabilities.push_back(capability);
            }
            else
            {
                resolution.kind = CapabilityResolution::Kind::Conflict;
                ++conflicts;
                verified = false;
                detail += "; capability conflict for event_kind=" + std::to_string(key.kind) +
                          " mode=" + ModeName(static_cast<IngressMode>(key.mode)) + " claimed by " +
                          std::to_string(owners.size()) + " providers";
            }
            view.resolutions.emplace(key, std::move(resolution));
        }

        std::sort(view.capabilities.begin(), view.capabilities.end());
        view.status.verified = verified;
        view.status.available = !view.capabilities.empty();
        detail += "; available_capabilities=" + std::to_string(view.capabilities.size()) +
                  " conflicts=" + std::to_string(conflicts);
        view.status.detail = std::move(detail);
        return view;
    }

    // ------------------------------------------------------------------
    // Provider adapters (exception boundaries)
    // ------------------------------------------------------------------

    [[nodiscard]] Result<void> CallProviderInstall(const ProviderGroup& group, const HookToken& token,
                                                   HookPointId point)
    {
        ingress_detail::IngressProviderInstallRequest request{
            point, token, std::span<const IngressCapability>(group.capabilities), &sink_};
        try
        {
            return providers_[group.provider_index]->Install(request);
        }
        catch (...)
        {
            IgnoreCaughtException();
            return Fail(ErrorKind::Internal,
                        "provider[" + std::to_string(group.provider_index) +
                            "] Install threw an exception");
        }
    }

    [[nodiscard]] Result<void> CallProviderUninstall(const ProviderGroup& group, const HookToken& token)
    {
        ingress_detail::IngressProviderUninstallRequest request{
            token.point, token, std::span<const IngressCapability>(group.capabilities)};
        try
        {
            return providers_[group.provider_index]->Uninstall(request);
        }
        catch (...)
        {
            IgnoreCaughtException();
            return Fail(ErrorKind::Internal,
                        "provider[" + std::to_string(group.provider_index) +
                            "] Uninstall threw an exception");
        }
    }

    // ------------------------------------------------------------------
    // Queries used by dispatch
    // ------------------------------------------------------------------

    [[nodiscard]] Installed* FindActiveByToken(const HookToken& token)
    {
        const auto it = hooks_.find(token.point);
        if (it == hooks_.end() || !it->second.active || !(it->second.token == token))
        {
            return nullptr;
        }
        return &it->second;
    }

    [[nodiscard]] static const IngressCapability* FindCapability(const Installed& installed,
                                                                 EventKind kind, IngressMode mode) noexcept
    {
        for (const IngressCapability& capability : installed.capabilities)
        {
            if (capability.event_kind == kind && capability.mode == mode)
            {
                return &capability;
            }
        }
        return nullptr;
    }

    // ------------------------------------------------------------------
    // Install / uninstall / subscriptions
    // ------------------------------------------------------------------

    [[nodiscard]] Result<HookToken> Install(const IngressInstallRequest& request)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant Install rejected");
        }
        if (request.hook_point.value() == 0)
        {
            return Fail(ErrorKind::InvalidArgument, "install requires a valid hook point");
        }
        if (request.session.value() == 0)
        {
            return Fail(ErrorKind::InvalidArgument, "install requires a valid session generation");
        }
        if (request.capabilities.empty())
        {
            return Fail(ErrorKind::InvalidArgument, "install requires at least one capability");
        }

        std::vector<IngressCapability> requested(request.capabilities.begin(), request.capabilities.end());
        for (const IngressCapability& capability : requested)
        {
            if (!IsWellFormedCapability(capability))
            {
                return Fail(ErrorKind::InvalidArgument,
                            "install capability is malformed: " + CapabilityLabel(capability));
            }
        }
        std::sort(requested.begin(), requested.end());
        requested.erase(std::unique(requested.begin(), requested.end()), requested.end());

        const auto existing = hooks_.find(request.hook_point);
        if (existing != hooks_.end())
        {
            if (existing->second.active)
            {
                return Fail(ErrorKind::Conflict,
                            "hook point " + std::to_string(request.hook_point.value()) + " is already installed");
            }
            return Fail(ErrorKind::Conflict,
                        "hook point " + std::to_string(request.hook_point.value()) +
                            " has pending teardown from a failed uninstall");
        }

        const CapabilityView view = ComputeCapabilityView();
        std::map<std::size_t, std::vector<IngressCapability>> grouped;
        for (const IngressCapability& capability : requested)
        {
            const CapabilityKey key{capability.event_kind.value(),
                                    static_cast<std::uint8_t>(capability.mode)};
            const auto found = view.resolutions.find(key);
            if (found == view.resolutions.end() ||
                found->second.kind == CapabilityResolution::Kind::Unsupported)
            {
                return Fail(ErrorKind::Permission,
                            "capability not available: " + CapabilityLabel(capability));
            }
            if (found->second.kind == CapabilityResolution::Kind::Conflict)
            {
                return Fail(ErrorKind::Conflict,
                            "capability is claimed by multiple providers: " +
                                CapabilityLabel(capability));
            }
            const std::optional<IngressCapability>& offered =
                found->second.capability;
            if (!offered.has_value() || !(*offered == capability))
            {
                const char* const offered_synchronous =
                    offered.has_value()
                        ? (offered->synchronous ? "true" : "false")
                        : "false";
                return Fail(ErrorKind::Permission,
                            "capability synchronous mismatch: requested " + CapabilityLabel(capability) +
                                ", provider offers synchronous=" +
                                offered_synchronous);
            }
            grouped[found->second.provider_index].push_back(capability);
        }

        if (last_generation_ >= config_.max_install_generation)
        {
            return Fail(ErrorKind::Conflict, "install generation exhausted (fail-closed)");
        }
        ++last_generation_;
        const HookToken token{request.hook_point, request.session,
                              InstallGeneration::Valid(last_generation_)};

        std::vector<ProviderGroup> groups;
        groups.reserve(grouped.size());
        for (auto& entry : grouped)
        {
            ProviderGroup group;
            group.provider_index = entry.first;
            group.capabilities = std::move(entry.second);
            groups.push_back(std::move(group));
        }

        // Transaction: call providers in deterministic (registration index)
        // order. The token is already reserved but not published, so events
        // emitted by a provider during Install are rejected by the sink.
        std::vector<std::size_t> attempted;
        attempted.reserve(groups.size());
        std::optional<Error> install_error;
        for (std::size_t index = 0; index < groups.size(); ++index)
        {
            attempted.push_back(index);
            Result<void> result = CallProviderInstall(groups[index], token, request.hook_point);
            if (!result)
            {
                install_error = result.error();
                break;
            }
        }

        if (install_error)
        {
            // Defensive rollback: providers promise to clean up after their own
            // failure, but we call Uninstall for every attempted group
            // (including the failing one) in reverse order. Uninstall is
            // required to be idempotent.
            std::optional<Error> rollback_error;
            for (auto it = attempted.rbegin(); it != attempted.rend(); ++it)
            {
                Result<void> rollback = CallProviderUninstall(groups[*it], token);
                if (!rollback && !rollback_error)
                {
                    rollback_error = rollback.error();
                }
            }
            if (rollback_error)
            {
                // A provider may still hold a physical install. Quarantine the
                // hook point so it cannot be installed again until teardown is
                // retried successfully via Uninstall(FaultedToken(point)).
                Installed quarantined{token};
                quarantined.capabilities = requested;
                quarantined.active = false;
                for (const std::size_t index : attempted)
                {
                    quarantined.groups.push_back(groups[index]);
                }
                hooks_.emplace(request.hook_point, std::move(quarantined));
                return Fail(ErrorKind::Internal,
                            "install failed (" + install_error->message + "); rollback failed (" +
                                rollback_error->message + "); hook point quarantined");
            }
            return Fail(*install_error);
        }

        Installed installed{token};
        installed.capabilities = requested;
        installed.groups = std::move(groups);
        installed.active = true;
        if (request.handler != nullptr)
        {
            for (const IngressCapability& capability : installed.capabilities)
            {
                // Implicit install subscriptions get their own entry ids so
                // raw Unsubscribe(token, handler) and per-entry unbinds stay
                // consistent, but they have no separate subscription lease:
                // the install lease owns them all.
                installed.subscriptions.push_back(Subscription{
                    capability, request.handler, LegacyHandlerRef(request.handler),
                    ingress_detail::NextSubscriptionEntryId(next_entry_id_)});
            }
        }
        const ingress_detail::HotIndex hot_slot = hot_.AddInstall(token, installed.capabilities);
        installed.hot_slot = hot_slot;
        for (const Subscription& subscription : installed.subscriptions)
        {
            hot_.AppendHandler(hot_slot, subscription.capability.event_kind,
                               subscription.capability.mode, subscription.handler_ref);
        }
        hooks_.emplace(request.hook_point, std::move(installed));
        return token;
    }

    [[nodiscard]] Result<void> Uninstall(const HookToken& token)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant Uninstall rejected");
        }
        if (!HasNonZeroTokenFields(token))
        {
            return Fail(ErrorKind::InvalidArgument, "uninstall requires a valid hook token");
        }
        const auto found = hooks_.find(token.point);
        if (found == hooks_.end() || !(found->second.token == token))
        {
            return Fail(ErrorKind::NotFound, "hook token is stale or does not belong to this hook point");
        }

        Installed& installed = found->second;
        // Withdraw visibility and subscriptions before provider teardown so no
        // handler can be invoked for this token from here on, even if a
        // provider fails and the record stays quarantined.
        installed.active = false;
        installed.subscriptions.clear();
        hot_.Quarantine(installed.hot_slot);

        std::optional<Error> first_error;
        for (auto group = installed.groups.rbegin(); group != installed.groups.rend(); ++group)
        {
            Result<void> result = CallProviderUninstall(*group, token);
            if (!result && !first_error)
            {
                first_error = result.error();
            }
        }
        if (first_error)
        {
            return Fail(*first_error);
        }
        hot_.RemoveInstall(installed.hot_slot);
        hooks_.erase(found);
        return {};
    }

    // Shared tail of both Subscribe overloads: capability validation, token /
    // capability lookup, entry allocation and hot handler append.
    [[nodiscard]] Result<std::uint64_t> SubscribeCommon(const HookToken& token,
                                                        const IngressCapability& capability,
                                                        IngressHandlerRef handler_ref,
                                                        IngressHandler* legacy_handler)
    {
        if (capability.event_kind.value() == 0 || !IsWellFormedMode(capability.mode))
        {
            return Fail(ErrorKind::InvalidArgument, "subscribe requires a well-formed capability");
        }
        Installed* installed = FindActiveByToken(token);
        if (installed == nullptr)
        {
            return Fail(ErrorKind::NotFound, "hook token is not current");
        }
        const IngressCapability* installed_capability =
            FindCapability(*installed, capability.event_kind, capability.mode);
        if (installed_capability == nullptr || !(*installed_capability == capability))
        {
            return Fail(ErrorKind::NotFound, "capability is not installed for this hook token");
        }
        const std::uint64_t entry_id = ingress_detail::NextSubscriptionEntryId(next_entry_id_);
        installed->subscriptions.push_back(
            Subscription{capability, legacy_handler, handler_ref, entry_id});
        // Derived hot copy, appended in registration order (entry order).
        hot_.AppendHandler(installed->hot_slot, capability.event_kind, capability.mode, handler_ref);
        return entry_id;
    }

    [[nodiscard]] Result<std::uint64_t> Subscribe(const HookToken& token,
                                                  const IngressCapability& capability,
                                                  IngressHandler* handler)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant Subscribe rejected");
        }
        if (handler == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "subscribe requires a handler");
        }
        return SubscribeCommon(token, capability, LegacyHandlerRef(handler), handler);
    }

    [[nodiscard]] Result<std::uint64_t> SubscribeRef(const HookToken& token,
                                                     const IngressCapability& capability,
                                                     IngressHandlerRef handler)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant Subscribe rejected");
        }
        if (handler.callback == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "subscribe requires a handler");
        }
        return SubscribeCommon(token, capability, handler, nullptr);
    }

    // Re-derives one slot's hot handler arrays from the authoritative
    // subscription vector (unchanged order, exact entry removal semantics).
    void RebuildHandlers(Installed& installed)
    {
        if (installed.hot_slot == ingress_detail::kHotNoIndex)
        {
            return;
        }
        hot_.ClearHandlers(installed.hot_slot);
        for (const Subscription& subscription : installed.subscriptions)
        {
            hot_.AppendHandler(installed.hot_slot, subscription.capability.event_kind,
                               subscription.capability.mode, subscription.handler_ref);
        }
    }

    [[nodiscard]] Result<void> UnsubscribeEntry(const HookToken& token, std::uint64_t entry_id)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict,
                        "ingress runtime is dispatching; reentrant Unsubscribe rejected");
        }
        Installed* installed = FindActiveByToken(token);
        if (installed == nullptr)
        {
            return Fail(ErrorKind::NotFound, "hook token is not current");
        }
        const auto found = std::find_if(installed->subscriptions.begin(), installed->subscriptions.end(),
                                        [entry_id](const Subscription& subscription) {
                                            return subscription.entry_id == entry_id;
                                        });
        if (found == installed->subscriptions.end())
        {
            return Fail(ErrorKind::NotFound, "subscription entry is not registered under this hook token");
        }
        installed->subscriptions.erase(found);
        RebuildHandlers(*installed);
        return {};
    }

    [[nodiscard]] Result<void> Unsubscribe(const HookToken& token, const IngressHandler* handler)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant Unsubscribe rejected");
        }
        if (handler == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "unsubscribe requires a handler");
        }
        Installed* installed = FindActiveByToken(token);
        if (installed == nullptr)
        {
            return Fail(ErrorKind::NotFound, "hook token is not current");
        }
        const auto new_end = std::remove_if(installed->subscriptions.begin(), installed->subscriptions.end(),
                                            [handler](const Subscription& subscription) {
                                                return subscription.legacy_handler == handler;
                                            });
        if (new_end == installed->subscriptions.end())
        {
            return Fail(ErrorKind::NotFound, "handler is not subscribed under this hook token");
        }
        installed->subscriptions.erase(new_end, installed->subscriptions.end());
        RebuildHandlers(*installed);
        return {};
    }

    // ------------------------------------------------------------------
    // Dispatch
    // ------------------------------------------------------------------

    [[nodiscard]] Result<IngressVerdict> DispatchIntercept(
        const ingress_detail::HotDispatch::Group& group, const IngressEvent& event)
    {
        DispatchScope scope(in_dispatch_);
        IngressVerdict folded{};
        for (const IngressHandlerRef& handler : group.handlers)
        {
            IngressVerdict verdict{};
            try
            {
                verdict = handler.callback(handler.context, event);
            }
            catch (...)
            {
                IgnoreCaughtException();
                return Fail(ErrorKind::Internal, "ingress handler threw an exception");
            }
            switch (verdict.decision)
            {
            case IngressDecision::Ignore:
                break;
            case IngressDecision::Override:
                folded = IngressVerdict{IngressDecision::Override, verdict.result};
                break;
            case IngressDecision::Supercede:
                // Strongest verdict; the first Supercede wins and later
                // handlers are not called.
                return IngressVerdict{IngressDecision::Supercede, verdict.result};
            default:
                return Fail(ErrorKind::Internal, "ingress handler returned an invalid decision");
            }
        }
        return folded;
    }

    [[nodiscard]] Result<IngressVerdict> DispatchObserveInline(
        const ingress_detail::HotDispatch::Group& group, const IngressEvent& event)
    {
        bool faulted = false;
        {
            DispatchScope scope(in_dispatch_);
            for (const IngressHandlerRef& handler : group.handlers)
            {
                try
                {
                    (void)handler.callback(handler.context, event);
                }
                catch (...)
                {
                    IgnoreCaughtException();
                    faulted = true;
                }
            }
        }
        if (faulted)
        {
            return Fail(ErrorKind::Internal, "ingress observer threw an exception");
        }
        return IngressVerdict{};
    }

    [[nodiscard]] Result<IngressVerdict> EmitEvent(const IngressEvent& event)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant EmitEvent rejected");
        }
        if (!IsWellFormedEvent(event))
        {
            return Fail(ErrorKind::InvalidArgument, "malformed ingress event");
        }
        const ingress_detail::HotDispatch::Slot* slot = hot_.FindSlot(event.token);
        if (slot == nullptr)
        {
            return Fail(ErrorKind::NotFound, "hook token is stale or unknown");
        }
        const ingress_detail::HotIndex group = hot_.FindGroup(*slot, event.kind, event.mode);
        if (group == ingress_detail::kHotNoIndex)
        {
            return Fail(ErrorKind::Permission, "event kind/mode is not installed for this hook token");
        }
        const ingress_detail::HotDispatch::Group& capability = hot_.GroupAt(group);
        if (!capability.synchronous)
        {
            return Fail(ErrorKind::Permission, "capability is asynchronous; use PostEvent");
        }
        if (event.mode == IngressMode::Intercept)
        {
            return DispatchIntercept(capability, event);
        }
        return DispatchObserveInline(capability, event);
    }

    [[nodiscard]] Result<void> PostEvent(const IngressEvent& event)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant PostEvent rejected");
        }
        if (!IsWellFormedEvent(event))
        {
            return Fail(ErrorKind::InvalidArgument, "malformed ingress event");
        }
        const ingress_detail::HotDispatch::Slot* slot = hot_.FindSlot(event.token);
        if (slot == nullptr)
        {
            return Fail(ErrorKind::NotFound, "hook token is stale or unknown");
        }
        const ingress_detail::HotIndex group = hot_.FindGroup(*slot, event.kind, event.mode);
        if (group == ingress_detail::kHotNoIndex)
        {
            return Fail(ErrorKind::Permission, "event kind/mode is not installed for this hook token");
        }
        if (event.mode == IngressMode::Intercept)
        {
            return Fail(ErrorKind::Permission, "Intercept events require synchronous EmitEvent delivery");
        }
        if (queue_count_ >= config_.queue_capacity)
        {
            return Fail(ErrorKind::Conflict,
                        "ingress queue full (capacity=" + std::to_string(config_.queue_capacity) + ")");
        }
        std::size_t tail = queue_head_ + queue_count_;
        if (tail >= config_.queue_capacity)
        {
            tail -= config_.queue_capacity;
        }
        QueueCell& cell = queue_cells_[tail];
        cell.storage = std::bit_cast<std::array<std::byte, sizeof(IngressEvent)>>(event);
        cell.slot = slot->self;
        cell.group = group;
        ++queue_count_;
        return {};
    }

    [[nodiscard]] Result<IngressDispatchReport> DrainSafePoint(std::size_t max_events)
    {
        if (in_dispatch_)
        {
            return Fail(ErrorKind::Conflict, "ingress runtime is dispatching; reentrant DrainSafePoint rejected");
        }
        IngressDispatchReport report;
        while (queue_count_ > 0 && report.processed < max_events)
        {
            // A cell is occupied while its cached slot index is not the
            // sentinel; an unoccupied head is impossible unless the ring
            // bookkeeping is corrupted. Keep the old defensive fail-closed
            // handling for that case.
            QueueCell& head_cell = queue_cells_[queue_head_];
            if (head_cell.slot == ingress_detail::kHotNoIndex)
            {
                AdvanceQueueHead();
                ++report.dropped_invalid;
                continue;
            }
            const IngressEvent event = std::bit_cast<IngressEvent>(head_cell.storage);
            const ingress_detail::HotIndex cached_slot = head_cell.slot;
            const ingress_detail::HotIndex cached_group = head_cell.group;
            head_cell.slot = ingress_detail::kHotNoIndex;
            head_cell.group = ingress_detail::kHotNoIndex;
            AdvanceQueueHead();
            ++report.processed;

            // Re-validate at the safe point: the install may have been
            // uninstalled, quarantined or reinstalled since the event was
            // queued. Stale events are dropped without invoking handlers.
            if (!IsWellFormedEvent(event))
            {
                ++report.dropped_invalid;
                continue;
            }
            ingress_detail::HotIndex group = ingress_detail::kHotNoIndex;
            if (event.mode == IngressMode::Observe &&
                hot_.CacheValid(cached_slot, cached_group, event.token, event.kind, event.mode))
            {
                // Cached (slot, group) resolution is still current: skip the
                // point/group probes entirely.
                group = cached_group;
            }
            else
            {
                const ingress_detail::HotDispatch::Slot* slot = hot_.FindSlot(event.token);
                if (slot == nullptr)
                {
                    ++report.dropped_stale;
                    continue;
                }
                group = hot_.FindGroup(*slot, event.kind, event.mode);
                if (group == ingress_detail::kHotNoIndex || event.mode == IngressMode::Intercept)
                {
                    ++report.dropped_invalid;
                    continue;
                }
            }

            ++report.dispatched;
            DispatchScope scope(in_dispatch_);
            for (const IngressHandlerRef& handler : hot_.GroupAt(group).handlers)
            {
                try
                {
                    (void)handler.callback(handler.context, event);
                }
                catch (...)
                {
                    IgnoreCaughtException();
                    ++report.handler_failures;
                }
            }
        }
        return report;
    }

    // Pops the FIFO head: advances the head (wrapping without division),
    // decrements the depth and re-canonicalizes an empty ring to index 0,
    // exactly like the previous modulo-based ring.
    void AdvanceQueueHead() noexcept
    {
        ++queue_head_;
        if (queue_head_ >= config_.queue_capacity)
        {
            queue_head_ = 0;
        }
        --queue_count_;
        if (queue_count_ == 0)
        {
            queue_head_ = 0;
        }
    }

    // ------------------------------------------------------------------
    // State
    // ------------------------------------------------------------------

    IngressRuntimeConfig config_;
    // Declaration order is a lifetime invariant: members are destroyed in
    // reverse order, so providers_ is destroyed before sink_, and a provider
    // destructor can never observe a destroyed sink even if the explicit
    // teardown in ~Impl were bypassed.
    Sink sink_;
    std::vector<std::unique_ptr<ingress_detail::IIngressProvider>> providers_;
    std::map<HookPointId, Installed> hooks_;
    // Derived read-only dispatch view; authority stays in hooks_.
    ingress_detail::HotDispatch hot_;
    // Fixed-capacity raw ring: one cold allocation in the constructor.
    std::vector<QueueCell> queue_cells_;
    std::size_t queue_head_ = 0;
    std::size_t queue_count_ = 0;
    std::uint64_t last_generation_ = 0;
    std::uint64_t next_entry_id_ = 0;
    bool in_dispatch_ = false;
};

IngressRuntime::IngressRuntime(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

IngressRuntime::~IngressRuntime()
{
    // Disarm first: leases may reference the anchor from members destroyed
    // inside this destructor body (and from outside). After this point every
    // lease sees owner == nullptr and becomes a local no-op instead of calling
    // back into a partially destroyed runtime. ~Impl() below still performs
    // the best-effort provider teardown.
    DisarmLeases();
}

IngressStatus IngressRuntime::Status() const
{
    return impl_->ComputeCapabilityView().status;
}

std::vector<IngressCapability> IngressRuntime::Capabilities() const
{
    return impl_->ComputeCapabilityView().capabilities;
}

Result<IngressInstallLease> IngressRuntime::Install(const IngressInstallRequest& request)
{
    Result<HookToken> token = impl_->Install(request);
    if (!token)
    {
        return Fail(token.error());
    }
    return IngressInstallLease(lease_link_, *token);
}

Result<void> IngressRuntime::Uninstall(const HookToken& token)
{
    return impl_->Uninstall(token);
}

Result<IngressSubscription> IngressRuntime::Subscribe(const HookToken& token,
                                                      const IngressCapability& capability,
                                                      IngressHandler* handler)
{
    Result<std::uint64_t> entry_id = impl_->Subscribe(token, capability, handler);
    if (!entry_id)
    {
        return Fail(entry_id.error());
    }
    return IngressSubscription(lease_link_, token, *entry_id);
}

Result<IngressSubscription> IngressRuntime::Subscribe(const HookToken& token,
                                                      const IngressCapability& capability,
                                                      IngressHandlerRef handler)
{
    Result<std::uint64_t> entry_id = impl_->SubscribeRef(token, capability, handler);
    if (!entry_id)
    {
        return Fail(entry_id.error());
    }
    return IngressSubscription(lease_link_, token, *entry_id);
}

Result<void> IngressRuntime::Unsubscribe(const HookToken& token, const IngressHandler* handler)
{
    return impl_->Unsubscribe(token, handler);
}

Result<void> IngressRuntime::UnsubscribeEntry(const HookToken& token, std::uint64_t entry_id)
{
    return impl_->UnsubscribeEntry(token, entry_id);
}

std::optional<HookToken> IngressRuntime::ActiveToken(HookPointId point) const
{
    const auto found = impl_->hooks_.find(point);
    if (found == impl_->hooks_.end() || !found->second.active)
    {
        return std::nullopt;
    }
    return found->second.token;
}

bool IngressRuntime::IsActive(const HookToken& token) const
{
    const auto found = impl_->hooks_.find(token.point);
    return found != impl_->hooks_.end() && found->second.active && found->second.token == token;
}

HookPointState IngressRuntime::HookStateOf(HookPointId point) const
{
    const auto found = impl_->hooks_.find(point);
    if (found == impl_->hooks_.end())
    {
        return HookPointState::Idle;
    }
    return found->second.active ? HookPointState::Installed : HookPointState::Quarantined;
}

std::optional<HookToken> IngressRuntime::FaultedToken(HookPointId point) const
{
    const auto found = impl_->hooks_.find(point);
    if (found == impl_->hooks_.end() || found->second.active)
    {
        return std::nullopt;
    }
    return found->second.token;
}

std::size_t IngressRuntime::SubscriberCount(HookPointId point) const
{
    const auto found = impl_->hooks_.find(point);
    if (found == impl_->hooks_.end() || !found->second.active)
    {
        return 0;
    }
    return found->second.subscriptions.size();
}

std::size_t IngressRuntime::QueueCapacity() const
{
    return impl_->config_.queue_capacity;
}

std::size_t IngressRuntime::QueueDepth() const
{
    return impl_->queue_count_;
}

Result<IngressVerdict> IngressRuntime::EmitEvent(const IngressEvent& event)
{
    return impl_->EmitEvent(event);
}

Result<void> IngressRuntime::PostEvent(const IngressEvent& event)
{
    return impl_->PostEvent(event);
}

Result<IngressDispatchReport> IngressRuntime::DrainSafePoint(std::size_t max_events)
{
    return impl_->DrainSafePoint(max_events);
}

namespace ingress_detail
{

std::unique_ptr<IngressRuntime> IngressRuntimeAccess::Create(IngressRuntimeDependencies dependencies)
{
    auto impl = std::make_unique<IngressRuntime::Impl>(dependencies.config, std::move(dependencies.providers));
    return std::unique_ptr<IngressRuntime>(new IngressRuntime(std::move(impl)));
}

} // namespace ingress_detail

} // namespace template_ext
