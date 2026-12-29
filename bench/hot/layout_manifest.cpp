#include "layout_manifest.h"

#include <algorithm>
#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

#include "hot_bench_stats.h"
#include "template_ext/hot_world.h"

namespace p4bench
{
namespace
{

using template_ext::CommitRecord;
using template_ext::EntityHandle;
using template_ext::HotCommand;
using template_ext::HotTickContext;
using template_ext::HotTickReport;
using template_ext::HotTimerAddResult;
using template_ext::HotWorldConfig;
using template_ext::HookToken;
using template_ext::IngressCapability;
using template_ext::IngressDispatchReport;
using template_ext::IngressEvent;
using template_ext::IngressRuntimeConfig;
using template_ext::JobBinding;
using template_ext::ProtocolConfig;
using template_ext::ProtocolLayout;
using template_ext::ProtocolSnapshot;
using template_ext::TimerHandle;

using ManifestSnapshot = ProtocolSnapshot<ManifestState, ManifestOp>;

[[nodiscard]] const char* CompilerLabel() noexcept
{
#if defined(__clang__)
    return __clang_version__;
#elif defined(__VERSION__)
    return __VERSION__;
#else
    return "unknown";
#endif
}

template <typename T>
[[nodiscard]] std::size_t RuntimeOffset(const T& object, const void* member) noexcept
{
    return static_cast<std::size_t>(static_cast<const unsigned char*>(member) -
                                    reinterpret_cast<const unsigned char*>(&object));
}

template <typename T>
[[nodiscard]] LayoutType MakeType(const char* name, const char* note,
                                  std::vector<LayoutField> fields)
{
    LayoutType type;
    type.name = name;
    type.size = static_cast<std::uint32_t>(sizeof(T));
    type.align = static_cast<std::uint32_t>(alignof(T));
    type.fields = std::move(fields);
    type.note = note;
    return type;
}

#define P4_OFFSET(T, member)                                                             \
    LayoutField                                                                          \
    {                                                                                    \
        #member, static_cast<std::uint64_t>(offsetof(T, member))                        \
    }

// Contract types used with offsetof below must be standard-layout.
static_assert(std::is_standard_layout_v<IngressEvent>, "IngressEvent must be standard-layout");
static_assert(std::is_standard_layout_v<HookToken>, "HookToken must be standard-layout");
static_assert(std::is_standard_layout_v<IngressCapability>, "IngressCapability must be standard-layout");
static_assert(std::is_standard_layout_v<IngressDispatchReport>, "IngressDispatchReport must be standard-layout");
static_assert(std::is_standard_layout_v<IngressRuntimeConfig>, "IngressRuntimeConfig must be standard-layout");
static_assert(std::is_standard_layout_v<ProtocolConfig>, "ProtocolConfig must be standard-layout");
static_assert(std::is_standard_layout_v<ProtocolLayout>, "ProtocolLayout must be standard-layout");
static_assert(std::is_standard_layout_v<JobBinding>, "JobBinding must be standard-layout");
static_assert(std::is_standard_layout_v<EntityHandle>, "EntityHandle must be standard-layout");
static_assert(std::is_standard_layout_v<CommitRecord>, "CommitRecord must be standard-layout");

[[nodiscard]] std::vector<LayoutType> BuildTypes()
{
    std::vector<LayoutType> types;

    types.push_back(MakeType<IngressEvent>(
        "IngressEvent",
        "public self-contained event envelope (trivially copyable)",
        {P4_OFFSET(IngressEvent, token), P4_OFFSET(IngressEvent, kind),
         P4_OFFSET(IngressEvent, mode), P4_OFFSET(IngressEvent, source),
         P4_OFFSET(IngressEvent, arg_count), P4_OFFSET(IngressEvent, sequence),
         P4_OFFSET(IngressEvent, args), P4_OFFSET(IngressEvent, data_size),
         P4_OFFSET(IngressEvent, data)}));

    types.push_back(MakeType<HookToken>("HookToken", "install token (3 strong ids)",
                                        {P4_OFFSET(HookToken, point), P4_OFFSET(HookToken, session),
                                         P4_OFFSET(HookToken, install)}));

    types.push_back(MakeType<IngressCapability>(
        "IngressCapability", "capability tuple (kind, mode, synchronous)",
        {P4_OFFSET(IngressCapability, event_kind), P4_OFFSET(IngressCapability, mode),
         P4_OFFSET(IngressCapability, synchronous)}));

    types.push_back(MakeType<IngressDispatchReport>(
        "IngressDispatchReport", "DrainSafePoint report",
        {P4_OFFSET(IngressDispatchReport, processed),
         P4_OFFSET(IngressDispatchReport, dispatched),
         P4_OFFSET(IngressDispatchReport, dropped_stale),
         P4_OFFSET(IngressDispatchReport, dropped_invalid),
         P4_OFFSET(IngressDispatchReport, handler_failures)}));

    types.push_back(MakeType<IngressRuntimeConfig>(
        "IngressRuntimeConfig", "ingress runtime configuration",
        {P4_OFFSET(IngressRuntimeConfig, queue_capacity),
         P4_OFFSET(IngressRuntimeConfig, max_install_generation)}));

    types.push_back(MakeType<ProtocolConfig>(
        "ProtocolConfig", "protocol configuration (copy-commit shape)",
        {P4_OFFSET(ProtocolConfig, allow_overlap),
         P4_OFFSET(ProtocolConfig, enable_direct_write),
         P4_OFFSET(ProtocolConfig, max_sess_gen), P4_OFFSET(ProtocolConfig, max_slot_gen),
         P4_OFFSET(ProtocolConfig, max_epoch), P4_OFFSET(ProtocolConfig, max_ticket)}));

    types.push_back(MakeType<ProtocolLayout>(
        "ProtocolLayout", "closed-world id tables (4 std::vectors)",
        {P4_OFFSET(ProtocolLayout, plugins), P4_OFFSET(ProtocolLayout, resources),
         P4_OFFSET(ProtocolLayout, entity_slots), P4_OFFSET(ProtocolLayout, jobs)}));

    types.push_back(MakeType<JobBinding>("JobBinding", "static job->plugin binding",
                                         {P4_OFFSET(JobBinding, job), P4_OFFSET(JobBinding, plugin)}));

    types.push_back(MakeType<EntityHandle>("EntityHandle",
                                           "handle {slot, generation, epoch}",
                                           {P4_OFFSET(EntityHandle, slot),
                                            P4_OFFSET(EntityHandle, generation),
                                            P4_OFFSET(EntityHandle, epoch)}));

    types.push_back(MakeType<CommitRecord>(
        "CommitRecord", "last-commit ghost record",
        {P4_OFFSET(CommitRecord, plugin), P4_OFFSET(CommitRecord, generation),
         P4_OFFSET(CommitRecord, handle)}));

    types.push_back(MakeType<ManifestSnapshot>(
        "ProtocolSnapshot<ManifestState,ManifestOp>",
        "snapshot value view (contains vectors; not a hot-path row)",
        {P4_OFFSET(ManifestSnapshot, sessions), P4_OFFSET(ManifestSnapshot, handles),
         P4_OFFSET(ManifestSnapshot, epoch), P4_OFFSET(ManifestSnapshot, jobs),
         P4_OFFSET(ManifestSnapshot, last_commit), P4_OFFSET(ManifestSnapshot, handle_last_write),
         P4_OFFSET(ManifestSnapshot, memory)}));

    // ---- bench-local draft types (not production types) --------------------
    draft::SlotMeta slot_meta{};
    types.push_back(MakeType<draft::SlotMeta>(
        "SlotMetaDraft", "draft: {uint64 gen; uint8 live} (recorded, not frozen)",
        {{"gen", RuntimeOffset(slot_meta, &slot_meta.gen)},
         {"live", RuntimeOffset(slot_meta, &slot_meta.live)}}));

    draft::SessionRow session_row{};
    types.push_back(MakeType<draft::SessionRow>(
        "SessionRowDraft", "draft: hot session row {active, sess_gen, last_writer}",
        {{"active", RuntimeOffset(session_row, &session_row.active)},
         {"sess_gen", RuntimeOffset(session_row, &session_row.sess_gen)},
         {"last_writer", RuntimeOffset(session_row, &session_row.last_writer)}}));

    draft::JobRow job_row{};
    types.push_back(MakeType<draft::JobRow>(
        "JobRowDraft", "draft: fixed job protocol row with payload moved out",
        {{"plugin_index", RuntimeOffset(job_row, &job_row.plugin_index)},
         {"state", RuntimeOffset(job_row, &job_row.state)},
         {"owner_gen", RuntimeOffset(job_row, &job_row.owner_gen)},
         {"owner_handle", RuntimeOffset(job_row, &job_row.owner_handle)},
         {"ticket", RuntimeOffset(job_row, &job_row.ticket)},
         {"confirmed_ticket", RuntimeOffset(job_row, &job_row.confirmed_ticket)}}));

    draft::EntityLayout entity_layout{};
    types.push_back(MakeType<draft::EntityLayout>(
        "EntityLayoutDraft",
        "draft: illustrative AoS projection of candidate row columns (the hot layout uses SoA)",
        {{"flags", RuntimeOffset(entity_layout, &entity_layout.flags)},
         {"health", RuntimeOffset(entity_layout, &entity_layout.health)},
         {"life_state", RuntimeOffset(entity_layout, &entity_layout.life_state)},
         {"damage_taken", RuntimeOffset(entity_layout, &entity_layout.damage_taken)},
         {"damage_dealt", RuntimeOffset(entity_layout, &entity_layout.damage_dealt)},
         {"last_event_tick", RuntimeOffset(entity_layout, &entity_layout.last_event_tick)}}));

    draft::HotCommand hot_command{};
    types.push_back(MakeType<draft::HotCommand>(
        "HotCommandDraft", "draft: fixed-width command (no pointers)",
        {{"expected_generation", RuntimeOffset(hot_command, &hot_command.expected_generation)},
         {"expected_epoch", RuntimeOffset(hot_command, &hot_command.expected_epoch)},
         {"a", RuntimeOffset(hot_command, &hot_command.a)},
         {"row", RuntimeOffset(hot_command, &hot_command.row)},
         {"opcode", RuntimeOffset(hot_command, &hot_command.opcode)},
         {"column", RuntimeOffset(hot_command, &hot_command.column)},
         {"aux", RuntimeOffset(hot_command, &hot_command.aux)}}));

    draft::HotTickContext tick_context{};
    types.push_back(MakeType<draft::HotTickContext>(
        "HotTickContextDraft", "draft: per-tick context (opaque game time)",
        {{"tick", RuntimeOffset(tick_context, &tick_context.tick)},
         {"game_time", RuntimeOffset(tick_context, &tick_context.game_time)},
         {"phase", RuntimeOffset(tick_context, &tick_context.phase)}}));

    draft::HotTickReport tick_report{};
    types.push_back(MakeType<draft::HotTickReport>(
        "HotTickReportDraft", "draft: per-tick counters",
        {{"commands_applied", RuntimeOffset(tick_report, &tick_report.commands_applied)},
         {"commands_dropped_stale", RuntimeOffset(tick_report, &tick_report.commands_dropped_stale)},
         {"commands_dropped_invalid",
          RuntimeOffset(tick_report, &tick_report.commands_dropped_invalid)},
         {"commands_dropped_overflow",
          RuntimeOffset(tick_report, &tick_report.commands_dropped_overflow)},
         {"timers_fired", RuntimeOffset(tick_report, &tick_report.timers_fired)},
         {"arena_allocations", RuntimeOffset(tick_report, &tick_report.arena_allocations)},
         {"arena_overflow", RuntimeOffset(tick_report, &tick_report.arena_overflow)},
         {"observers_run", RuntimeOffset(tick_report, &tick_report.observers_run)}}));

    draft::HotWorldConfig world_config{};
    types.push_back(MakeType<draft::HotWorldConfig>(
        "HotWorldConfigDraft", "draft: creation-time configuration",
        {{"max_commands", RuntimeOffset(world_config, &world_config.max_commands)},
         {"arena_bytes", RuntimeOffset(world_config, &world_config.arena_bytes)},
         {"max_timers", RuntimeOffset(world_config, &world_config.max_timers)},
         {"timer_buckets", RuntimeOffset(world_config, &world_config.timer_buckets)},
         {"max_observers", RuntimeOffset(world_config, &world_config.max_observers)},
         {"column_mask", RuntimeOffset(world_config, &world_config.column_mask)}}));

    // Real public hot-world value types (hot_world.h). These are additive to
    // the draft manifest entries above.
    HotCommand real_hot_command{};
    types.push_back(MakeType<HotCommand>(
        "HotCommand",
        "frozen command (32B, alignas(8), no pointers)",
        {{"expected_generation",
          RuntimeOffset(real_hot_command, &real_hot_command.expected_generation)},
         {"expected_epoch",
          RuntimeOffset(real_hot_command, &real_hot_command.expected_epoch)},
         {"a", RuntimeOffset(real_hot_command, &real_hot_command.a)},
         {"row", RuntimeOffset(real_hot_command, &real_hot_command.row)},
         {"opcode", RuntimeOffset(real_hot_command, &real_hot_command.opcode)},
         {"column", RuntimeOffset(real_hot_command, &real_hot_command.column)},
         {"aux", RuntimeOffset(real_hot_command, &real_hot_command.aux)}}));

    HotTickContext real_hot_context{};
    types.push_back(MakeType<HotTickContext>(
        "HotTickContext",
        "frozen per-tick context (24B, alignas(8))",
        {{"tick", RuntimeOffset(real_hot_context, &real_hot_context.tick)},
         {"game_time",
          RuntimeOffset(real_hot_context, &real_hot_context.game_time)},
         {"phase", RuntimeOffset(real_hot_context, &real_hot_context.phase)}}));

    HotTickReport real_hot_report{};
    types.push_back(MakeType<HotTickReport>(
        "HotTickReport",
        "frozen per-tick report (48B, alignas(8))",
        {{"tick", RuntimeOffset(real_hot_report, &real_hot_report.tick)},
         {"commands_applied",
          RuntimeOffset(real_hot_report, &real_hot_report.commands_applied)},
         {"commands_dropped_stale",
          RuntimeOffset(real_hot_report,
                        &real_hot_report.commands_dropped_stale)},
         {"commands_dropped_invalid",
          RuntimeOffset(real_hot_report,
                        &real_hot_report.commands_dropped_invalid)},
         {"commands_dropped_overflow",
          RuntimeOffset(real_hot_report,
                        &real_hot_report.commands_dropped_overflow)},
         {"timers_fired",
          RuntimeOffset(real_hot_report, &real_hot_report.timers_fired)},
         {"arena_allocations",
          RuntimeOffset(real_hot_report, &real_hot_report.arena_allocations)},
         {"arena_overflow",
          RuntimeOffset(real_hot_report, &real_hot_report.arena_overflow)},
         {"observers_run",
          RuntimeOffset(real_hot_report, &real_hot_report.observers_run)},
         {"rows_reset",
          RuntimeOffset(real_hot_report, &real_hot_report.rows_reset)}}));

    HotWorldConfig real_world_config{};
    types.push_back(MakeType<HotWorldConfig>(
        "HotWorldConfig",
        "frozen creation-time configuration (24B, align 4)",
        {{"max_commands",
          RuntimeOffset(real_world_config, &real_world_config.max_commands)},
         {"arena_bytes",
          RuntimeOffset(real_world_config, &real_world_config.arena_bytes)},
         {"max_timers",
          RuntimeOffset(real_world_config, &real_world_config.max_timers)},
         {"timer_buckets",
          RuntimeOffset(real_world_config, &real_world_config.timer_buckets)},
         {"max_observers",
          RuntimeOffset(real_world_config, &real_world_config.max_observers)},
         {"column_mask",
          RuntimeOffset(real_world_config, &real_world_config.column_mask)}}));

    TimerHandle real_timer_handle{};
    types.push_back(MakeType<TimerHandle>(
        "TimerHandle",
        "frozen timer handle (16B, alignas(8))",
        {{"generation",
          RuntimeOffset(real_timer_handle, &real_timer_handle.generation)},
         {"index", RuntimeOffset(real_timer_handle, &real_timer_handle.index)}}));

    HotTimerAddResult real_timer_add{};
    types.push_back(MakeType<HotTimerAddResult>(
        "HotTimerAddResult",
        "frozen AddTimer result (24B, alignas(8))",
        {{"status", RuntimeOffset(real_timer_add, &real_timer_add.status)},
         {"handle", RuntimeOffset(real_timer_add, &real_timer_add.handle)}}));

    return types;
}

#undef P4_OFFSET

[[nodiscard]] std::vector<std::pair<std::string, std::string>> BuildFormulas()
{
    return {
        {"protocol_write.working_set_bytes",
         "2 * sizeof(State) (source State mem_ + copy-commit result; excludes protocol tables)"},
        {"protocol_write.copy_bytes_per_unit",
         "2 * sizeof(State) for the copy-commit path (state copy in Commit + assignment to mem_); harness estimate, not an instruction or hardware counter"},
        {"protocol_write.write_reject.copy_bytes_per_unit",
         "0 on rejection (guard fails before ComputeNextMemory); harness expectation checked by validation"},
        {"tick_world.reference_floor.working_set_bytes",
         "rows * (sizeof(uint32 Flags) + sizeof(int32 Health) + sizeof(uint64 DamageTaken)) + rows * sizeof(WorldCommandDraft(8B)) + 64B per-tick arena"},
        {"tick_world.reference_floor.stream_bytes_per_unit",
         "rows * (4 + 8) traversal + P * H * (4 + 4) handler reads + rows * 8 command write/read"},
        {"tick_world.legacy_shape.working_set_bytes",
         "reference columns + rows * sizeof(EntityHandle=24 on 64-bit / 20 on 32-bit) + 2 * 4096B protocol world-state proxy + 64B per-tick arena"},
        {"tick_world.legacy_shape.stream_bytes_per_unit",
         "rows * (4 + 8) traversal + P * H * (4 + 4) handler reads + rows * 2 * 4096 protocol copy-commit bytes + P * sizeof(IngressEvent)"},
        {"tick_world.arena",
         "64 bytes per tick for world_hot; reference_floor/legacy_shape record the equivalent no-op allocation count only"},
        {"tick_world.world_hot.working_set_bytes",
         "rows*29 columns + rows*16 stamps + P*4 player_rows + 2*max(R,1)*32 command buffers + rows*4 row_counts + max(R,1)*4 order + 64B arena + 256*(56|48) timer entries + 256*24 fired scratch + 100*4 buckets + 2 pointers observers + 256B constants; harness estimate, excludes borrowed rows*16 SlotMeta and is not hardware"},
        {"tick_world.world_hot.stream_bytes_per_unit",
         "rows*(16 SlotMeta + 29 columns + 16 stamps) + P*sizeof(IngressEvent) + P*H*8 handler reads + rows*32 command write/read + 64B arena + 32*8 timer payloads (timer variant); harness estimate"},
        {"tick_world.world_hot.copy_bytes_per_unit",
         "0: fixed SoA columns are updated in place; no full-state or per-row copy (the command is a 32B value in a fixed buffer)"},
    };
}

[[nodiscard]] bool ValidateManifest(const LayoutManifest& manifest, std::string& detail)
{
    static constexpr const char* kRequired[] = {
        "IngressEvent",
        "ProtocolConfig",
        "ProtocolLayout",
        "EntityHandle",
        "SlotMetaDraft",
        "SessionRowDraft",
        "JobRowDraft",
        "EntityLayoutDraft",
        "HotCommandDraft",
        "HotTickContextDraft",
        "HotTickReportDraft",
        "HotWorldConfigDraft",
        "HotCommand",
        "HotTickContext",
        "HotTickReport",
        "HotWorldConfig",
        "TimerHandle",
        "HotTimerAddResult",
    };
    std::ostringstream message;
    bool ok = manifest.pointer_bits == static_cast<int>(sizeof(void*) * 8U);
    message << "pointer_bits=" << manifest.pointer_bits;
    for (const char* required : kRequired)
    {
        const auto found = std::find_if(manifest.types.begin(), manifest.types.end(),
                                        [required](const LayoutType& type) {
                                            return type.name == required;
                                        });
        if (found == manifest.types.end())
        {
            ok = false;
            message << " missing=" << required;
            continue;
        }
        if (found->size == 0 || found->align == 0)
        {
            ok = false;
            message << " bad_size=" << required;
        }
        for (const LayoutField& field : found->fields)
        {
            if (field.offset >= found->size)
            {
                ok = false;
                message << " bad_offset=" << required << "." << field.name;
            }
        }
        message << " " << required << "=" << found->size << "/" << found->align;
    }
    if (sizeof(draft::SessionRow) != 24 || sizeof(draft::HotCommand) != 32 ||
        sizeof(draft::HotTickContext) < 20 || sizeof(draft::HotTickContext) > 24 ||
        sizeof(draft::HotTickReport) != 32 ||
        sizeof(draft::HotWorldConfig) != 24 || sizeof(draft::JobRow) > 64 ||
        sizeof(draft::SlotMeta) > 16 || sizeof(HotCommand) != 32 ||
        sizeof(HotTickContext) != 24 || sizeof(HotTickReport) != 48 ||
        sizeof(HotWorldConfig) != 24 || sizeof(TimerHandle) != 16 ||
        sizeof(HotTimerAddResult) != 24)
    {
        ok = false;
        message << " draft_static_assert_violation";
    }
    message << (ok ? " PASS" : " FAIL");
    detail = message.str();
    return ok;
}

} // namespace

LayoutManifest BuildLayoutManifest()
{
    LayoutManifest manifest;
    manifest.pointer_bits = static_cast<int>(sizeof(void*) * 8U);
    manifest.compiler = CompilerLabel();
    manifest.generated_at = UtcTimestamp();
    manifest.types = BuildTypes();
    manifest.formulas = BuildFormulas();
    manifest.self_test_ok = ValidateManifest(manifest, manifest.self_test_detail);
    return manifest;
}

bool LayoutSelfTest(std::string& detail)
{
    const LayoutManifest manifest = BuildLayoutManifest();
    detail = manifest.self_test_detail;
    if (!manifest.self_test_ok)
    {
        return false;
    }
    const bool has_formulas = !manifest.formulas.empty();
    if (!has_formulas)
    {
        detail += " missing=formulas FAIL";
    }
    return has_formulas;
}

std::string LayoutManifestToJson(const LayoutManifest& manifest)
{
    std::ostringstream out;
    out << "{\n";
    out << "  \"schema\": " << manifest.schema << ",\n";
    out << "  \"kind\": \"p4-layout-manifest\",\n";
    out << "  \"generated_at\": \"" << JsonEscape(manifest.generated_at) << "\",\n";
    out << "  \"pointer_bits\": " << manifest.pointer_bits << ",\n";
    out << "  \"compiler\": \"" << JsonEscape(manifest.compiler) << "\",\n";
    out << "  \"self_test\": {\"ok\": " << (manifest.self_test_ok ? "true" : "false")
        << ", \"detail\": \"" << JsonEscape(manifest.self_test_detail) << "\"},\n";
    out << "  \"types\": [\n";
    for (std::size_t index = 0; index < manifest.types.size(); ++index)
    {
        const LayoutType& type = manifest.types[index];
        out << "    {\"name\": \"" << JsonEscape(type.name) << "\", \"sizeof\": " << type.size
            << ", \"alignof\": " << type.align << ", \"note\": \"" << JsonEscape(type.note)
            << "\", \"fields\": [";
        for (std::size_t field_index = 0; field_index < type.fields.size(); ++field_index)
        {
            const LayoutField& field = type.fields[field_index];
            if (field_index != 0)
            {
                out << ", ";
            }
            out << "{\"name\": \"" << JsonEscape(field.name) << "\", \"offset\": " << field.offset
                << "}";
        }
        out << "]}" << (index + 1 == manifest.types.size() ? "" : ",") << "\n";
    }
    out << "  ],\n";
    out << "  \"working_set_formulas\": [\n";
    for (std::size_t index = 0; index < manifest.formulas.size(); ++index)
    {
        out << "    {\"name\": \"" << JsonEscape(manifest.formulas[index].first)
            << "\", \"formula\": \"" << JsonEscape(manifest.formulas[index].second) << "\"}"
            << (index + 1 == manifest.formulas.size() ? "" : ",") << "\n";
    }
    out << "  ]\n";
    out << "}\n";
    return out.str();
}

std::string LayoutManifestToText(const LayoutManifest& manifest)
{
    std::ostringstream out;
    out << "layout manifest pointer_bits=" << manifest.pointer_bits
        << " compiler=\"" << manifest.compiler << "\"\n";
    out << "self_test=" << (manifest.self_test_ok ? "PASS" : "FAIL") << " "
        << manifest.self_test_detail << "\n";
    out << "type,sizeof,alignof,fields(offset)\n";
    for (const LayoutType& type : manifest.types)
    {
        out << type.name << "," << type.size << "," << type.align << ",";
        for (std::size_t index = 0; index < type.fields.size(); ++index)
        {
            if (index != 0)
            {
                out << ";";
            }
            out << type.fields[index].name << "=" << type.fields[index].offset;
        }
        out << "\n";
    }
    out << "working_set_formulas\n";
    for (const auto& formula : manifest.formulas)
    {
        out << formula.first << " = " << formula.second << "\n";
    }
    return out.str();
}

} // namespace p4bench
