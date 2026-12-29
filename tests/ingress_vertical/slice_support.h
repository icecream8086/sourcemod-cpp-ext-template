#pragma once

// SDK-free shared harness for the EngineIngress vertical slice tests
// It connects three real, SDK-free components:
//
//   * template_protocol's ProtocolKernel (session/resource generations,
//     handles/epochs, tickets/payloads, the commit and direct-write gates);
//   * IngressRuntime / EngineIngress (capability routing, HookToken/install
//     generations, safe-point queue, subscriber dispatch);
//   * HostCallbackProvider driven through the injectable IHostCallbackPort.
//
// Nothing here includes SourceMod, HL2SDK or hook-library headers. The
// SafetyHookProvider is added only by the hook-sdk test executable that
// includes this header.
//
// Event -> protocol mapping used by the vertical slice ("engine ingress"):
//
//   hook point kHostPoint (zero-hook HostCallbackProvider, Observe):
//     ClientConnected    observed (client count)
//     ClientPutInServer  -> kernel.submit(current session, current handle, kJob)
//     ServerActivated    -> kernel.new_epoch(); refresh the current handle token
//     GameFrame          -> safe point: complete(pending ticket, queued payload)
//                           then try_commit; a rejected commit (old-epoch
//                           handle) is reclaimed through reclaim_done so the
//                           sealed payload is dropped without touching mem
//     ClientDisconnected observed (client count)
//
//   hook point kHookPoint (typed InterceptProvider, typed target
//   uint64_t target(uint64_t packed_handle, uint64_t op)):
//     args[0] packs EntityHandle {slot, generation, epoch}; args[1] is an
//     incremental op. The handler re-validates the event token's session
//     against the coordinator and asks the protocol kernel to perform
//     try_write(plugin, session, handle, op). Success -> Supercede with the
//     new mem (the original target is skipped). Any rejection (stale session,
//     old epoch/dead handle, stale token session, ...) -> Ignore, so the
//     original target runs and protocol state is unchanged.
//
// The coordinator/handlers are test-only helpers; they do not replace any
// production code. The production pieces under test are the real kernel,
// runtime, host provider and (in the hook test) the real SafetyHook provider.

