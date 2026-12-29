#pragma once

// Shared protocol tables, guards and typed core.
//
// Included by `template_ext/protocol.h` after the public value types
// (`ProtocolConfig`, `ProtocolLayout`, `SlotMeta`, views, `ProtocolSnapshot`,
// `CommitRecord`, ...) are defined; this is an internal detail header and not a
// standalone public entry point. It only uses the C++20 standard library and
// the public result/protocol value types (no SDK, hook, worker or logging
// headers).
//
// Single state machine: `ProtocolTables` owns every `State`/`Op`-independent
// protocol field and implements every cold command and hot gate/transition as
// `ProtocolOutcome`. `ProtocolTypedCore<State, Op>` adds the domain `mem`, the
// per-job payloads, the read-only queries, snapshot and U1..U6 invariants.
// `BasicProtocolKernel` (legacy copy-commit) and `InPlaceProtocolKernel`
// (Validate -> Apply) only differ in how they produce the next domain state.

#include "template_ext/detail/protocol_status.h"
#include "template_ext/result.h"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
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
namespace protocol_detail
{

// ---------------------------------------------------------------------------
// Immutable identifier lookup helpers
// ---------------------------------------------------------------------------

// Retained sorted-flat helpers (kept for source compatibility of the detail
// namespace); the protocol kernels use the open-addressing `FlatIdIndex`
// below. Absent keys are reported as nullopt and never inserted.
using LookupTable = std::vector<std::pair<std::uint32_t, std::size_t>>;

[[nodiscard]] inline std::optional<std::size_t>
FindIndex(const LookupTable &table, std::uint32_t id) noexcept
{
    const auto it = std::lower_bound(
        table.begin(), table.end(), id,
        [](const std::pair<std::uint32_t, std::size_t> &entry,
           std::uint32_t key) { return entry.first < key; });
    if (it == table.end() || it->first != id)
    {
        return std::nullopt;
    }
    return it->second;
}

[[nodiscard]] inline Result<LookupTable>
BuildLookupTable(const std::vector<std::uint32_t> &ids, std::string_view what)
{
    LookupTable table;
    table.reserve(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        if (ids[i] == 0)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "protocol: layout contains " + std::string(what) +
                            " id 0 (reserved)");
        }
        table.emplace_back(ids[i], i);
    }
    std::sort(table.begin(), table.end(),
              [](const std::pair<std::uint32_t, std::size_t> &left,
                 const std::pair<std::uint32_t, std::size_t> &right) {
                  return left.first < right.first;
              });
    for (std::size_t i = 1; i < table.size(); ++i)
    {
        if (table[i - 1].first == table[i].first)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "protocol: layout contains duplicate " +
                            std::string(what) + " id");
        }
    }
    return table;
}

// `FlatIdIndex`: immutable u32 id -> dense index, open addressing with linear
// probing, power-of-two capacity and load factor <= 0.5. Each slot packs
// `(key, index + 1)` into 8 bytes; key 0 marks an empty slot (zero ids are
// rejected by Build and are not representable by the strong identifier types).
// Built once at kernel construction; Find() is noexcept and allocation-free.
class FlatIdIndex
{
public:
    struct Entry
    {
        std::uint32_t key = 0;
        std::uint32_t index_plus_one = 0;
    };

    FlatIdIndex() = default;

    [[nodiscard]] static Result<FlatIdIndex>
    Build(const std::vector<std::uint32_t> &ids, std::string_view what)
    {
        // First pass: every zero id is rejected before duplicate detection
        // (same priority as the baseline sorted-table builder).
        for (const std::uint32_t id : ids)
        {
            if (id == 0)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "protocol: layout contains " + std::string(what) +
                                " id 0 (reserved)");
            }
        }
        FlatIdIndex table;
        if (ids.empty())
        {
            return table;
        }
        // Defensive size guards so the packed u32 index and the power-of-two
        // capacity computation can never overflow.
        if (ids.size() > (std::numeric_limits<std::size_t>::max() / 4U) ||
            ids.size() > 0xFFFFFFFEU)
        {
            return Fail(ErrorKind::Internal, "protocol: allocation failed");
        }
        const std::size_t needed = ids.size() * 2U;
        std::size_t capacity = 8U;
        while (capacity < needed)
        {
            capacity *= 2U;
        }
        table.slots_.assign(capacity, Entry{});
        const std::size_t mask = capacity - 1U;
        for (std::size_t i = 0; i < ids.size(); ++i)
        {
            const std::uint32_t id = ids[i];
            std::size_t pos = Hash(id) & mask;
            while (table.slots_[pos].key != 0)
            {
                if (table.slots_[pos].key == id)
                {
                    return Fail(ErrorKind::InvalidArgument,
                                "protocol: layout contains duplicate " +
                                    std::string(what) + " id");
                }
                pos = (pos + 1U) & mask;
            }
            table.slots_[pos].key = id;
            table.slots_[pos].index_plus_one = static_cast<std::uint32_t>(i + 1U);
        }
        table.count_ = ids.size();
        return table;
    }

    [[nodiscard]] std::optional<std::size_t> Find(std::uint32_t id) const noexcept
    {
        if (id == 0 || slots_.empty())
        {
            return std::nullopt;
        }
        const std::size_t mask = slots_.size() - 1U;
        std::size_t pos = Hash(id) & mask;
        while (true)
        {
            const Entry &entry = slots_[pos];
            if (entry.key == 0)
            {
                return std::nullopt;
            }
            if (entry.key == id)
            {
                return static_cast<std::size_t>(entry.index_plus_one - 1U);
            }
            pos = (pos + 1U) & mask;
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return count_; }

private:
    [[nodiscard]] static std::size_t Hash(std::uint32_t key) noexcept
    {
        const std::uint32_t mixed = key * 0x9E3779B1U;
        return static_cast<std::size_t>(mixed ^ (mixed >> 16U));
    }

    std::vector<Entry> slots_;
    std::size_t count_ = 0;
};

static_assert(sizeof(FlatIdIndex::Entry) == 8,
              "FlatIdIndex entry must stay a packed 8-byte (key, index+1) pair");
