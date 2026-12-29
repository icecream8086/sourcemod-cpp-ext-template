#pragma once

// Layout manifest (bench-only).
//
// Records sizeof/alignof/offsetof for the public contracts that the hot paths
// touch plus *draft* candidate structures (in namespace p4bench::draft). The
// drafts are bench-local declarations only: they do not include or modify
// production headers and are not a commitment to a production layout freeze.
// static_asserts below pin the draft invariants on both 32-bit and 64-bit builds.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "template_ext/engine_ingress.h"
#include "template_ext/protocol.h"
#include "template_ext/protocol_types.h"

namespace p4bench
{

namespace draft
{

// Draft: merged entity-slot metadata (gen + live) consumed read-only by the
// hot world. 16 bytes on 64-bit with natural uint64 alignment; 12 bytes on
// i386 (uint64 align 4). No pointer members.
struct SlotMeta
{
    std::uint64_t gen;
    std::uint8_t live;
};
static_assert(std::is_trivially_copyable_v<SlotMeta>, "SlotMeta draft must stay trivially copyable");
static_assert(alignof(SlotMeta) == alignof(std::uint64_t),
              "SlotMeta draft must keep natural uint64 alignment");
static_assert(sizeof(SlotMeta) <= 16 && sizeof(SlotMeta) >= 9,
              "SlotMeta draft must stay compact (<=16 bytes)");
static_assert(offsetof(SlotMeta, gen) == 0, "SlotMeta draft gen must be first");

// Draft: hot session row {active, sess_gen, last_writer}, 24 bytes on
// both 32-bit and 64-bit.
struct SessionRow
{
    std::uint64_t active;
    std::uint64_t sess_gen;
    std::uint64_t last_writer;
};
static_assert(sizeof(SessionRow) == 24, "SessionRow draft must be exactly 24 bytes");

// Draft: fixed-size job protocol row with optional payload moved out
// of the row. Target <= 64 bytes on both architectures.
struct JobRow
{
    std::uint32_t plugin_index;
    std::uint8_t state;
    std::uint64_t owner_gen;
    std::optional<template_ext::EntityHandle> owner_handle;
    std::uint64_t ticket;
    std::uint64_t confirmed_ticket;
};
static_assert(sizeof(JobRow) <= 64, "JobRow draft must stay <= 64 bytes");

// Draft: illustrative AoS projection of the candidate per-row columns
// (Flags/Health/LifeState/DamageTaken/DamageDealt/LastEventTick). The layout uses
// the real SoA column set; recorded only to make the draft row cost visible.
struct EntityLayout
{
    std::uint32_t flags;
    std::int32_t health;
    std::uint8_t life_state;
    std::uint64_t damage_taken;
    std::uint64_t damage_dealt;
    std::uint32_t last_event_tick;
};

// Draft: trivially copyable fixed-width command; no pointers; 32 bytes.
struct HotCommand
{
    std::uint64_t expected_generation;
    std::uint64_t expected_epoch;
    std::uint64_t a;
    std::uint32_t row;
    std::uint8_t opcode;
    std::uint8_t column;
    std::uint16_t aux;
};
static_assert(std::is_trivially_copyable_v<HotCommand>, "HotCommand draft must stay trivially copyable");
static_assert(sizeof(HotCommand) == 32, "HotCommand draft must be exactly 32 bytes");

// Draft: per-tick context (opaque game time; core never reads a clock).
struct HotTickContext
{
    std::uint64_t tick;
    std::uint64_t game_time;
    std::uint8_t phase;
};
// 24 bytes on 64-bit (uint64 align 8) and 20 bytes on i386 (uint64 align 4).
static_assert(sizeof(HotTickContext) >= 20 && sizeof(HotTickContext) <= 24,
              "HotTickContext draft must stay compact (20/24 bytes)");

// Draft: per-tick counters (8 x uint32).
struct HotTickReport
{
    std::uint32_t commands_applied;
    std::uint32_t commands_dropped_stale;
    std::uint32_t commands_dropped_invalid;
    std::uint32_t commands_dropped_overflow;
    std::uint32_t timers_fired;
    std::uint32_t arena_allocations;
    std::uint32_t arena_overflow;
    std::uint32_t observers_run;
};
static_assert(sizeof(HotTickReport) == 32, "HotTickReport draft must be 32 bytes");

// Draft: creation-time world configuration (6 x uint32).
struct HotWorldConfig
{
    std::uint32_t max_commands;
    std::uint32_t arena_bytes;
    std::uint32_t max_timers;
    std::uint32_t timer_buckets;
    std::uint32_t max_observers;
    std::uint32_t column_mask;
};
static_assert(sizeof(HotWorldConfig) == 24, "HotWorldConfig draft must be 24 bytes");

} // namespace draft

// Instance types used only to make ProtocolSnapshot<State, Op> concrete in the
// manifest.
struct ManifestState
{
    std::uint64_t value;
};
struct ManifestOp
{
    std::uint64_t delta;
};

struct LayoutField
{
    std::string name;
    std::uint64_t offset = 0;
};

struct LayoutType
{
    std::string name;
    std::uint32_t size = 0;
    std::uint32_t align = 0;
    std::vector<LayoutField> fields;
    std::string note;
};

struct LayoutManifest
{
    int schema = 1;
    int pointer_bits = 0;
    std::string compiler;
    std::string generated_at;
    std::vector<LayoutType> types;
    std::vector<std::pair<std::string, std::string>> formulas;
    bool self_test_ok = false;
    std::string self_test_detail;
};

[[nodiscard]] LayoutManifest BuildLayoutManifest();
[[nodiscard]] std::string LayoutManifestToJson(const LayoutManifest& manifest);
[[nodiscard]] std::string LayoutManifestToText(const LayoutManifest& manifest);
[[nodiscard]] bool LayoutSelfTest(std::string& detail);

} // namespace p4bench
