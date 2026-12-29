#pragma once

// SDK-free hot-path protocol kernel (`template_protocol`).
//
// Build note: the project is built and tested with the Clang 23 strict
// toolchain. A host build with GCC or another toolchain is a local development
// draft only and is not a supported release configuration.
//
// This header is the single public entry point of the protocol kernel. It only
// depends on the C++20 standard library, `protocol_types.h` (strong identifiers)
// and `result.h` (Result/ErrorKind/Error/Fail). It never includes SDK, hook,
// worker or logging headers, and contains no global mutable state: every kernel
// object is an independent instance.
//
// ---------------------------------------------------------------------------
// State machine and operations
// ---------------------------------------------------------------------------
//
// The kernel is a C++ transcription of `formal/unified/SPEC.md` (which embeds
// `formal/callbacks/SPEC.md`): sessions and resources (active generation,
// high-water `sessGen`, draining/dead sets, per-plugin resource owners), entity
// handles (`live`, generation) and a global `epoch`, static job-to-plugin
// ownership, per-job ticket high-water marks, pending/done payloads and the
// diagnostic ghosts (`lastCommit`, `lastWriter`, `handleLastWrite`,
// `confirmedTicket`).
//
// Public commands (all return `Result<T>`):
//   attach(p)                              -> Result<SessionGeneration>
//   detach_session(p, g)                   -> Result<void>
//   finish_drain(p, g)                     -> Result<void>
//   register_resource(p, g, r)             -> Result<void>
//   unregister_resource(p, g, r)           -> Result<void>
//   bind_handle(slot)                      -> Result<void>
//   detach_handle(slot, g)                 -> Result<void>
//   new_epoch()                            -> Result<void>
//   submit(p, g, h, j)                     -> Result<JobTicket>
//   complete(j, ticket, payload)           -> Result<void>
//   reclaim_done(p, g, j)                  -> Result<void>
//   try_commit(p, g, j)                    -> Result<void>
//   try_write(p, g, h, op)                 -> Result<void>
//
// Every failed command returns an Error and leaves the *whole* protocol state
// unchanged (all tables, counters, payloads, ghosts and the domain `mem`).
// Failure priority follows the Lean model: key validation first, then the
// guards in the order documented on each method (for example `attach` reports
// session-already-active before counter exhaustion before must-drain).
//
// ---------------------------------------------------------------------------
// Domain state, `commit` and why the kernel owns `mem`
// ---------------------------------------------------------------------------
//
// `BasicProtocolKernel<State, Op, Commit>` stores the domain state (`mem_`)
// and a `Commit` functor by value (no `std::function` on the hot path). The
// functor is invoked as `commit(const Op&, const State&) -> State` and is
// required to be pure with respect to the kernel: it receives only const
// references and must not re-enter the kernel or mutate protocol tables.
//
// The kernel is the only executor of the commit gate:
//   * `try_commit(p, g, j)` has no payload/op parameter. It re-validates the
//     active session, the done job, static job ownership, the captured owner
//     generation, the captured handle and the presence of the accepted payload,
//     then calls `commit(payload, mem)` with the payload captured by the one
//     accepted `complete()`. The caller cannot substitute another operation.
//   * `try_write(p, g, h, op)` calls `commit(op, mem)` only after the direct
//     write flag and both gates (active session generation and valid handle)
//     have passed.
//   * No other command calls `commit`, and a rejected command never invokes it.
// `mem` is only observable through `memory()`; it changes only on successful
// `try_commit` / `try_write`.
//
// `InPlaceProtocolKernel<State, Op, Domain>` implements the in-place route,
// Validate -> Apply) beside the legacy copy-commit kernel. Both share the same
// `ProtocolTables`/`ProtocolTypedCore` state machine, layout and error
// priorities; the new kernel's hot gates return the compact, allocation-free
// `ProtocolOutcome` (`try_write`/`try_commit` are `noexcept`, failure leaves
// every field and `mem` unchanged) and apply the domain state in place through
// `Domain::Apply(const Op&, State&) const noexcept` after an optional
// `Domain::Validate(const Op&, const State&) const noexcept` (non-zero code ->
// `ProtocolStatus::DomainRejected`). `ToError` is the cold boundary that maps
// an outcome back to the exact baseline `ErrorKind`/message table. The legacy
// kernel keeps its `Result<T>` API, error strings and commit-exception
// containment unchanged. This is an engineering equivalence backed by tests
// and the abstract `formal/apply-bridge` obligations, not a C++ refinement
// proof.
//
// A `Commit` callable may be `noexcept`; when it is not provably non-throwing,
// the kernel catches any exception it raises and reports
// `ErrorKind::Internal` (`"protocol: domain commit threw"`) with the complete
// protocol state unchanged. `State` and `Op` must be nothrow move
// constructible/assignable (checked with `static_assert`) so that applying a
// committed result cannot throw after the gate succeeded. Returning Error values
// may allocate the message string, and `snapshot()`/queries copy values, so
// `std::bad_alloc` remains the only exception that can escape those paths; no
// other exception escapes the public API.
//
// ---------------------------------------------------------------------------
// Identifier tables: closed world, no implicit insertion
// ---------------------------------------------------------------------------
//
// `ProtocolLayout` supplies, once at construction, the complete and immutable
// set of PluginId, ResourceSlotId, EntitySlotId and JobBinding (JobId ->
// PluginId). Lookups use immutable open-addressing `FlatIdIndex` tables built
// once at construction; unknown or zero identifiers are never inserted and
// fail with `ErrorKind::InvalidArgument`:
//   - keyed commands fail when `plugin`, `job`, `resource` or `slot` is not in
//     the layout (this check runs before every state guard);
//   - an `EntityHandle` passed to `submit`/`try_write`/`valid_handle` whose slot
//     is unknown is simply not a valid handle (`"protocol: handle is invalid"`).
// Empty tables are legal: every keyed command then fails closed with
// InvalidArgument. `new_epoch()` is global and still works.
//
// A zero identifier is reserved as "invalid/absent" and is not representable
// by the strong identifier types (TryFromValue(0) is nullopt, Valid requires a
// non-zero value, there is no default constructor). The layout validation
// below still rejects zero/duplicate identifiers defensively for forged or
// future decoded input. Duplicate identifiers and a job binding that
// references an unregistered plugin are rejected by `Create` with
// InvalidArgument.
//
// ---------------------------------------------------------------------------
// Error classification (deterministic message for every failure)
// ---------------------------------------------------------------------------
//
// Formal error          ErrorKind        message
// --------------------  ---------------  ---------------------------------------
// unknown plugin        InvalidArgument  protocol: unknown plugin id
// unknown resource      InvalidArgument  protocol: unknown resource slot
// unknown entity slot   InvalidArgument  protocol: unknown entity slot
// unknown job           InvalidArgument  protocol: unknown job id
// sessionActive         Conflict         protocol: session already active
// counterExhausted      Conflict         protocol: session generation bound exhausted
//                                        protocol: entity generation bound exhausted
//                                        protocol: epoch bound exhausted
//                                        protocol: job ticket bound exhausted
// mustDrain             Conflict         protocol: session must drain before attach
// sessionInactive       Conflict         protocol: session is not active
// resourceBusy          Conflict         protocol: resource slot already owned
// ownerMismatch         Permission       protocol: resource owner mismatch
//                                        protocol: job owner mismatch
// notDraining           NotFound         protocol: session generation is not draining
// slotLive              Conflict         protocol: entity slot already live
// staleHandle           Conflict         protocol: handle is stale
// jobBusy               Conflict         protocol: job is busy
// invalidHandle         Conflict         protocol: handle is invalid
// jobNotPending         Conflict         protocol: job is not pending
// staleTicket           Conflict         protocol: ticket is stale
// jobNotDone            Conflict         protocol: job is not done
// missingPayload        NotFound         protocol: accepted payload missing
// directWriteDisabled   Permission       protocol: direct write is disabled
// commit threw          Internal         protocol: domain commit threw
// allocation failed     Internal         protocol: allocation failed
// invariant violation   Internal         protocol invariant: <detail>
//
// `check_invariants()` reports the first violated U1..U6 property with an
// Internal error whose message starts with `protocol invariant: `.
//
// ---------------------------------------------------------------------------
// Bounds
// ---------------------------------------------------------------------------
//
// `sessGen`, per-slot generation, `epoch` and per-job ticket are uint64
// counters starting at 0. An increment happens only when the current value is
// strictly below the configured maximum, so `counter + 1` always fits in
// uint64_t and a counter can never wrap or reuse a value. `max_* == 0` disables
// the corresponding incrementing command (it fails closed; no state changes).
// These are explicit implementation bounds; no machine-integer proof is
// claimed.
//
// ---------------------------------------------------------------------------
// Threading and reentrancy
// ---------------------------------------------------------------------------
//
// The protocol tables model writers on the game main thread only. The caller
// must serialize every operation on one kernel instance on a single owner
// thread (the main-thread safe point); worker/async threads only deliver
// completion event values and must never call into the kernel directly. The
// kernel contains no locks, atomics or internal queues. `commit` must not call
// back into the kernel.
//
// ---------------------------------------------------------------------------
// Diagnostic state
// ---------------------------------------------------------------------------
//
// `snapshot()` returns a self-describing value copy of all mutable state
// (sessions/resources, handle slots, epoch, jobs with payloads, ghosts and
// `mem`) and is intended for tests and host diagnostics, not for the hot path.
// `job()`, `session()`, `active_session()`, `handle_of()`, `valid_handle()`,
// `epoch()`, `memory()`, `config()` and `layout()` are read-only accessors.
// Invariants U1..U6 of `formal/unified/SPEC.md` are checked by
// `check_invariants()` / `self_check()` unconditionally (never compiled out).