static_assert(std::is_nothrow_move_constructible_v<FlatIdIndex> &&
                  std::is_nothrow_move_assignable_v<FlatIdIndex>,
              "FlatIdIndex must be nothrow movable");

[[nodiscard]] inline bool
IsSortedUnique(const std::vector<std::uint64_t> &values) noexcept
{
    for (std::size_t i = 1; i < values.size(); ++i)
    {
        if (values[i - 1] >= values[i])
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool
ContainsSorted(const std::vector<std::uint64_t> &values,
               std::uint64_t needle) noexcept
{
    return std::binary_search(values.begin(), values.end(), needle);
}

// Inserts into a strictly increasing vector. Only ever called on a temporary
// copy so that an allocation failure cannot leave a half-updated table.
inline void InsertSorted(std::vector<std::uint64_t> &values,
                         std::uint64_t value)
{
    const auto it = std::lower_bound(values.begin(), values.end(), value);
    values.insert(it, value);
}

// ---------------------------------------------------------------------------
// Compact protocol rows
// ---------------------------------------------------------------------------

// Hot session row (24 bytes): the guards only read `active`; a successful
// write/commit sets `last_writer`; `sess_gen` is used by attach/detach. The
// cold draining/dead sets and the flat resource owners live in parallel tables
// owned by ProtocolTables.
struct SessionRow
{
    std::uint64_t active = 0;
    std::uint64_t sess_gen = 0;
    std::uint64_t last_writer = 0;
};

static_assert(sizeof(SessionRow) == 24,
              "SessionRow must stay 24 bytes on 32- and 64-bit targets");
static_assert(std::is_trivially_copyable_v<SessionRow>,
              "SessionRow must be trivially copyable");

// Fixed-size protocol row: the optional<Op> payload is stored out of line in
// ProtocolTypedCore::job_payloads, so the row stride does not grow with Op.
// `reserved` makes the padding explicit and zero-initialised. No pointer
// members: the layout is identical in shape on 32- and 64-bit targets.
struct JobRow
{
    std::uint32_t plugin_index = 0;
    JobState state = JobState::Idle;
    std::uint8_t reserved[3] = {};
    std::uint64_t owner_gen = 0;
    std::optional<EntityHandle> owner_handle;
    std::uint64_t ticket = 0;
    std::uint64_t confirmed_ticket = 0;
};

static_assert(sizeof(JobRow) <= 64,
              "JobRow must stay at most 64 bytes on 32- and 64-bit targets");
static_assert(std::is_nothrow_move_constructible_v<JobRow>,
              "JobRow must be nothrow move constructible");

// Outputs of the shared hot gates (only meaningful after Ok).
struct WriteGate
{
    std::uint32_t plugin_index = 0;
};

struct CommitGate
{
    std::uint32_t plugin_index = 0;
    std::uint32_t job_index = 0;
};

// ---------------------------------------------------------------------------
// ProtocolTables: the single shared protocol state machine
// ---------------------------------------------------------------------------

struct ProtocolTables
{
    ProtocolConfig config{};
    ProtocolLayout layout{};
    FlatIdIndex plugin_index{};
    FlatIdIndex resource_index{};
    FlatIdIndex entity_index{};
    FlatIdIndex job_index{};
    std::vector<SessionRow> sessions{};
    // Cold-side per-plugin sets (strictly increasing, unique, disjoint).
    std::vector<std::vector<std::uint64_t>> draining{};
    std::vector<std::vector<std::uint64_t>> dead{};
    // Flat owners: layout.plugins.size() * layout.resources.size() entries in
    // plugin-major (row) order; 0 means free.
    std::vector<std::uint64_t> owners{};
    // Merged live/generation slot metadata; contiguous and stable.
    std::vector<SlotMeta> slots{};
    std::uint64_t epoch = 0;
    std::vector<JobRow> jobs{};
    // Diagnostic ghosts, kept after the hot tables.
    std::optional<CommitRecord> last_commit{};
    std::optional<EntityHandle> handle_last_write{};

    // Validates the layout in the baseline order (plugin, resource slot,
    // entity slot, job ids, then job -> plugin bindings) with identical
    // InvalidArgument messages and builds the immutable tables.
    [[nodiscard]] static Result<ProtocolTables>
    Create(ProtocolConfig config_in, ProtocolLayout layout_in)
    {
        std::vector<std::uint32_t> plugin_ids;
        plugin_ids.reserve(layout_in.plugins.size());
        for (const PluginId id : layout_in.plugins)
        {
            plugin_ids.push_back(id.value());
        }
        auto plugin_index_result = FlatIdIndex::Build(plugin_ids, "plugin");
        if (!plugin_index_result)
        {
            return Fail(plugin_index_result.error());
        }

        std::vector<std::uint32_t> resource_ids;
        resource_ids.reserve(layout_in.resources.size());
        for (const ResourceSlotId id : layout_in.resources)
        {
            resource_ids.push_back(id.value());
        }
        auto resource_index_result =
            FlatIdIndex::Build(resource_ids, "resource slot");
        if (!resource_index_result)
        {
            return Fail(resource_index_result.error());
        }

        std::vector<std::uint32_t> entity_ids;
        entity_ids.reserve(layout_in.entity_slots.size());
        for (const EntitySlotId id : layout_in.entity_slots)
        {
            entity_ids.push_back(id.value());
        }
        auto entity_index_result =
            FlatIdIndex::Build(entity_ids, "entity slot");
        if (!entity_index_result)
        {
            return Fail(entity_index_result.error());
        }

        std::vector<std::uint32_t> job_ids;
        job_ids.reserve(layout_in.jobs.size());
        for (const JobBinding &binding : layout_in.jobs)
        {
            job_ids.push_back(binding.job.value());
        }
        auto job_index_result = FlatIdIndex::Build(job_ids, "job");
        if (!job_index_result)
        {
            return Fail(job_index_result.error());
        }

        for (const JobBinding &binding : layout_in.jobs)
        {
            if (!plugin_index_result->Find(binding.plugin.value()))
            {
                return Fail(ErrorKind::InvalidArgument,
                            "protocol: job layout references an unregistered "
                            "plugin id");
            }
        }

        ProtocolTables tables;
        tables.config = config_in;
        tables.layout = std::move(layout_in);
        tables.plugin_index = std::move(*plugin_index_result);
        tables.resource_index = std::move(*resource_index_result);
        tables.entity_index = std::move(*entity_index_result);
        tables.job_index = std::move(*job_index_result);

        const std::size_t plugin_count = tables.layout.plugins.size();
        const std::size_t resource_count = tables.layout.resources.size();
        if (resource_count != 0 &&
            plugin_count >
                std::numeric_limits<std::size_t>::max() / resource_count)
        {
            return Fail(ErrorKind::Internal, "protocol: allocation failed");
        }
        tables.sessions.resize(plugin_count);
        tables.draining.resize(plugin_count);
        tables.dead.resize(plugin_count);
        tables.owners.assign(plugin_count * resource_count, 0);
        tables.slots.resize(tables.layout.entity_slots.size());
        tables.jobs.resize(tables.layout.jobs.size());
        for (std::size_t i = 0; i < tables.layout.jobs.size(); ++i)
        {
            const std::optional<std::size_t> pi =
                tables.plugin_index.Find(tables.layout.jobs[i].plugin.value());
            if (pi.has_value())
            {
                tables.jobs[i].plugin_index =
                    static_cast<std::uint32_t>(*pi);
            }
        }
        return tables;
    }

    [[nodiscard]] std::optional<std::size_t>
    FindPlugin(PluginId id) const noexcept
    {
        return plugin_index.Find(id.value());
    }

    [[nodiscard]] std::optional<std::size_t>
    FindResource(ResourceSlotId id) const noexcept
    {
        return resource_index.Find(id.value());
    }

    [[nodiscard]] std::optional<std::size_t>
    FindEntitySlot(EntitySlotId id) const noexcept
    {
        return entity_index.Find(id.value());
    }

    [[nodiscard]] std::optional<std::size_t>
    FindJob(JobId id) const noexcept
    {
        return job_index.Find(id.value());
    }

    [[nodiscard]] std::uint64_t &Owner(std::size_t plugin_row,
                                       std::size_t resource_column) noexcept
    {
        return owners[plugin_row * layout.resources.size() + resource_column];
    }

    [[nodiscard]] const std::uint64_t &
    Owner(std::size_t plugin_row, std::size_t resource_column) const noexcept
    {
        return owners[plugin_row * layout.resources.size() + resource_column];
    }

    // ValidHandle(h) := known slot && live && gen == h.generation &&
    //                   h.generation > 0 && epoch == h.epoch.
    // The explicit zero checks remain defensive guards even though the strong
    // identifier types cannot represent zero. No allocation, no throw.
    [[nodiscard]] bool ValidHandle(EntityHandle handle) const noexcept
    {
        if (handle.slot.value() == 0 || handle.generation.value() == 0)
        {
            return false;
        }
        const std::optional<std::size_t> si =
            entity_index.Find(handle.slot.value());
        if (!si)
        {
            return false;
        }
        const SlotMeta &meta = slots[*si];
        return meta.live != 0 && meta.gen == handle.generation.value() &&
               epoch == handle.epoch.value();
    }

    // -----------------------------------------------------------------------
    // Cold control commands (shared by both kernels)
    // -----------------------------------------------------------------------

    // Success iff active == 0, sessGen < max_sess_gen and (allow_overlap or
    // draining is empty). Writes the issued generation to `out_generation`.
    [[nodiscard]] ProtocolOutcome
    Attach(PluginId plugin, std::uint64_t &out_generation) noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        SessionRow &session = sessions[*pi];
        if (session.active != 0)
        {
            return ProtocolOutcome{ProtocolStatus::SessionAlreadyActive, 0};
        }
        if (session.sess_gen >= config.max_sess_gen)
        {
            return ProtocolOutcome{
                ProtocolStatus::SessionGenerationExhausted, 0};
        }
        if (!config.allow_overlap && !draining[*pi].empty())
        {
            return ProtocolOutcome{ProtocolStatus::SessionMustDrain, 0};
        }
        const std::uint64_t next = session.sess_gen + 1;
        session.active = next;
        session.sess_gen = next;
        session.last_writer = 0;
        last_commit.reset();
        out_generation = next;
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome
    DetachSession(PluginId plugin, SessionGeneration generation) noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        SessionRow &session = sessions[*pi];
        const std::uint64_t g = generation.value();
        if (g == 0 || session.active != g)
        {
            return ProtocolOutcome{ProtocolStatus::SessionInactive, 0};
        }

        // Prepare the enlarged draining set before touching any table so an
        // allocation failure leaves the whole protocol state unchanged.
        std::optional<std::vector<std::uint64_t>> next_draining;
        try
        {
            next_draining.emplace(draining[*pi]);
            InsertSorted(*next_draining, g);
        }
        catch (const std::bad_alloc &)
        {
            return ProtocolOutcome{ProtocolStatus::AllocationFailed, 0};
        }

        session.active = 0;
        for (std::size_t ri = 0; ri < layout.resources.size(); ++ri)
        {
            std::uint64_t &owner = Owner(*pi, ri);
            if (owner == g)
            {
                owner = 0;
            }
        }
        draining[*pi].swap(*next_draining);
        session.last_writer = 0;
        last_commit.reset();
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome
    FinishDrain(PluginId plugin, SessionGeneration generation) noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        const std::uint64_t g = generation.value();
        if (g == 0 || !ContainsSorted(draining[*pi], g))
        {
            return ProtocolOutcome{ProtocolStatus::NotDraining, 0};
        }

        std::optional<std::vector<std::uint64_t>> next_dead;
        try
        {
            next_dead.emplace(dead[*pi]);
            InsertSorted(*next_dead, g);
        }
        catch (const std::bad_alloc &)
        {
            return ProtocolOutcome{ProtocolStatus::AllocationFailed, 0};
        }

        const auto it =
            std::lower_bound(draining[*pi].begin(), draining[*pi].end(), g);
        draining[*pi].erase(it);
        dead[*pi].swap(*next_dead);
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome
    RegisterResource(PluginId plugin, SessionGeneration generation,
                     ResourceSlotId resource) noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        const std::optional<std::size_t> ri = FindResource(resource);
        if (!ri)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownResource, 0};
        }
        SessionRow &session = sessions[*pi];
        const std::uint64_t g = generation.value();
        if (g == 0 || session.active != g)
        {
            return ProtocolOutcome{ProtocolStatus::SessionInactive, 0};
        }
        std::uint64_t &owner = Owner(*pi, *ri);
        if (owner != 0)
        {
            return ProtocolOutcome{ProtocolStatus::ResourceBusy, 0};
        }
        owner = g;
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome
    UnregisterResource(PluginId plugin, SessionGeneration generation,
                       ResourceSlotId resource) noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        const std::optional<std::size_t> ri = FindResource(resource);
        if (!ri)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownResource, 0};
        }
        SessionRow &session = sessions[*pi];
        const std::uint64_t g = generation.value();
        if (g == 0 || session.active != g)
        {
            return ProtocolOutcome{ProtocolStatus::SessionInactive, 0};
        }
        std::uint64_t &owner = Owner(*pi, *ri);
        if (owner != g)
        {
            return ProtocolOutcome{ProtocolStatus::ResourceOwnerMismatch, 0};
        }
        owner = 0;
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome BindHandle(EntitySlotId slot) noexcept
    {
        const std::optional<std::size_t> si = FindEntitySlot(slot);
        if (!si)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownEntitySlot, 0};
        }
        SlotMeta &meta = slots[*si];
        if (meta.live != 0)
        {
            return ProtocolOutcome{ProtocolStatus::SlotLive, 0};
        }
        if (meta.gen >= config.max_slot_gen)
        {
            return ProtocolOutcome{
                ProtocolStatus::EntityGenerationExhausted, 0};
        }
        ++meta.gen;
        meta.live = 1;
        last_commit.reset();
        handle_last_write.reset();
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome
    DetachHandle(EntitySlotId slot, EntityGeneration generation) noexcept
    {
        const std::optional<std::size_t> si = FindEntitySlot(slot);
        if (!si)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownEntitySlot, 0};
        }
        SlotMeta &meta = slots[*si];
        const std::uint64_t g = generation.value();
        if (meta.live == 0 || g == 0 || meta.gen != g)
        {
            return ProtocolOutcome{ProtocolStatus::StaleHandle, 0};
        }
        meta.live = 0;
        last_commit.reset();
        handle_last_write.reset();
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome NewEpoch() noexcept
    {
        if (epoch >= config.max_epoch)
        {
            return ProtocolOutcome{ProtocolStatus::EpochExhausted, 0};
        }
        ++epoch;
        last_commit.reset();
        handle_last_write.reset();
        return ProtocolOutcome{};
    }

    [[nodiscard]] ProtocolOutcome
    Submit(PluginId plugin, SessionGeneration generation, EntityHandle handle,
           JobId job, std::uint64_t &out_ticket,
           std::uint32_t &out_job_index) noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        const std::optional<std::size_t> ji = FindJob(job);
        if (!ji)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownJob, 0};
        }
        SessionRow &session = sessions[*pi];
        JobRow &row = jobs[*ji];
        const std::uint64_t g = generation.value();
        if (g == 0 || session.active != g)
        {
            return ProtocolOutcome{ProtocolStatus::SessionInactive, 0};
        }
        if (row.plugin_index != static_cast<std::uint32_t>(*pi))
        {
            return ProtocolOutcome{ProtocolStatus::JobOwnerMismatch, 0};
        }
        if (row.state != JobState::Idle)
        {
            return ProtocolOutcome{ProtocolStatus::JobBusy, 0};
        }
        if (!ValidHandle(handle))
        {
            return ProtocolOutcome{ProtocolStatus::InvalidHandle, 0};
        }
        if (row.ticket >= config.max_ticket)
        {
            return ProtocolOutcome{ProtocolStatus::JobTicketExhausted, 0};
        }
        const std::uint64_t ticket = row.ticket + 1;
        row.ticket = ticket;
        row.state = JobState::Pending;
        row.owner_gen = g;
        row.owner_handle = handle;
        row.confirmed_ticket = 0;
        out_ticket = ticket;
        out_job_index = static_cast<std::uint32_t>(*ji);
        return ProtocolOutcome{};
    }

    // First half of complete(): key/pending/ticket guards. The typed core then
    // stores the payload and calls FinishComplete().
    [[nodiscard]] ProtocolOutcome
    PrepareComplete(JobId job, JobTicket ticket,
                    std::uint32_t &out_job_index) noexcept
    {
        const std::optional<std::size_t> ji = FindJob(job);
        if (!ji)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownJob, 0};
        }
        const JobRow &row = jobs[*ji];
        if (row.state != JobState::Pending)
        {
            return ProtocolOutcome{ProtocolStatus::JobNotPending, 0};
        }
        if (ticket.value() == 0 || row.ticket != ticket.value())
        {
            return ProtocolOutcome{ProtocolStatus::StaleTicket, 0};
        }
        out_job_index = static_cast<std::uint32_t>(*ji);
        return ProtocolOutcome{};
    }

    void FinishComplete(std::uint32_t job_row, JobTicket ticket) noexcept
    {
        JobRow &row = jobs[job_row];
        row.state = JobState::Done;
        row.confirmed_ticket = ticket.value();
    }

    [[nodiscard]] ProtocolOutcome
    ReclaimDone(PluginId plugin, SessionGeneration generation, JobId job,
                std::uint32_t &out_job_index) noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        const std::optional<std::size_t> ji = FindJob(job);
        if (!ji)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownJob, 0};
        }
        JobRow &row = jobs[*ji];
        const std::uint64_t g = generation.value();
        if (g == 0)
        {
            return ProtocolOutcome{ProtocolStatus::SessionInactive, 0};
        }
        if (row.state != JobState::Done)
        {
            return ProtocolOutcome{ProtocolStatus::JobNotDone, 0};
        }
        if (row.plugin_index != static_cast<std::uint32_t>(*pi) ||
            row.owner_gen != g)
        {
            return ProtocolOutcome{ProtocolStatus::JobOwnerMismatch, 0};
        }
        row.state = JobState::Idle;
        row.owner_gen = 0;
        row.owner_handle.reset();
        row.confirmed_ticket = 0;
        out_job_index = static_cast<std::uint32_t>(*ji);
        return ProtocolOutcome{};
    }

    // -----------------------------------------------------------------------
    // Hot gates and success side effects (noexcept, no allocation)
    // -----------------------------------------------------------------------

    // Direct write gate, in baseline order: plugin -> direct-write switch ->
    // positive/current session -> valid handle.
    [[nodiscard]] ProtocolOutcome
    ValidateWriteGate(PluginId plugin, SessionGeneration generation,
                      EntityHandle handle, WriteGate &out) const noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        if (!config.enable_direct_write)
        {
            return ProtocolOutcome{ProtocolStatus::DirectWriteDisabled, 0};
        }
        const std::uint64_t g = generation.value();
        if (g == 0 || sessions[*pi].active != g)
        {
            return ProtocolOutcome{ProtocolStatus::SessionInactive, 0};
        }
        if (!ValidHandle(handle))
        {
            return ProtocolOutcome{ProtocolStatus::InvalidHandle, 0};
        }
        out.plugin_index = static_cast<std::uint32_t>(*pi);
        return ProtocolOutcome{};
    }

    // Commit gate protocol fields, in baseline order: plugin -> job ->
    // session -> job done -> owner (plugin + generation) -> captured handle
    // validity. The payload-presence check follows in the typed core (the
    // payload lives out of line).
    [[nodiscard]] ProtocolOutcome
    ValidateCommitGate(PluginId plugin, SessionGeneration generation,
                       JobId job, CommitGate &out) const noexcept
    {
        const std::optional<std::size_t> pi = FindPlugin(plugin);
        if (!pi)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0};
        }
        const std::optional<std::size_t> ji = FindJob(job);
        if (!ji)
        {
            return ProtocolOutcome{ProtocolStatus::UnknownJob, 0};
        }
        const SessionRow &session = sessions[*pi];
        const JobRow &row = jobs[*ji];
        const std::uint64_t g = generation.value();
        if (g == 0 || session.active != g)
        {
            return ProtocolOutcome{ProtocolStatus::SessionInactive, 0};
        }
        if (row.state != JobState::Done)
        {
            return ProtocolOutcome{ProtocolStatus::JobNotDone, 0};
        }
        if (row.plugin_index != static_cast<std::uint32_t>(*pi) ||
            row.owner_gen != g)
        {
            return ProtocolOutcome{ProtocolStatus::JobOwnerMismatch, 0};
        }
        if (!row.owner_handle.has_value() || !ValidHandle(*row.owner_handle))
        {
            return ProtocolOutcome{ProtocolStatus::InvalidHandle, 0};
        }
        out.plugin_index = static_cast<std::uint32_t>(*pi);
        out.job_index = static_cast<std::uint32_t>(*ji);
        return ProtocolOutcome{};
    }

    void RecordWriteSideEffects(PluginId plugin, SessionGeneration generation,
                                EntityHandle handle,
                                const WriteGate &gate) noexcept
    {
        last_commit = CommitRecord{plugin, generation, handle};
        sessions[gate.plugin_index].last_writer = generation.value();
        handle_last_write = handle;
    }

    // Captures the validated owner handle, updates the ghosts and resets the
    // target job protocol fields (state/owner/handle/confirmed). The ticket is
    // retained; the payload reset is done by the typed core.
    void RecordCommitSideEffects(PluginId plugin,
                                 SessionGeneration generation,
                                 const CommitGate &gate) noexcept
    {
        JobRow &row = jobs[gate.job_index];
        if (!row.owner_handle.has_value())
        {
            // The commit gate already validated the captured handle; this
            // defensive guard keeps the optional access checked even if the
            // helper is called out of order.
            return;
        }
        const EntityHandle handle = *row.owner_handle;
        last_commit = CommitRecord{plugin, generation, handle};
        sessions[gate.plugin_index].last_writer = generation.value();
        handle_last_write = handle;
        row.state = JobState::Idle;
        row.owner_gen = 0;
        row.owner_handle.reset();
        row.confirmed_ticket = 0;
    }
};