#include "binding/ingress/host_callback_provider.h"
#include "template_ext/engine_ingress.h"
#include "template_ext/protocol.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace vertical_slice
{

using namespace template_ext;

// Closed-world layout: one plugin, one resource slot, one entity slot and one
// job bound to the plugin.
inline constexpr PluginId kPlugin = PluginId::Valid(1);
inline constexpr ResourceSlotId kResource = ResourceSlotId::Valid(1);
inline constexpr EntitySlotId kEntitySlot = EntitySlotId::Valid(1);
inline constexpr JobId kJob = JobId::Valid(1);

// Distinct non-zero hook points and a provider-specific event kind (ids 1..7
// are reserved for the well-known event_kinds).
inline constexpr HookPointId kHostPoint = HookPointId::Valid(101);
inline constexpr HookPointId kHookPoint = HookPointId::Valid(9001);
inline constexpr EventKind kInterceptKind = EventKind::Valid(300);
inline constexpr std::uint32_t kHookSource{77};

inline constexpr IngressMode kObserve = IngressMode::Observe;
inline constexpr IngressMode kIntercept = IngressMode::Intercept;

// Pure domain commit: mem := mem + op. Not throwing, so the kernel never has
// to turn a commit failure into an Internal error.
struct AddCommit
{
    [[nodiscard]] std::uint64_t operator()(const std::uint64_t &op, const std::uint64_t &mem) const noexcept
    {
        return mem + op;
    }
};

using Kernel = ProtocolKernel<std::uint64_t, std::uint64_t, AddCommit>;
using Snapshot = ProtocolSnapshot<std::uint64_t, std::uint64_t>;

[[nodiscard]] inline ProtocolConfig SliceConfig()
{
    ProtocolConfig config;
    config.allow_overlap = false;
    config.enable_direct_write = true;
    config.max_sess_gen = 16;
    config.max_slot_gen = 16;
    config.max_epoch = 16;
    config.max_ticket = 16;
    return config;
}

[[nodiscard]] inline ProtocolLayout SliceLayout()
{
    return ProtocolLayout{{kPlugin}, {kResource}, {kEntitySlot}, {JobBinding{kJob, kPlugin}}};
}

[[nodiscard]] inline IngressInstallRequest MakeRequest(HookPointId point, SessionGeneration session,
                                                       std::span<const IngressCapability> capabilities,
                                                       IngressHandler *handler) noexcept
{
    return IngressInstallRequest{point, session, capabilities, handler};
}

// Pack an EntityHandle into one uint64 so it can cross the typed hook
// signature target(uint64_t, uint64_t) without pointers:
//   bits  0..7  : slot id (8 bits)
//   bits  8..31 : generation (24 bits)
//   bits 32..63 : epoch (32 bits)
// A zero slot or generation decodes as nullopt (strong ids cannot represent
// zero). Epoch 0 is a legal initial epoch and decodes as Epoch::FromValue(0).
[[nodiscard]] inline std::uint64_t PackHandle(const EntityHandle &handle) noexcept
{
    const std::uint64_t slot = static_cast<std::uint64_t>(handle.slot.value()) & 0xFFu;
    const std::uint64_t generation = static_cast<std::uint64_t>(handle.generation.value()) & 0xFFFFFFu;
    const std::uint64_t epoch = static_cast<std::uint64_t>(handle.epoch.value()) & 0xFFFFFFFFu;
    return slot | (generation << 8u) | (epoch << 32u);
}

[[nodiscard]] inline std::optional<EntityHandle> UnpackHandle(std::uint64_t packed) noexcept
{
    const std::uint64_t slot = packed & 0xFFu;
    const std::uint64_t generation = (packed >> 8u) & 0xFFFFFFu;
    const std::uint64_t epoch = (packed >> 32u) & 0xFFFFFFFFu;
    if (slot == 0u || generation == 0u)
    {
        return std::nullopt;
    }
    return EntityHandle{EntitySlotId::Valid(static_cast<std::uint32_t>(slot)),
                        EntityGeneration::Valid(generation), Epoch::FromValue(epoch)};
}

// Single-main-thread slice coordinator around one real ProtocolKernel. It owns
// no ingress objects; handlers and tests call it at the main-thread safe point.
class SliceCoordinator
{
public:
    [[nodiscard]] static Result<SliceCoordinator> Create()
    {
        auto kernel = MakeProtocolKernel<std::uint64_t, std::uint64_t>(SliceConfig(), SliceLayout(), 0u,
                                                                       AddCommit{});
        if (!kernel)
        {
            return Fail(kernel.error());
        }
        return SliceCoordinator(std::move(*kernel));
    }

    SliceCoordinator(const SliceCoordinator &) = delete;
    SliceCoordinator &operator=(const SliceCoordinator &) = delete;
    SliceCoordinator(SliceCoordinator &&) = default;
    SliceCoordinator &operator=(SliceCoordinator &&) = delete;
    ~SliceCoordinator() = default;

    // ---- read-only accessors -------------------------------------------------

    [[nodiscard]] const Kernel &kernel() const noexcept { return kernel_; }
    [[nodiscard]] Kernel &kernel() noexcept { return kernel_; }
    [[nodiscard]] std::optional<SessionGeneration> session() const noexcept { return session_; }
    [[nodiscard]] std::optional<EntityHandle> handle() const noexcept { return handle_; }
    [[nodiscard]] std::uint64_t epoch() const noexcept { return kernel_.epoch().value(); }
    [[nodiscard]] std::uint64_t memory() const noexcept { return kernel_.memory(); }
    [[nodiscard]] std::optional<JobTicket> pending_ticket() const noexcept { return pending_ticket_; }
    [[nodiscard]] bool has_pending_ticket() const noexcept { return pending_ticket_.has_value(); }
    [[nodiscard]] bool valid_handle(const EntityHandle &handle) const noexcept
    {
        return kernel_.valid_handle(handle);
    }
    [[nodiscard]] Snapshot snapshot() const { return kernel_.snapshot(); }

    [[nodiscard]] Result<JobView<std::uint64_t>> job() const { return kernel_.job(kJob); }

    // True only when `generation` names the coordinator's current session AND
    // the protocol kernel reports it as the active generation.
    [[nodiscard]] bool session_live(SessionGeneration generation) const
    {
        if (!session_.has_value() || generation != *session_)
        {
            return false;
        }
        const auto active = kernel_.active_session(kPlugin);
        if (!active || !active->has_value())
        {
            return false;
        }
        return active->value() == generation;
    }

    [[nodiscard]] const std::string &last_commit_error() const noexcept { return last_commit_error_; }
    [[nodiscard]] const std::string &last_write_error() const noexcept { return last_write_error_; }
    [[nodiscard]] const std::string &last_submit_error() const noexcept { return last_submit_error_; }

    [[nodiscard]] std::uint64_t submits() const noexcept { return submits_; }
    [[nodiscard]] std::uint64_t completions() const noexcept { return completions_; }
    [[nodiscard]] std::uint64_t commits() const noexcept { return commits_; }
    [[nodiscard]] std::uint64_t commit_rejections() const noexcept { return commit_rejections_; }
    [[nodiscard]] std::uint64_t writes() const noexcept { return writes_; }

    // Payload consumed by the next GameFrame completion. Defaults to 10.
    void QueuePayload(std::uint64_t payload) noexcept { next_payload_ = payload; }

    // ---- control-plane operations (startup / reload / epoch change) ---------

    // Attach a fresh session generation for the plugin, claim its resource,
    // retire any live handle generation, bind a new one and advance the epoch.
    // Works for the initial attach and after ReloadSession() drained the old
    // generation. The kernel enforces every bound and uniqueness rule.
    [[nodiscard]] Result<SessionGeneration> AttachSession()
    {
        auto attached = kernel_.attach(kPlugin);
        if (!attached)
        {
            return Fail(attached.error());
        }
        const SessionGeneration generation = *attached;

        auto registered = kernel_.register_resource(kPlugin, generation, kResource);
        if (!registered)
        {
            return Fail(registered.error());
        }

        auto current = kernel_.handle_of(kEntitySlot);
        if (!current)
        {
            return Fail(current.error());
        }
        if (current->has_value() && kernel_.valid_handle(**current))
        {
            auto detached = kernel_.detach_handle(kEntitySlot, (**current).generation);
            if (!detached)
            {
                return Fail(detached.error());
            }
        }
        auto bound = kernel_.bind_handle(kEntitySlot);
        if (!bound)
        {
            return Fail(bound.error());
        }
        auto next_epoch = kernel_.new_epoch();
        if (!next_epoch)
        {
            return Fail(next_epoch.error());
        }
        auto handle = kernel_.handle_of(kEntitySlot);
        if (!handle)
        {
            return Fail(handle.error());
        }
        if (!handle->has_value())
        {
            return Fail(ErrorKind::Internal, "slice: handle_of returned no handle after bind");
        }

        session_ = generation;
        handle_ = **handle;
        pending_ticket_.reset();
        return generation;
    }

    // Logical module reload: Detach the active session, FinishDrain it to dead,
    // then Attach a brand-new generation with a rotated handle and epoch.
    [[nodiscard]] Result<SessionGeneration> ReloadSession()
    {
        if (session_.has_value())
        {
            auto detached = kernel_.detach_session(kPlugin, *session_);
            if (!detached)
            {
                return Fail(detached.error());
            }
            auto drained = kernel_.finish_drain(kPlugin, *session_);
            if (!drained)
            {
                return Fail(drained.error());
            }
            session_.reset();
            handle_.reset();
            pending_ticket_.reset();
        }
        return AttachSession();
    }

    // Map/epoch advance: every handle minted in the previous epoch becomes
    // invalid; the slot's current token is re-read with the new epoch.
    [[nodiscard]] Result<void> AdvanceEpoch()
    {
        auto next_epoch = kernel_.new_epoch();
        if (!next_epoch)
        {
            return Fail(next_epoch.error());
        }
        auto handle = kernel_.handle_of(kEntitySlot);
        if (!handle)
        {
            return Fail(handle.error());
        }
        if (!handle->has_value())
        {
            return Fail(ErrorKind::Internal, "slice: handle_of returned no handle");
        }
        handle_ = **handle;
        return {};
    }

    // ---- event-driven operations (called from handlers at the safe point) ----

    [[nodiscard]] Result<JobTicket> SubmitJob()
    {
        if (!session_.has_value() || !handle_.has_value())
        {
            last_submit_error_ = "protocol: session is not active";
            return Fail(ErrorKind::Conflict, last_submit_error_);
        }
        if (pending_ticket_.has_value())
        {
            last_submit_error_ = "slice: a completion is already pending";
            return Fail(ErrorKind::Conflict, last_submit_error_);
        }
        auto ticket = kernel_.submit(kPlugin, *session_, *handle_, kJob);
        if (!ticket)
        {
            last_submit_error_ = ticket.error().message;
            return Fail(ticket.error());
        }
        last_submit_error_.clear();
        pending_ticket_ = *ticket;
        ++submits_;
        return *ticket;
    }

    struct CompletionOutcome
    {
        bool completed = false;
        bool committed = false;
        bool reclaimed = false;
    };

    // Main-thread safe-point completion for the pending ticket. `complete`
    // seals the payload; `try_commit` is the only path that applies it to mem.
    // If the kernel rejects the commit (for example the handle captured by
    // submit() belongs to an old epoch), the sealed payload is dropped through
    // reclaim_done and mem stays untouched.
    [[nodiscard]] Result<CompletionOutcome> CompleteAndCommitPending()
    {
        if (!pending_ticket_.has_value())
        {
            return Fail(ErrorKind::Conflict, "slice: no pending completion");
        }
        const JobTicket ticket = *pending_ticket_;
        CompletionOutcome outcome;

        auto completed = kernel_.complete(kJob, ticket, next_payload_);
        if (!completed)
        {
            last_commit_error_ = completed.error().message;
            return Fail(completed.error());
        }
        outcome.completed = true;
        ++completions_;

        auto committed = kernel_.try_commit(kPlugin, *session_, kJob);
        if (committed)
        {
            outcome.committed = true;
            ++commits_;
            last_commit_error_.clear();
            pending_ticket_.reset();
            return outcome;
        }
        last_commit_error_ = committed.error().message;

        // The payload is sealed in Done; only the captured owner generation
        // may reclaim it. This is the failure path for an old-epoch handle.
        auto reclaimed = kernel_.reclaim_done(kPlugin, *session_, kJob);
        if (!reclaimed)
        {
            return Fail(reclaimed.error());
        }
        outcome.reclaimed = true;
        ++commit_rejections_;
        pending_ticket_.reset();
        return outcome;
    }

    // Synchronous hook-path gate: the protocol kernel re-checks the active
    // session and valid_handle (live, generation, epoch) before running commit.
    [[nodiscard]] Result<void> TryWrite(const EntityHandle &handle, std::uint64_t op)
    {
        if (!session_.has_value())
        {
            last_write_error_ = "protocol: session is not active";
            return Fail(ErrorKind::Conflict, last_write_error_);
        }
        auto written = kernel_.try_write(kPlugin, *session_, handle, op);
        if (!written)
        {
            last_write_error_ = written.error().message;
            return Fail(written.error());
        }
        last_write_error_.clear();
        ++writes_;
        return {};
    }

private:
    explicit SliceCoordinator(Kernel kernel) : kernel_(std::move(kernel)) {}

    Kernel kernel_;
    std::optional<SessionGeneration> session_;
    std::optional<EntityHandle> handle_;
    std::optional<JobTicket> pending_ticket_;
    std::uint64_t next_payload_ = 10;
    std::string last_commit_error_;
    std::string last_write_error_;
    std::string last_submit_error_;
    std::uint64_t submits_ = 0;
    std::uint64_t completions_ = 0;
    std::uint64_t commits_ = 0;
    std::uint64_t commit_rejections_ = 0;
    std::uint64_t writes_ = 0;
};

// Observe handler for the zero-hook host hook point. It re-validates the event
// token's session generation against the coordinator (and the protocol kernel)
// before mutating anything: a stale generation is rejected even if the runtime
// still had that token installed at the moment of the callback.
//
// Not final: the test-only real-server smoke harness subclasses this handler
// to add per-event logging and stale-handle bookkeeping without changing any
// protocol/ingress semantics.
class HostSliceHandler : public IngressHandler
{
public:
    explicit HostSliceHandler(SliceCoordinator &coordinator) noexcept : coordinator_(&coordinator) {}

    [[nodiscard]] IngressVerdict OnEvent(const IngressEvent &event) override
    {
        ++events_received;
        if (event.mode != IngressMode::Observe)
        {
            ++unexpected;
            return IngressVerdict{};
        }
        if (!event.token.session.valid() || !coordinator_->session_live(event.token.session))
        {
            ++rejected_stale_session;
            return IngressVerdict{};
        }

        if (event.kind == event_kinds::ClientConnected)
        {
            ++client_connected;
            ++connected_clients;
            return IngressVerdict{};
        }
        if (event.kind == event_kinds::ClientDisconnected)
        {
            ++client_disconnected;
            if (connected_clients > 0)
            {
                --connected_clients;
            }
            return IngressVerdict{};
        }
        if (event.kind == event_kinds::ClientPutInServer)
        {
            ++put_in_server;
            auto ticket = coordinator_->SubmitJob();
            if (ticket)
            {
                ++submitted;
            }
            else
            {
                ++submit_failures;
            }
            return IngressVerdict{};
        }
        if (event.kind == event_kinds::ServerActivated)
        {
            ++server_activated;
            if (coordinator_->AdvanceEpoch())
            {
                ++epoch_advances;
            }
            else
            {
                ++epoch_failures;
            }
            return IngressVerdict{};
        }
        if (event.kind == event_kinds::GameFrame)
        {
            ++frame_ticks;
            // Test-only pause switch used by the real-server smoke harness to
            // keep a ticket pending across a real map change / ServerActivated
            // callback. Default false: all existing slice tests are unchanged.
            if (defer_completion)
            {
                return IngressVerdict{};
            }
            if (!coordinator_->has_pending_ticket())
            {
                return IngressVerdict{};
            }
            auto outcome = coordinator_->CompleteAndCommitPending();
            if (!outcome)
            {
                ++frame_failures;
                return IngressVerdict{};
            }
            if (outcome->completed)
            {
                ++completions;
            }
            if (outcome->committed)
            {
                ++commits;
            }
            if (outcome->reclaimed)
            {
                ++reclaims;
            }
            return IngressVerdict{};
        }
        ++unexpected;
        return IngressVerdict{};
    }

    // Observability for the tests (plain counters, main-thread only).
    std::uint64_t events_received = 0;
    std::uint64_t client_connected = 0;
    std::uint64_t client_disconnected = 0;
    std::uint64_t put_in_server = 0;
    std::uint64_t server_activated = 0;
    std::uint64_t frame_ticks = 0;
    std::uint64_t submitted = 0;
    std::uint64_t submit_failures = 0;
    std::uint64_t epoch_advances = 0;
    std::uint64_t epoch_failures = 0;
    std::uint64_t completions = 0;
    std::uint64_t commits = 0;
    std::uint64_t reclaims = 0;
    std::uint64_t frame_failures = 0;
    std::uint64_t rejected_stale_session = 0;
    std::uint64_t unexpected = 0;
    int connected_clients = 0;
    bool defer_completion = false;

private:
    SliceCoordinator *coordinator_;
};

// Intercept handler for the typed hook point. It never trusts the event's
// arguments: the session comes from the event token (re-validated here), the
// handle is unpacked from args[0] and both are re-checked by the protocol
// kernel's try_write gate (active session + valid_handle incl. epoch).
class HookSliceHandler final : public IngressHandler
{
public:
    explicit HookSliceHandler(SliceCoordinator &coordinator) noexcept : coordinator_(&coordinator) {}

    [[nodiscard]] IngressVerdict OnEvent(const IngressEvent &event) override
    {
        ++events_received;
        if (event.mode != IngressMode::Intercept || event.kind != kInterceptKind || event.arg_count != 2)
        {
            ++unexpected;
            return IngressVerdict{};
        }
        ++intercepts;
        if (!event.token.session.valid() || !coordinator_->session_live(event.token.session))
        {
            ++rejected_session;
            return IngressVerdict{};
        }
        const std::optional<EntityHandle> handle = UnpackHandle(event.args[0]);
        if (!handle)
        {
            ++rejected_malformed;
            return IngressVerdict{};
        }
        auto written = coordinator_->TryWrite(*handle, event.args[1]);
        if (!written)
        {
            // Old epoch, dead generation, unknown slot or stale session: the
            // protocol gate rejected the write. Fail closed: Ignore lets the
            // original target run and the verdict carries no substitute value.
            ++rejected_by_kernel;
            return IngressVerdict{};
        }
        ++accepted;
        return IngressVerdict{IngressDecision::Supercede, coordinator_->memory()};
    }

    // Observability for the tests (plain counters, main-thread only).
    std::uint64_t events_received = 0;
    std::uint64_t intercepts = 0;
    std::uint64_t accepted = 0;
    std::uint64_t rejected_session = 0;
    std::uint64_t rejected_malformed = 0;
    std::uint64_t rejected_by_kernel = 0;
    std::uint64_t unexpected = 0;

private:
    SliceCoordinator *coordinator_;
};

} // namespace vertical_slice