#include "template_ext/detail/protocol_status.h"
#include "template_ext/protocol_types.h"
#include "template_ext/result.h"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace template_ext
{

// ---------------------------------------------------------------------------
// Configuration and immutable layout
// ---------------------------------------------------------------------------

// All member combinations are valid; there is no cross-field validation rule.
// The default-constructed configuration denies every incrementing command
// (all maxima are 0) and disables direct writes.
struct ProtocolConfig
{
    bool allow_overlap = false;
    bool enable_direct_write = false;
    std::uint64_t max_sess_gen = 0;
    std::uint64_t max_slot_gen = 0;
    std::uint64_t max_epoch = 0;
    std::uint64_t max_ticket = 0;

    friend constexpr bool operator==(const ProtocolConfig &,
                                     const ProtocolConfig &) noexcept = default;
};

// Static job -> plugin ownership. The binding is captured at construction and
// can never be changed afterwards.
struct JobBinding
{
    JobId job;
    PluginId plugin;

    friend constexpr bool operator==(JobBinding, JobBinding) noexcept = default;
};

// Closed-world identifier tables. Every vector lists the complete set of known
// identifiers for that key space; order is preserved for snapshot/job output
// and has no semantic meaning. All identifiers must be non-zero and unique, and
// every job's plugin must be present in `plugins`; otherwise construction fails
// with InvalidArgument and no kernel is produced.
struct ProtocolLayout
{
    std::vector<PluginId> plugins;
    std::vector<ResourceSlotId> resources;
    std::vector<EntitySlotId> entity_slots;
    std::vector<JobBinding> jobs;
};

// ---------------------------------------------------------------------------
// Read-only views (value copies; used by snapshot() and queries)
// ---------------------------------------------------------------------------

enum class JobState : std::uint8_t
{
    Idle = 0,
    Pending = 1,
    Done = 2,
};

struct CommitRecord
{
    PluginId plugin;
    SessionGeneration generation;
    EntityHandle handle;

    friend constexpr bool operator==(CommitRecord, CommitRecord) noexcept = default;
};

struct ResourceOwnerView
{
    ResourceSlotId resource;
    // nullopt means the resource slot is free for this plugin.
    std::optional<SessionGeneration> generation;

    friend constexpr bool operator==(ResourceOwnerView,
                                     ResourceOwnerView) noexcept = default;
};

struct SessionView
{
    PluginId plugin;
    // nullopt is the formal "absent" value: no active session / no generation
    // issued yet / no writer since the last lifecycle edge.
    std::optional<SessionGeneration> active;
    std::optional<SessionGeneration> sess_gen;
    std::vector<SessionGeneration> draining;
    std::vector<SessionGeneration> dead;
    // One entry per declared resource slot, in layout order; a nullopt
    // generation means the resource slot is free for this plugin.
    std::vector<ResourceOwnerView> resources;
    std::optional<SessionGeneration> last_writer;

    friend bool operator==(const SessionView &, const SessionView &) = default;
};

struct HandleSlotView
{
    EntitySlotId slot;
    bool live = false;
    // nullopt means the slot was never bound (no generation issued).
    std::optional<EntityGeneration> generation;

    friend constexpr bool operator==(HandleSlotView,
                                     HandleSlotView) noexcept = default;
};

template <typename Op> struct JobView
{
    JobId job;
    PluginId plugin;
    JobState state = JobState::Idle;
    // Captured owner token. Both are nullopt exactly while the job is idle;
    // the captured handle is ignored (and cleared) for idle rows.
    std::optional<SessionGeneration> owner_gen;
    std::optional<EntityHandle> owner_handle;
    // `ticket` is the per-job high-water mark and is retained across
    // completion/commit/reclaim (nullopt before the first ticket is issued).
    // `confirmed_ticket` is the diagnostic ghost of the one accepted pending
    // -> done completion (nullopt outside Done).
    std::optional<JobTicket> ticket;
    std::optional<JobTicket> confirmed_ticket;
    // Present exactly while the job is Done; this payload is sealed against
    // overwrites until the job leaves Done.
    std::optional<Op> payload;

    friend bool operator==(const JobView &, const JobView &) = default;
};

template <typename State, typename Op> struct ProtocolSnapshot
{
    std::vector<SessionView> sessions;
    std::vector<HandleSlotView> handles;
    // Epoch is a zero-based counter: Epoch::FromValue(0) is the legal initial
    // round, so it is never wrapped in optional here.
    Epoch epoch;
    std::vector<JobView<Op>> jobs;
    std::optional<CommitRecord> last_commit;
    std::optional<EntityHandle> handle_last_write;
    State memory;

    friend bool operator==(const ProtocolSnapshot &,
                           const ProtocolSnapshot &) = default;
};

// ---------------------------------------------------------------------------
// Slot metadata (compact layout; read-only view for hot worlds)
// ---------------------------------------------------------------------------

// One entry per declared entity slot, contiguous and stable for the lifetime
// of the kernel. `gen` and `live` are merged so bind/detach/valid_handle touch
// one cache line; `reserved` makes the tail padding explicit and zero-filled
// (live is never packed into the high bits of gen: max_slot_gen may reach the
// uint64 boundary). 16 bytes on both 32- and 64-bit targets, no pointer
// members. The span returned by `slot_metas()` is read-only: it transfers no
// signing authority and is not a second source of truth.
struct SlotMeta
{
    std::uint64_t gen = 0;
    std::uint8_t live = 0;
    std::uint8_t reserved[7] = {};

    friend constexpr bool operator==(SlotMeta, SlotMeta) noexcept = default;
};

static_assert(sizeof(SlotMeta) == 16,
              "SlotMeta must stay 16 bytes on 32- and 64-bit targets");
static_assert(alignof(SlotMeta) == alignof(std::uint64_t),
              "SlotMeta must not amplify alignment beyond uint64_t");
static_assert(std::is_trivially_copyable_v<SlotMeta>,
              "SlotMeta must be trivially copyable");

} // namespace template_ext