// ---------------------------------------------------------------------------
// Domain concepts
// ---------------------------------------------------------------------------

// Required in-place domain policy: Apply(const Op&, State&) const noexcept.
// Must not throw, fail or allocate; it may only touch the domain State.
template <typename Domain, typename Op, typename State>
concept ProtocolDomainApply =
    requires(const Domain &domain, const Op &op, State &state) {
        { domain.Apply(op, state) } noexcept;
    };

// Optional domain validation policy: Validate(const Op&, const State&) const
// noexcept returning a code convertible to std::uint8_t (0 = accept).
template <typename Domain, typename Op, typename State>
concept ProtocolDomainValidate =
    requires(const Domain &domain, const Op &op, const State &state) {
        { domain.Validate(op, state) } noexcept -> std::convertible_to<std::uint8_t>;
    };

// Legacy copy-commit domain: commit(const Op&, const State&) -> State.
template <typename Commit, typename State, typename Op>
concept ProtocolCommitFn =
    std::invocable<const Commit &, const Op &, const State &> &&
    std::convertible_to<
        std::invoke_result_t<const Commit &, const Op &, const State &>,
        State>;

// ---------------------------------------------------------------------------
// ProtocolTypedCore<State, Op>: tables + mem + out-of-line job payloads
// ---------------------------------------------------------------------------

template <typename State, typename Op>
class ProtocolTypedCore
{
    static_assert(
        std::is_nothrow_move_constructible_v<State> &&
            std::is_nothrow_move_assignable_v<State>,
        "ProtocolTypedCore requires State to be nothrow move constructible and "
        "nothrow move assignable");
    static_assert(std::is_nothrow_move_constructible_v<Op>,
                  "ProtocolTypedCore requires Op to be nothrow move "
                  "constructible");

public:
    using StateType = State;
    using OpType = Op;

    ProtocolTables tables;
    State mem;
    std::vector<std::optional<Op>> job_payloads;

    [[nodiscard]] static Result<ProtocolTypedCore>
    Create(ProtocolConfig config, ProtocolLayout layout, State initial_mem)
    {
        auto tables_result =
            ProtocolTables::Create(std::move(config), std::move(layout));
        if (!tables_result)
        {
            return Fail(tables_result.error());
        }
        ProtocolTypedCore core{std::move(*tables_result),
                               std::move(initial_mem), {}};
        core.job_payloads.resize(core.tables.layout.jobs.size());
        return core;
    }

    // -----------------------------------------------------------------------
    // Cold control commands
    // -----------------------------------------------------------------------

    [[nodiscard]] ProtocolOutcome
    Attach(PluginId plugin, std::uint64_t &out_generation) noexcept
    {
        return tables.Attach(plugin, out_generation);
    }