// Shared tables/guards/typed core. Included after the public
// value types above because the detail header relies on them.
#include "template_ext/detail/protocol_tables.h"

namespace template_ext
{

// ---------------------------------------------------------------------------
// BasicProtocolKernel (legacy copy-commit path)
// ---------------------------------------------------------------------------

// `Commit` is called as `commit(const Op&, const State&) -> State`; the result
// (implicitly converted to State) becomes the new domain state. `Commit` is
// stored by value; it should be small and cheap to copy at construction.
template <typename State, typename Op, typename Commit>
    requires protocol_detail::ProtocolCommitFn<Commit, State, Op>
class BasicProtocolKernel
{
    static_assert(
        std::is_nothrow_move_constructible_v<State> &&
            std::is_nothrow_move_assignable_v<State>,
        "BasicProtocolKernel requires State to be nothrow move "
        "constructible and nothrow move assignable");
    static_assert(std::is_nothrow_move_constructible_v<Op>,
                  "BasicProtocolKernel requires Op to be nothrow move "
                  "constructible");

public:
    using StateType = State;
    using OpType = Op;
    using CommitType = Commit;

    // Validates the layout and builds the immutable kernel. Fails with
    // InvalidArgument if any identifier is zero or duplicated, or if a job
    // binding references a plugin that is not declared in `layout.plugins`.
    // No protocol operation is possible on a kernel that was not created this
    // way. The immutable tables, guards and typed core are shared with
    // InPlaceProtocolKernel; only the commit step differs (copy-commit here).
    [[nodiscard]] static Result<BasicProtocolKernel>
    Create(ProtocolConfig config, ProtocolLayout layout, State initial_mem,
           Commit commit)
    {
        auto core = protocol_detail::ProtocolTypedCore<State, Op>::Create(
            std::move(config), std::move(layout), std::move(initial_mem));
        if (!core)
        {
            return Fail(core.error());
        }
        return BasicProtocolKernel(std::move(*core), std::move(commit));
    }