    [[nodiscard]] ProtocolOutcome
    DetachSession(PluginId plugin, SessionGeneration generation) noexcept
    {
        return tables.DetachSession(plugin, generation);
    }

    [[nodiscard]] ProtocolOutcome
    FinishDrain(PluginId plugin, SessionGeneration generation) noexcept
    {
        return tables.FinishDrain(plugin, generation);
    }

    [[nodiscard]] ProtocolOutcome
    RegisterResource(PluginId plugin, SessionGeneration generation,
                     ResourceSlotId resource) noexcept
    {
        return tables.RegisterResource(plugin, generation, resource);
    }

    [[nodiscard]] ProtocolOutcome
    UnregisterResource(PluginId plugin, SessionGeneration generation,
                       ResourceSlotId resource) noexcept
    {
        return tables.UnregisterResource(plugin, generation, resource);
    }

    [[nodiscard]] ProtocolOutcome BindHandle(EntitySlotId slot) noexcept
    {
        return tables.BindHandle(slot);
    }

    [[nodiscard]] ProtocolOutcome
    DetachHandle(EntitySlotId slot, EntityGeneration generation) noexcept
    {
        return tables.DetachHandle(slot, generation);
    }

    [[nodiscard]] ProtocolOutcome NewEpoch() noexcept
    {
        return tables.NewEpoch();
    }

    // `noexcept` is conditional on Op's destructor only so that the legacy
    // kernel keeps its previous (non-noexcept for throwing destructors)
    // surface; InPlaceProtocolKernel asserts nothrow destructibility and its
    // wrappers are unconditionally noexcept.
    [[nodiscard]] ProtocolOutcome
    Submit(PluginId plugin, SessionGeneration generation, EntityHandle handle,
           JobId job, std::uint64_t &out_ticket) noexcept(
        std::is_nothrow_destructible_v<Op>)
    {
        std::uint32_t job_index = 0;
        const ProtocolOutcome outcome =
            tables.Submit(plugin, generation, handle, job, out_ticket,
                          job_index);
        if (outcome.ok())
        {
            job_payloads[job_index].reset();
        }
        return outcome;
    }

    [[nodiscard]] ProtocolOutcome
    Complete(JobId job, JobTicket ticket, Op payload) noexcept(
        std::is_nothrow_destructible_v<Op>)
    {
        std::uint32_t job_index = 0;
        const ProtocolOutcome outcome =
            tables.PrepareComplete(job, ticket, job_index);
        if (!outcome.ok())
        {
            return outcome;
        }
        // Op is statically required to be nothrow move constructible, so the
        // payload store cannot throw.
        job_payloads[job_index].emplace(std::move(payload));
        tables.FinishComplete(job_index, ticket);
        return outcome;
    }

    [[nodiscard]] ProtocolOutcome
    ReclaimDone(PluginId plugin, SessionGeneration generation,
                JobId job) noexcept(std::is_nothrow_destructible_v<Op>)
    {
        std::uint32_t job_index = 0;
        const ProtocolOutcome outcome =
            tables.ReclaimDone(plugin, generation, job, job_index);
        if (outcome.ok())
        {
            job_payloads[job_index].reset();
        }
        return outcome;
    }

    // -----------------------------------------------------------------------
    // Hot gates / side effects
    // -----------------------------------------------------------------------

    [[nodiscard]] ProtocolOutcome
    ValidateWriteGate(PluginId plugin, SessionGeneration generation,
                      EntityHandle handle, WriteGate &out) const noexcept
    {
        return tables.ValidateWriteGate(plugin, generation, handle, out);
    }

    [[nodiscard]] ProtocolOutcome
    ValidateCommitGate(PluginId plugin, SessionGeneration generation,
                       JobId job, CommitGate &out) const noexcept
    {
        return tables.ValidateCommitGate(plugin, generation, job, out);
    }

    [[nodiscard]] const std::optional<Op> &
    PayloadSlot(std::uint32_t job_index) const noexcept
    {
        return job_payloads[job_index];
    }

    void RecordWriteSuccess(PluginId plugin, SessionGeneration generation,
                            EntityHandle handle,
                            const WriteGate &gate) noexcept
    {
        tables.RecordWriteSideEffects(plugin, generation, handle, gate);
    }

    void RecordCommitSuccess(PluginId plugin, SessionGeneration generation,
                             const CommitGate &gate) noexcept(
        std::is_nothrow_destructible_v<Op>)
    {
        tables.RecordCommitSideEffects(plugin, generation, gate);
        job_payloads[gate.job_index].reset();
    }

    // -----------------------------------------------------------------------
    // Read-only queries
    // -----------------------------------------------------------------------

    [[nodiscard]] const ProtocolConfig &Config() const noexcept
    {
        return tables.config;
    }

    [[nodiscard]] const ProtocolLayout &Layout() const noexcept
    {
        return tables.layout;
    }

    [[nodiscard]] const State &Memory() const noexcept { return mem; }

    [[nodiscard]] Epoch EpochValue() const noexcept
    {
        return Epoch::FromValue(tables.epoch);
    }

    [[nodiscard]] bool HasPlugin(PluginId plugin) const noexcept
    {
        return tables.FindPlugin(plugin).has_value();
    }

    [[nodiscard]] bool HasResource(ResourceSlotId resource) const noexcept
    {
        return tables.FindResource(resource).has_value();
    }

    [[nodiscard]] bool HasEntitySlot(EntitySlotId slot) const noexcept
    {
        return tables.FindEntitySlot(slot).has_value();
    }

    [[nodiscard]] bool HasJob(JobId job) const noexcept
    {
        return tables.FindJob(job).has_value();
    }

    [[nodiscard]] bool ValidHandle(EntityHandle handle) const noexcept
    {
        return tables.ValidHandle(handle);
    }