    // -----------------------------------------------------------------------
    // Sessions and resources
    // -----------------------------------------------------------------------

    // Success iff active == 0, sessGen < max_sess_gen and
    // (allow_overlap or draining is empty). On success: g = sessGen + 1 is
    // issued, active = sessGen = g, lastCommit is cleared and lastWriter[p] is
    // cleared. Nothing else changes (draining/dead/resources/handles/jobs/mem
    // are untouched). Returns the new generation.
    [[nodiscard]] Result<SessionGeneration> attach(PluginId plugin)
    {
        std::uint64_t generation = 0;
        const ProtocolOutcome outcome = core_.Attach(plugin, generation);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return SessionGeneration::Valid(generation);
    }

    // Success iff g > 0 and active[p] == g. On success: active = 0, every
    // resource slot of p owned by g is released, g is inserted into draining,
    // lastCommit and lastWriter[p] are cleared. sessGen is retained so g can
    // never become active again.
    [[nodiscard]] Result<void> detach_session(PluginId plugin,
                                              SessionGeneration generation)
    {
        const ProtocolOutcome outcome =
            core_.DetachSession(plugin, generation);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // Success iff g > 0 and g is in draining[p]. On success g moves from
    // draining[p] to dead[p]; nothing else changes (no ghost is touched).
    [[nodiscard]] Result<void> finish_drain(PluginId plugin,
                                            SessionGeneration generation)
    {
        const ProtocolOutcome outcome =
            core_.FinishDrain(plugin, generation);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // Success iff g > 0, active[p] == g and the resource slot of p is free.
    // On success the slot becomes owned by generation g. No other state (jobs,
    // handles, ghosts, mem) changes.
    [[nodiscard]] Result<void> register_resource(PluginId plugin,
                                                 SessionGeneration generation,
                                                 ResourceSlotId resource)
    {
        const ProtocolOutcome outcome =
            core_.RegisterResource(plugin, generation, resource);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // Success iff g > 0, active[p] == g and the resource slot of p is owned by
    // g. On success the slot is released. No other state changes.
    [[nodiscard]] Result<void>
    unregister_resource(PluginId plugin, SessionGeneration generation,
                        ResourceSlotId resource)
    {
        const ProtocolOutcome outcome =
            core_.UnregisterResource(plugin, generation, resource);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // -----------------------------------------------------------------------
    // Handles and epoch
    // -----------------------------------------------------------------------

    // Success iff the slot is not live and gen < max_slot_gen. On success:
    // gen += 1, live = true, lastCommit and handleLastWrite are cleared. The
    // new handle can be read with handle_of(slot).
    [[nodiscard]] Result<void> bind_handle(EntitySlotId slot)
    {
        const ProtocolOutcome outcome = core_.BindHandle(slot);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // Success iff the slot is live, gen[slot] == g and g > 0. On success:
    // live = false (the generation is retained and never reissued),
    // lastCommit and handleLastWrite are cleared. Nothing else changes.
    [[nodiscard]] Result<void> detach_handle(EntitySlotId slot,
                                             EntityGeneration generation)
    {
        const ProtocolOutcome outcome =
            core_.DetachHandle(slot, generation);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // Success iff epoch < max_epoch. On success epoch += 1 and both lastCommit
    // and handleLastWrite are cleared, invalidating every handle minted in the
    // old epoch (valid_handle compares the epoch).
    [[nodiscard]] Result<void> new_epoch()
    {
        const ProtocolOutcome outcome = core_.NewEpoch();
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // -----------------------------------------------------------------------
    // Asynchronous job path
    // -----------------------------------------------------------------------

    // Success iff g > 0, active[p] == g, jobPlugin[j] == p, job j is idle,
    // valid_handle(h) and jobTicket[j] < max_ticket. On success:
    // ticket += 1 is returned, the job becomes pending owned by (p, g, h), and
    // its payload/confirmation are cleared. mem and all ghosts except the
    // job's own payload/confirmation are untouched.
    [[nodiscard]] Result<JobTicket> submit(PluginId plugin,
                                           SessionGeneration generation,
                                           EntityHandle handle, JobId job)
    {
        std::uint64_t ticket = 0;
        const ProtocolOutcome outcome =
            core_.Submit(plugin, generation, handle, job, ticket);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return JobTicket::Valid(ticket);
    }

    // Main-thread safe-point completion handler. Success iff the job is pending
    // and ticket == jobTicket[j] (a zero ticket can never match a reachable
    // pending job). On success: pending -> done, the payload is stored and the
    // confirmed ticket ghost records the accepted ticket. The job owner,
    // ticket, other jobs, session/handle/resource tables, mem and the other
    // ghosts are unchanged. A pending job is the only state that accepts a
    // completion, so a repeated or late completion can never overwrite a done
    // payload, even with the same ticket.
    [[nodiscard]] Result<void> complete(JobId job, JobTicket ticket,
                                        Op payload)
    {
        const ProtocolOutcome outcome =
            core_.Complete(job, ticket, std::move(payload));
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // Success iff g > 0, the job is done, jobPlugin[j] == p and the captured
    // owner generation == g. The session need not be active and the captured
    // handle need not be valid. On success: the job returns to idle with its
    // owner token and payload cleared; the ticket high-water mark is retained;
    // mem and all commit/lifecycle ghosts are untouched. Pending jobs cannot be
    // reclaimed. An old-generation reclaim is rejected once a new task owns the
    // slot.
    [[nodiscard]] Result<void> reclaim_done(PluginId plugin,
                                            SessionGeneration generation,
                                            JobId job)
    {
        const ProtocolOutcome outcome =
            core_.ReclaimDone(plugin, generation, job);
        if (!outcome.ok())
        {
            return Fail(ToError(outcome));
        }
        return {};
    }

    // Commit gate for accepted asynchronous work. There is deliberately no
    // payload/op parameter: the only operation that can be committed is the
    // payload accepted by complete() for this job, and the handle is the one
    // captured by submit() (never rebuilt from the current slot tables).
    //
    // Success iff g > 0, active[p] == g, jobPlugin[j] == p, the job is done
    // with captured owner generation g, the captured handle is still valid,
    // and the accepted payload is present. On success: mem := commit(payload,
    // mem), lastCommit := (p, g, h), lastWriter[p] := g,
    // handleLastWrite := h, and the job returns to idle with owner/payload/
    // confirmation cleared while its ticket is retained. Other jobs, sessions,
    // resources, handles and the epoch are untouched. Any guard failure leaves
    // the complete state unchanged and does not invoke commit.
    [[nodiscard]] Result<void> try_commit(PluginId plugin,
                                          SessionGeneration generation,
                                          JobId job)
    {
        protocol_detail::CommitGate gate{};
        const ProtocolOutcome gate_outcome =
            core_.ValidateCommitGate(plugin, generation, job, gate);
        if (!gate_outcome.ok())
        {
            return Fail(ToError(gate_outcome));
        }
        const std::optional<Op> &payload = core_.PayloadSlot(gate.job_index);
        if (!payload.has_value())
        {
            return Fail(ToError(
                ProtocolOutcome{ProtocolStatus::MissingPayload, 0}));
        }

        std::optional<State> next_memory;
        if (!ComputeNextMemory(*payload, next_memory))
        {
            return Fail(ErrorKind::Internal, "protocol: domain commit threw");
        }

        // Everything below is noexcept for nothrow-movable State/Op: mem_/State
        // moves are nothrow, the remaining protocol fields are scalars,
        // optionals of trivial types or optional<Op>::reset().
        core_.mem = std::move(*next_memory);
        core_.RecordCommitSuccess(plugin, generation, gate);
        return {};
    }

    // -----------------------------------------------------------------------
    // Direct synchronous write
    // -----------------------------------------------------------------------

    // Success iff enable_direct_write, g > 0, active[p] == g and valid_handle(h)
    // all hold. On success: mem := commit(op, mem), lastCommit := (p, g, h),
    // lastWriter[p] := g, handleLastWrite := h. Sessions, resources, handle
    // tables, epoch and every job/ticket/payload are untouched. Disabled
    // direct writes, stale sessions, stale handles, dead slots and old epochs
    // are rejected with the whole state unchanged; commit is not invoked.
    [[nodiscard]] Result<void> try_write(PluginId plugin,
                                         SessionGeneration generation,
                                         EntityHandle handle, const Op &op)
    {
        protocol_detail::WriteGate gate{};
        const ProtocolOutcome gate_outcome =
            core_.ValidateWriteGate(plugin, generation, handle, gate);
        if (!gate_outcome.ok())
        {
            return Fail(ToError(gate_outcome));
        }

        std::optional<State> next_memory;
        if (!ComputeNextMemory(op, next_memory))
        {
            return Fail(ErrorKind::Internal, "protocol: domain commit threw");
        }

        core_.mem = std::move(*next_memory);
        core_.RecordWriteSuccess(plugin, generation, handle, gate);
        return {};
    }

    // -----------------------------------------------------------------------
    // Read-only queries
    // -----------------------------------------------------------------------

    [[nodiscard]] const ProtocolConfig &config() const noexcept
    {
        return core_.Config();
    }

    [[nodiscard]] const ProtocolLayout &layout() const noexcept
    {
        return core_.Layout();
    }

    [[nodiscard]] const State &memory() const noexcept { return core_.mem; }

    // Current round/map epoch. Epoch::FromValue(0) is the legal initial round
    // before the first new_epoch(); the value is never absent.
    [[nodiscard]] Epoch epoch() const noexcept { return core_.EpochValue(); }

    [[nodiscard]] bool has_plugin(PluginId plugin) const noexcept
    {
        return core_.HasPlugin(plugin);
    }

    [[nodiscard]] bool has_resource(ResourceSlotId resource) const noexcept
    {
        return core_.HasResource(resource);
    }

    [[nodiscard]] bool has_entity_slot(EntitySlotId slot) const noexcept
    {
        return core_.HasEntitySlot(slot);
    }

    [[nodiscard]] bool has_job(JobId job) const noexcept
    {
        return core_.HasJob(job);
    }

    // ValidHandle(h) := live[h.slot] && gen[h.slot] == h.generation &&
    //                   h.generation > 0 && epoch == h.epoch.
    // Unknown slots are never valid; the zero-identifier checks below remain
    // as defensive runtime guards even though the strong types cannot
    // represent zero. This predicate does not allocate or throw.
    [[nodiscard]] bool valid_handle(EntityHandle handle) const noexcept
    {
        return core_.ValidHandle(handle);
    }

    // The current handle token for a declared slot: {slot, gen, epoch}, or
    // nullopt when no generation has ever been issued for the slot (never
    // bound). A dead slot whose generation is non-zero still returns its
    // (currently invalid) token; valid_handle() tells whether a token passes
    // the gates. Unknown slots fail with InvalidArgument.
    [[nodiscard]] Result<std::optional<EntityHandle>>
    handle_of(EntitySlotId slot) const
    {
        return core_.HandleOf(slot);
    }

    // Active generation of a declared plugin, or nullopt while no session is
    // active. Unknown plugin identifiers fail with InvalidArgument.
    [[nodiscard]] Result<std::optional<SessionGeneration>>
    active_session(PluginId plugin) const
    {
        return core_.ActiveSession(plugin);
    }

    // Per-plugin session/resource view. Unknown plugin -> InvalidArgument.
    [[nodiscard]] Result<SessionView> session(PluginId plugin) const
    {
        return core_.Session(plugin);
    }

    // Per-job view, including the ticket high-water mark, confirmation ghost
    // and a copy of the accepted payload (present only while Done). Unknown job
    // -> InvalidArgument.
    [[nodiscard]] Result<JobView<Op>> job(JobId job_id) const
    {
        return core_.Job(job_id);
    }

    // Value copy of all mutable protocol state. Allocates and copies the
    // payloads and the domain state; intended for tests/diagnostics.
    [[nodiscard]] ProtocolSnapshot<State, Op> snapshot() const
    {
        return core_.Snapshot();
    }

    // Debug oracle for the reachable-state invariants (U1..U6 of
    // formal/unified/SPEC.md). It is always compiled in. Returns Ok when every
    // property holds, otherwise Internal with a message naming the property.
    // See InPlaceProtocolKernel for the full U1..U6 list; both kernels share the
    // same implementation (`ProtocolTypedCore::CheckInvariants`).
    [[nodiscard]] Result<void> check_invariants() const
    {
        return core_.CheckInvariants();
    }

    // Convenience predicate around check_invariants() for tests. Not noexcept
    // because building the diagnostic error on failure may allocate.
    [[nodiscard]] bool self_check() const { return core_.SelfCheck(); }

    // Read-only, stable, contiguous per-slot metadata view (HotWorld
    // consumer). Transfers no signing authority.
    [[nodiscard]] std::span<const SlotMeta> slot_metas() const noexcept
    {
        return core_.SlotMetas();
    }

private:
    BasicProtocolKernel(protocol_detail::ProtocolTypedCore<State, Op> core,
                        Commit commit)
        : core_(std::move(core)), commit_(std::move(commit))
    {
    }

    // Invokes commit(op, mem_) into `next_memory` without touching any protocol
    // state. Returns false only when a throwing commit raised; the caller then
    // reports Internal with all state unchanged.
    [[nodiscard]] bool ComputeNextMemory(const Op &op,
                                         std::optional<State> &next_memory) const
    {
        if constexpr (
            noexcept(State(std::declval<const Commit &>()(
                std::declval<const Op &>(), std::declval<const State &>()))) &&
            std::is_nothrow_move_constructible_v<State>)
        {
            next_memory.emplace(commit_(op, core_.mem));
            return true;
        }
        else
        {
            try
            {
                next_memory.emplace(commit_(op, core_.mem));
                return true;
            }
            catch (...)
            {
                return false;
            }
        }
    }

    protocol_detail::ProtocolTypedCore<State, Op> core_;
    Commit commit_;
};

// ---------------------------------------------------------------------------
// InPlaceProtocolKernel (Validate -> Apply)
// ---------------------------------------------------------------------------

// Hot commit path (`try_write` / `try_commit`) is fixed:
//   1) shared protocol gate (read-only, compact ProtocolOutcome on failure);
//   2) optional Domain::Validate(op, state) (read-only; non-zero code ->
//      DomainRejected{code}, zero protocol/domain writes);
//   3) Domain::Apply(op, state) (noexcept, in place, cannot fail/allocate);
//   4) protocol side effects (ghosts, last_writer, job reset / payload reset).
// Every failure returns before the first write, so a failed call leaves the
// whole state (State, payloads, jobs, sessions, handles, ghosts) unchanged.
// Both hot methods are unconditionally `noexcept` and allocate nothing.
//
// Cold control commands return ProtocolOutcome (success Ok; failures carry the
// compact code, cold-formatted with ToError). On a successful `attach`, read
// the issued generation with `active_session(plugin)`; on a successful
// `submit`, read the issued ticket from `job(job).ticket` (cold queries).
//
// Domain policy (stored by value; no std::function):
//   void Apply(const Op&, State&) const noexcept                 (required)
//   std::uint8_t Validate(const Op&, const State&) const noexcept (optional;
//       absent means "always accept", code 0 means accept)
// The DomainSpec obligations of formal/apply-bridge (validate=0 iff legacy
// commit succeeds; Apply result == legacy commit result) are the domain
// author's responsibility and are verified by C++ differential tests, not
// proved by Lean or by this class.
template <typename State, typename Op, typename Domain>
    requires protocol_detail::ProtocolDomainApply<Domain, Op, State>
class InPlaceProtocolKernel
{
    static_assert(
        std::is_nothrow_move_constructible_v<State> &&
            std::is_nothrow_move_assignable_v<State>,
        "InPlaceProtocolKernel requires State to be nothrow move constructible "
        "and nothrow move assignable");
    static_assert(std::is_nothrow_move_constructible_v<Op>,
                  "InPlaceProtocolKernel requires Op to be nothrow move "
                  "constructible");
    static_assert(std::is_nothrow_destructible_v<Op>,
                  "InPlaceProtocolKernel requires Op to be nothrow destructible "
                  "(try_commit resets the accepted payload without throwing)");

public:
    using StateType = State;
    using OpType = Op;
    using DomainType = Domain;

    // Same layout validation and errors as BasicProtocolKernel::Create.
    [[nodiscard]] static Result<InPlaceProtocolKernel>
    Create(ProtocolConfig config, ProtocolLayout layout, State initial_mem,
           Domain domain)
    {
        auto core = protocol_detail::ProtocolTypedCore<State, Op>::Create(
            std::move(config), std::move(layout), std::move(initial_mem));
        if (!core)
        {
            return Fail(core.error());
        }
        return InPlaceProtocolKernel(std::move(*core), std::move(domain));
    }

    // -----------------------------------------------------------------------
    // Cold control commands: ProtocolOutcome, no Error string construction.
    // (detach_session/finish_drain may still grow a cold vector; allocation
    // failure is caught and reported as AllocationFailed with zero changes.)
    // -----------------------------------------------------------------------

    [[nodiscard]] ProtocolOutcome attach(PluginId plugin) noexcept
    {
        std::uint64_t generation = 0;
        return core_.Attach(plugin, generation);
    }

    [[nodiscard]] ProtocolOutcome
    detach_session(PluginId plugin, SessionGeneration generation) noexcept
    {
        return core_.DetachSession(plugin, generation);
    }

    [[nodiscard]] ProtocolOutcome
    finish_drain(PluginId plugin, SessionGeneration generation) noexcept
    {
        return core_.FinishDrain(plugin, generation);
    }

    [[nodiscard]] ProtocolOutcome
    register_resource(PluginId plugin, SessionGeneration generation,
                      ResourceSlotId resource) noexcept
    {
        return core_.RegisterResource(plugin, generation, resource);
    }

    [[nodiscard]] ProtocolOutcome
    unregister_resource(PluginId plugin, SessionGeneration generation,
                        ResourceSlotId resource) noexcept
    {
        return core_.UnregisterResource(plugin, generation, resource);
    }

    [[nodiscard]] ProtocolOutcome bind_handle(EntitySlotId slot) noexcept
    {
        return core_.BindHandle(slot);
    }

    [[nodiscard]] ProtocolOutcome
    detach_handle(EntitySlotId slot, EntityGeneration generation) noexcept
    {
        return core_.DetachHandle(slot, generation);
    }

    [[nodiscard]] ProtocolOutcome new_epoch() noexcept
    {
        return core_.NewEpoch();
    }

    [[nodiscard]] ProtocolOutcome
    submit(PluginId plugin, SessionGeneration generation, EntityHandle handle,
           JobId job) noexcept
    {
        std::uint64_t ticket = 0;
        return core_.Submit(plugin, generation, handle, job, ticket);
    }

    [[nodiscard]] ProtocolOutcome
    complete(JobId job, JobTicket ticket, Op payload) noexcept
    {
        return core_.Complete(job, ticket, std::move(payload));
    }

    [[nodiscard]] ProtocolOutcome
    reclaim_done(PluginId plugin, SessionGeneration generation,
                 JobId job) noexcept
    {
        return core_.ReclaimDone(plugin, generation, job);
    }

    // -----------------------------------------------------------------------
    // Hot commit gates (noexcept, allocation-free, failure leaves state
    // unchanged)
    // -----------------------------------------------------------------------

    [[nodiscard]] ProtocolOutcome
    try_commit(PluginId plugin, SessionGeneration generation,
               JobId job) noexcept
    {
        protocol_detail::CommitGate gate{};
        const ProtocolOutcome gate_outcome =
            core_.ValidateCommitGate(plugin, generation, job, gate);
        if (!gate_outcome.ok())
        {
            return gate_outcome;
        }

        // The payload lives out of line (ProtocolTypedCore::job_payloads); the
        // gate validated every protocol field, this checks its presence.
        const std::optional<Op> &payload = core_.PayloadSlot(gate.job_index);
        if (!payload.has_value())
        {
            return ProtocolOutcome{ProtocolStatus::MissingPayload, 0};
        }
        const Op &op = *payload;

        if constexpr (protocol_detail::ProtocolDomainValidate<Domain, Op,
                                                              State>)
        {
            const std::uint8_t code = static_cast<std::uint8_t>(
                domain_.Validate(op, core_.mem));
            if (code != 0)
            {
                return ProtocolOutcome{ProtocolStatus::DomainRejected, code};
            }
        }

        domain_.Apply(op, core_.mem);
        core_.RecordCommitSuccess(plugin, generation, gate);
        return gate_outcome;
    }

    [[nodiscard]] ProtocolOutcome
    try_write(PluginId plugin, SessionGeneration generation,
              EntityHandle handle, const Op &op) noexcept
    {
        protocol_detail::WriteGate gate{};
        const ProtocolOutcome gate_outcome =
            core_.ValidateWriteGate(plugin, generation, handle, gate);
        if (!gate_outcome.ok())
        {
            return gate_outcome;
        }

        if constexpr (protocol_detail::ProtocolDomainValidate<Domain, Op,
                                                              State>)
        {
            const std::uint8_t code = static_cast<std::uint8_t>(
                domain_.Validate(op, core_.mem));
            if (code != 0)
            {
                return ProtocolOutcome{ProtocolStatus::DomainRejected, code};
            }
        }

        domain_.Apply(op, core_.mem);
        core_.RecordWriteSuccess(plugin, generation, handle, gate);
        return gate_outcome;
    }

    // -----------------------------------------------------------------------
    // Read-only queries (same shapes as BasicProtocolKernel)
    // -----------------------------------------------------------------------

    [[nodiscard]] const ProtocolConfig &config() const noexcept
    {
        return core_.Config();
    }

    [[nodiscard]] const ProtocolLayout &layout() const noexcept
    {
        return core_.Layout();
    }

    [[nodiscard]] const State &memory() const noexcept { return core_.mem; }

    [[nodiscard]] Epoch epoch() const noexcept { return core_.EpochValue(); }

    [[nodiscard]] bool has_plugin(PluginId plugin) const noexcept
    {
        return core_.HasPlugin(plugin);
    }

    [[nodiscard]] bool has_resource(ResourceSlotId resource) const noexcept
    {
        return core_.HasResource(resource);
    }

    [[nodiscard]] bool has_entity_slot(EntitySlotId slot) const noexcept
    {
        return core_.HasEntitySlot(slot);
    }

    [[nodiscard]] bool has_job(JobId job) const noexcept
    {
        return core_.HasJob(job);
    }

    [[nodiscard]] bool valid_handle(EntityHandle handle) const noexcept
    {
        return core_.ValidHandle(handle);
    }

    [[nodiscard]] Result<std::optional<EntityHandle>>
    handle_of(EntitySlotId slot) const
    {
        return core_.HandleOf(slot);
    }

    [[nodiscard]] Result<std::optional<SessionGeneration>>
    active_session(PluginId plugin) const
    {
        return core_.ActiveSession(plugin);
    }

    [[nodiscard]] Result<SessionView> session(PluginId plugin) const
    {
        return core_.Session(plugin);
    }

    [[nodiscard]] Result<JobView<Op>> job(JobId job_id) const
    {
        return core_.Job(job_id);
    }

    [[nodiscard]] ProtocolSnapshot<State, Op> snapshot() const
    {
        return core_.Snapshot();
    }

    // U1 sessions/resources: sessGen <= max_sess_gen; active == 0 or
    //    active == sessGen; draining/dead are strictly increasing, lie in
    //    1..sessGen, are disjoint and exclude the active generation; a resource
    //    owner is 0 or the active generation; without allow_overlap an active
    //    generation implies draining is empty; lastWriter[p] is 0 or active[p].
    // U2 handles/bounds: gen <= max_slot_gen; epoch <= max_epoch; live => gen > 0;
    //    handleLastWrite, when present, is a currently valid handle.
    // U3 jobs/tickets: jobTicket <= max_ticket; non-idle => ticket > 0 and
    //    owner_gen in 1..sessGen[jobPlugin]; idle <=> owner_gen == 0; idle rows
    //    hold no payload/confirmation/owner handle; busy rows retain a captured
    //    handle token.
    // U4 completion: Done <=> payload present and confirmedTicket == jobTicket;
    //    idle/pending hold neither payload nor confirmation.
    // U5 commit ghosts: lastCommit, when present, references the active session
    //    generation of a known plugin and a currently valid handle, and agrees
    //    with lastWriter[plugin] and handleLastWrite.
    // U6 (failure hygiene) is enforced per command and covered by tests through
    //    snapshot equality; it is not a property of a single state.
    [[nodiscard]] Result<void> check_invariants() const
    {
        return core_.CheckInvariants();
    }

    [[nodiscard]] bool self_check() const { return core_.SelfCheck(); }

    [[nodiscard]] std::span<const SlotMeta> slot_metas() const noexcept
    {
        return core_.SlotMetas();
    }

private:
    InPlaceProtocolKernel(protocol_detail::ProtocolTypedCore<State, Op> core,
                          Domain domain)
        : core_(std::move(core)), domain_(std::move(domain))
    {
    }

    protocol_detail::ProtocolTypedCore<State, Op> core_;
    Domain domain_;
};

// Convenience alias: `ProtocolKernel<State, Op, Commit>` is the kernel type.
template <typename State, typename Op, typename Commit>
using ProtocolKernel = BasicProtocolKernel<State, Op, Commit>;

// Deduces the decayed Commit type:
//   auto kernel = MakeProtocolKernel<MyState, MyOp>(cfg, layout, state, commit);
template <typename State, typename Op, typename Commit>
    requires protocol_detail::ProtocolCommitFn<std::decay_t<Commit>, State, Op>
[[nodiscard]] Result<
    BasicProtocolKernel<State, Op, std::decay_t<Commit>>>
MakeProtocolKernel(ProtocolConfig config, ProtocolLayout layout,
                   State initial_mem, Commit &&commit)
{
    using Kernel =
        BasicProtocolKernel<State, Op, std::decay_t<Commit>>;
    return Kernel::Create(std::move(config), std::move(layout),
                          std::move(initial_mem),
                          std::forward<Commit>(commit));
}

// Deduces the decayed Domain type:
//   auto kernel = MakeInPlaceProtocolKernel<MyState, MyOp>(
//       cfg, layout, state, my_domain);
template <typename State, typename Op, typename Domain>
    requires protocol_detail::ProtocolDomainApply<std::decay_t<Domain>, Op,
                                                   State>
[[nodiscard]] Result<
    InPlaceProtocolKernel<State, Op, std::decay_t<Domain>>>
MakeInPlaceProtocolKernel(ProtocolConfig config, ProtocolLayout layout,
                          State initial_mem, Domain &&domain)
{
    using Kernel =
        InPlaceProtocolKernel<State, Op, std::decay_t<Domain>>;
    return Kernel::Create(std::move(config), std::move(layout),
                          std::move(initial_mem),
                          std::forward<Domain>(domain));
}

} // namespace template_ext