    [[nodiscard]] Result<std::optional<EntityHandle>>
    HandleOf(EntitySlotId slot) const
    {
        const std::optional<std::size_t> si =
            tables.FindEntitySlot(slot);
        if (!si)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "protocol: unknown entity slot");
        }
        const std::optional<EntityGeneration> generation =
            EntityGeneration::TryFromValue(tables.slots[*si].gen);
        if (!generation.has_value())
        {
            return std::optional<EntityHandle>{};
        }
        return std::optional<EntityHandle>{
            EntityHandle{slot, *generation,
                         Epoch::FromValue(tables.epoch)}};
    }

    [[nodiscard]] Result<std::optional<SessionGeneration>>
    ActiveSession(PluginId plugin) const
    {
        const std::optional<std::size_t> pi = tables.FindPlugin(plugin);
        if (!pi)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "protocol: unknown plugin id");
        }
        const std::uint64_t active = tables.sessions[*pi].active;
        if (active == 0)
        {
            return std::optional<SessionGeneration>{};
        }
        return std::optional<SessionGeneration>{
            SessionGeneration::Valid(active)};
    }

    [[nodiscard]] Result<SessionView> Session(PluginId plugin) const
    {
        const std::optional<std::size_t> pi = tables.FindPlugin(plugin);
        if (!pi)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "protocol: unknown plugin id");
        }
        return BuildSessionView(*pi);
    }

    [[nodiscard]] Result<JobView<Op>> Job(JobId job_id) const
    {
        const std::optional<std::size_t> ji = tables.FindJob(job_id);
        if (!ji)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "protocol: unknown job id");
        }
        return BuildJobView(*ji);
    }

    [[nodiscard]] ProtocolSnapshot<State, Op> Snapshot() const
    {
        std::vector<SessionView> sessions;
        sessions.reserve(tables.layout.plugins.size());
        for (std::size_t i = 0; i < tables.layout.plugins.size(); ++i)
        {
            sessions.push_back(BuildSessionView(i));
        }

        std::vector<HandleSlotView> handles;
        handles.reserve(tables.layout.entity_slots.size());
        for (std::size_t i = 0; i < tables.layout.entity_slots.size(); ++i)
        {
            handles.push_back(HandleSlotView{
                tables.layout.entity_slots[i],
                tables.slots[i].live != 0,
                EntityGeneration::TryFromValue(tables.slots[i].gen)});
        }

        std::vector<JobView<Op>> jobs;
        jobs.reserve(tables.layout.jobs.size());
        for (std::size_t i = 0; i < tables.layout.jobs.size(); ++i)
        {
            jobs.push_back(BuildJobView(i));
        }

        return ProtocolSnapshot<State, Op>{
            std::move(sessions),
            std::move(handles),
            Epoch::FromValue(tables.epoch),
            std::move(jobs),
            tables.last_commit,
            tables.handle_last_write,
            mem};
    }

    [[nodiscard]] Result<void> CheckInvariants() const;

    [[nodiscard]] bool SelfCheck() const
    {
        return CheckInvariants().has_value();
    }

    [[nodiscard]] std::span<const SlotMeta> SlotMetas() const noexcept
    {
        return std::span<const SlotMeta>(tables.slots);
    }

private:
    [[nodiscard]] SessionView BuildSessionView(std::size_t plugin_index) const
    {
        const SessionRow &session = tables.sessions[plugin_index];
        SessionView view{tables.layout.plugins[plugin_index],
                         SessionGeneration::TryFromValue(session.active),
                         SessionGeneration::TryFromValue(session.sess_gen),
                         {},
                         {},
                         {},
                         SessionGeneration::TryFromValue(session.last_writer)};
        const std::vector<std::uint64_t> &draining =
            tables.draining[plugin_index];
        view.draining.reserve(draining.size());
        for (const std::uint64_t g : draining)
        {
            view.draining.push_back(SessionGeneration::Valid(g));
        }
        const std::vector<std::uint64_t> &dead = tables.dead[plugin_index];
        view.dead.reserve(dead.size());
        for (const std::uint64_t g : dead)
        {
            view.dead.push_back(SessionGeneration::Valid(g));
        }
        view.resources.reserve(tables.layout.resources.size());
        for (std::size_t r = 0; r < tables.layout.resources.size(); ++r)
        {
            view.resources.push_back(ResourceOwnerView{
                tables.layout.resources[r],
                SessionGeneration::TryFromValue(
                    tables.Owner(plugin_index, r))});
        }
        return view;
    }

    [[nodiscard]] JobView<Op> BuildJobView(std::size_t job_index) const
    {
        const JobRow &row = tables.jobs[job_index];
        return JobView<Op>{tables.layout.jobs[job_index].job,
                           tables.layout.jobs[job_index].plugin,
                           row.state,
                           SessionGeneration::TryFromValue(row.owner_gen),
                           row.owner_handle,
                           JobTicket::TryFromValue(row.ticket),
                           JobTicket::TryFromValue(row.confirmed_ticket),
                           job_payloads[job_index]};
    }
};

// ---------------------------------------------------------------------------
// U1..U6 invariant oracle (same property texts/order as the baseline kernel)
// ---------------------------------------------------------------------------

template <typename State, typename Op>
[[nodiscard]] Result<void>
ProtocolTypedCore<State, Op>::CheckInvariants() const
{
    const ProtocolTables &t = tables;
    const std::size_t plugin_count = t.layout.plugins.size();
    const std::size_t resource_count = t.layout.resources.size();
    if (t.sessions.size() != plugin_count ||
        t.draining.size() != plugin_count ||
        t.dead.size() != plugin_count ||
        t.slots.size() != t.layout.entity_slots.size() ||
        t.jobs.size() != t.layout.jobs.size())
    {
        return Fail(ErrorKind::Internal,
                    "protocol invariant: table sizes do not match the immutable layout");
    }

    for (std::size_t i = 0; i < t.sessions.size(); ++i)
    {
        const SessionRow &session = t.sessions[i];
        const std::vector<std::uint64_t> &draining_set = t.draining[i];
        const std::vector<std::uint64_t> &dead_set = t.dead[i];
        const std::string context =
            " (plugin " + std::to_string(t.layout.plugins[i].value()) + ")";
        if (resource_count != 0 &&
            plugin_count >
                std::numeric_limits<std::size_t>::max() / resource_count)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: resource owner table width mismatch" +
                            context);
        }
        if (t.owners.size() != plugin_count * resource_count)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: resource owner table width mismatch" +
                            context);
        }
        if (session.sess_gen > t.config.max_sess_gen)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U1 sessGen exceeds max_sess_gen" +
                            context);
        }
        if (session.active != 0 && session.active != session.sess_gen)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U1 active must be 0 or equal to sessGen" +
                            context);
        }
        if (!IsSortedUnique(draining_set) || !IsSortedUnique(dead_set))
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U1 draining/dead must be strictly increasing sets" +
                            context);
        }
        for (const std::uint64_t g : draining_set)
        {
            if (g == 0 || g > session.sess_gen)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U1 draining generation outside 1..sessGen" +
                                context);
            }
            if (session.active == g)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U1 active generation must not be draining" +
                                context);
            }
            if (ContainsSorted(dead_set, g))
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U1 draining and dead must be disjoint" +
                                context);
            }
        }
        for (const std::uint64_t g : dead_set)
        {
            if (g == 0 || g > session.sess_gen)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U1 dead generation outside 1..sessGen" +
                                context);
            }
            if (session.active == g)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U1 active generation must not be dead" +
                                context);
            }
        }
        for (std::size_t r = 0; r < resource_count; ++r)
        {
            const std::uint64_t owner = t.Owner(i, r);
            if (owner != 0 && owner != session.active)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U1 resource owner must belong to the active session" +
                                context);
            }
        }
        if (!t.config.allow_overlap && session.active != 0 &&
            !draining_set.empty())
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U1 active session with draining generations requires allow_overlap" +
                            context);
        }
        if (session.last_writer != 0 && session.last_writer != session.active)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U1 lastWriter must be 0 or the active generation" +
                            context);
        }
    }

    if (t.epoch > t.config.max_epoch)
    {
        return Fail(ErrorKind::Internal,
                    "protocol invariant: U2 epoch exceeds max_epoch");
    }
    for (std::size_t i = 0; i < t.slots.size(); ++i)
    {
        const SlotMeta &meta = t.slots[i];
        const std::string context = " (entity slot " +
                                    std::to_string(t.layout.entity_slots[i].value()) +
                                    ")";
        if (meta.gen > t.config.max_slot_gen)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U2 generation exceeds max_slot_gen" +
                            context);
        }
        if (meta.live > 1)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U2 live flag must be 0 or 1" +
                            context);
        }
        if (meta.live != 0 && meta.gen == 0)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U2 live handle requires generation > 0" +
                            context);
        }
    }

    if (t.handle_last_write.has_value() &&
        !t.ValidHandle(*t.handle_last_write))
    {
        return Fail(ErrorKind::Internal,
                    "protocol invariant: U2/U5 handleLastWrite must reference a currently valid handle");
    }
    if (t.last_commit.has_value())
    {
        const CommitRecord &record = *t.last_commit;
        const std::optional<std::size_t> pi = t.FindPlugin(record.plugin);
        if (!pi)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U5 lastCommit references an unknown plugin");
        }
        if (record.generation.value() == 0 ||
            t.sessions[*pi].active != record.generation.value())
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U5 lastCommit must reference the active session generation");
        }
        if (!t.ValidHandle(record.handle))
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U5 lastCommit must reference a currently valid handle");
        }
        if (t.sessions[*pi].last_writer != record.generation.value())
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U5 lastWriter must match lastCommit for the committing plugin");
        }
        if (!t.handle_last_write.has_value() ||
            !(*t.handle_last_write == record.handle))
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U5 handleLastWrite must match lastCommit");
        }
    }

    for (std::size_t j = 0; j < t.jobs.size(); ++j)
    {
        const JobRow &row = t.jobs[j];
        const JobBinding &binding = t.layout.jobs[j];
        const std::optional<Op> &payload = job_payloads[j];
        const std::string context =
            " (job " + std::to_string(binding.job.value()) + ")";
        const std::optional<std::size_t> pi = t.FindPlugin(binding.plugin);
        if (!pi || *pi != row.plugin_index)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U3 job row is not aligned with its static jobPlugin binding" +
                            context);
        }
        if (row.ticket > t.config.max_ticket)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U3 jobTicket exceeds max_ticket" +
                            context);
        }
        if (row.confirmed_ticket > t.config.max_ticket)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U4 confirmedTicket exceeds max_ticket" +
                            context);
        }
        if (row.state != JobState::Idle && row.ticket == 0)
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U3 non-idle job must carry a positive ticket" +
                            context);
        }
        if ((row.state == JobState::Idle) != (row.owner_gen == 0))
        {
            return Fail(ErrorKind::Internal,
                        "protocol invariant: U3 idle job must have no owner generation and busy jobs must have one" +
                            context);
        }
        if (row.state == JobState::Idle)
        {
            if (payload.has_value() || row.confirmed_ticket != 0 ||
                row.owner_handle.has_value())
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U4 idle job must not retain payload, confirmation or owner handle" +
                                context);
            }
        }
        else
        {
            if (row.owner_gen == 0 ||
                row.owner_gen > t.sessions[*pi].sess_gen)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U3 owner generation must be within the owning plugin's sessGen" +
                                context);
            }
            if (!row.owner_handle.has_value() ||
                row.owner_handle->generation.value() == 0 ||
                !t.FindEntitySlot(row.owner_handle->slot))
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U3 busy job must retain the captured handle token" +
                                context);
            }
        }
        if (row.state == JobState::Done)
        {
            if (!payload.has_value() ||
                row.confirmed_ticket != row.ticket)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U4 done job must hold the accepted payload and the confirmed ticket" +
                                context);
            }
        }
        else
        {
            if (payload.has_value() || row.confirmed_ticket != 0)
            {
                return Fail(ErrorKind::Internal,
                            "protocol invariant: U4 idle/pending job must not retain payload or confirmation" +
                                context);
            }
        }
    }
    return {};
}

} // namespace protocol_detail
} // namespace template_ext
