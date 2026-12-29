#pragma once

// Private hot dispatch tables for EngineIngress.
//
// IngressRuntime::Impl keeps the control plane (std::map<HookPointId,
// Installed>, provider transactions, subscriptions, leases) as the single
// authority. HotDispatch is a derived read-only dispatch view maintained only
// from successful, non-dispatching control-plane mutations:
//
//   * Slot          - one stable slot per active install; the open-addressing
//                     point index maps HookPointId.value() -> slot index.
//   * Group         - one group per installed (slot, event_kind, mode); the
//                     open-addressing group index maps that triple -> group.
//                     Intercept and Observe never share a group.
//   * HandlerRef[]  - per group, an ordered copy (registration / entry order)
//                     of the authoritative Installed::subscriptions handlers.
//
// Dispatch performs one point lookup (plus a one-group fast path when the
// install has a single capability) and walks the contiguous handler array; it
// never touches hooks_, never scans unrelated subscriptions and performs no
// allocation or mutation. All table maintenance (insert/erase/grow/rehash,
// handler rebuild) happens on the owning thread outside dispatch; dispatch
// itself only calls const lookup functions.
//
// Layout notes for the hot path:
//   * A Slot stores its single group index inline and links any additional
//     groups through Group::next_in_slot (no per-install vector allocation and
//     no extra pointer chase for the common single-capability install).
//   * Point/group index tables keep a scalar mask and the slot/group counts
//     are scalar members, so hot lookups never derive vector sizes by dividing
//     pointer differences for non-power-of-two element sizes.
//   * FindGroup has a small inline single-group fast path; the multi-group
//     hash probe lives in FindGroupIndexed and is only called for installs
//     with more than one capability.
//
// Slot/group indices are 32-bit; exhaustion of the index space is not a
// reachable workload (it would require 2^32 live installs/groups). Counts are
// high-water marks of the backing vector and never shrink until Reset().

#include "template_ext/engine_ingress.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace template_ext::ingress_detail
{

#if defined(__clang__) || defined(__GNUC__)
#define TEMPLATE_INGRESS_HOT_INLINE [[gnu::always_inline]] inline
#else
#define TEMPLATE_INGRESS_HOT_INLINE inline
#endif

using HotIndex = std::uint32_t;
inline constexpr HotIndex kHotNoIndex = std::numeric_limits<HotIndex>::max();

// Open-addressing map HookPointId.value() -> slot index (linear probing,
// tombstone deletion, load factor <= 0.5, rehash on the control plane).
class HotPointIndex
{
public:
    [[nodiscard]] HotIndex Find(std::uint32_t point) const noexcept
    {
        if (mask_ == 0)
        {
            return kHotNoIndex;
        }
        std::size_t probe = HashPoint(point) & mask_;
        for (;;)
        {
            const Entry& entry = EntryAt(probe);
            if (entry.state == kEmpty)
            {
                return kHotNoIndex;
            }
            if (entry.state == kFilled && entry.point == point)
            {
                return entry.value;
            }
            probe = (probe + 1) & mask_;
        }
    }

    void Insert(std::uint32_t point, HotIndex value)
    {
        EnsureCapacityForInsert();
        InsertNoGrow(point, value);
    }

    void Erase(std::uint32_t point) noexcept
    {
        if (mask_ == 0)
        {
            return;
        }
        std::size_t probe = HashPoint(point) & mask_;
        for (;;)
        {
            Entry& entry = EntryAt(probe);
            if (entry.state == kEmpty)
            {
                return;
            }
            if (entry.state == kFilled && entry.point == point)
            {
                entry.state = kTombstone;
                --live_;
                ++tombstones_;
                return;
            }
            probe = (probe + 1) & mask_;
        }
    }

    void Clear() noexcept
    {
        table_.clear();
        mask_ = 0;
        live_ = 0;
        tombstones_ = 0;
    }

private:
    struct Entry
    {
        std::uint32_t point = 0;
        HotIndex value = kHotNoIndex;
        std::uint8_t state = kEmpty;
    };

    static constexpr std::uint8_t kEmpty = 0;
    static constexpr std::uint8_t kFilled = 1;
    static constexpr std::uint8_t kTombstone = 2;
    static constexpr std::size_t kInitialCapacity = 8;

    // Iterator-based access: std::vector::operator[] carries a libstdc++
    // bounds assertion under _GLIBCXX_ASSERTIONS (the strict toolchain defines
    // it), which would add a size division to every hot probe. Iterator
    // dereference/arithmetic has no such assertion in release mode.
    [[nodiscard]] const Entry& EntryAt(std::size_t index) const noexcept
    {
        return *(table_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] Entry& EntryAt(std::size_t index) noexcept
    {
        return *(table_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] static std::size_t HashPoint(std::uint32_t point) noexcept
    {
        return static_cast<std::size_t>(point * 0x9E3779B1U);
    }

    void EnsureCapacityForInsert()
    {
        if (mask_ == 0)
        {
            table_.assign(kInitialCapacity, Entry{});
            mask_ = kInitialCapacity - 1;
            return;
        }
        if ((live_ + tombstones_ + 1) * 2 <= table_.size())
        {
            return;
        }
        std::size_t new_capacity = table_.size();
        while ((live_ + 1) * 2 > new_capacity)
        {
            new_capacity *= 2;
        }
        Rehash(new_capacity);
    }

    void Rehash(std::size_t new_capacity)
    {
        std::vector<Entry> old;
        old.swap(table_);
        table_.assign(new_capacity, Entry{});
        mask_ = new_capacity - 1;
        live_ = 0;
        tombstones_ = 0;
        for (const Entry& entry : old)
        {
            if (entry.state == kFilled)
            {
                InsertNoGrow(entry.point, entry.value);
            }
        }
    }

    void InsertNoGrow(std::uint32_t point, HotIndex value)
    {
        std::size_t probe = HashPoint(point) & mask_;
        std::size_t first_tombstone = table_.size();
        for (;;)
        {
            Entry& entry = EntryAt(probe);
            if (entry.state == kEmpty)
            {
                if (first_tombstone != table_.size())
                {
                    Entry& slot = EntryAt(first_tombstone);
                    slot.point = point;
                    slot.value = value;
                    slot.state = kFilled;
                    --tombstones_;
                }
                else
                {
                    entry.point = point;
                    entry.value = value;
                    entry.state = kFilled;
                }
                ++live_;
                return;
            }
            if (entry.state == kFilled && entry.point == point)
            {
                entry.value = value;
                return;
            }
            if (entry.state == kTombstone && first_tombstone == table_.size())
            {
                first_tombstone = probe;
            }
            probe = (probe + 1) & mask_;
        }
    }

    std::vector<Entry> table_;
    std::size_t mask_ = 0;
    std::size_t live_ = 0;
    std::size_t tombstones_ = 0;
};

// Open-addressing map (slot index, EventKind.value(), IngressMode) -> group
// index. The key fields are kept explicitly (no lossy bit packing) so the full
// 32-bit EventKind domain stays representable.
class HotGroupIndex
{
public:
    [[nodiscard]] HotIndex Find(HotIndex slot, std::uint32_t kind, IngressMode mode) const noexcept
    {
        if (mask_ == 0)
        {
            return kHotNoIndex;
        }
        std::size_t probe = HashKey(slot, kind, mode) & mask_;
        for (;;)
        {
            const Entry& entry = EntryAt(probe);
            if (entry.state == kEmpty)
            {
                return kHotNoIndex;
            }
            if (entry.state == kFilled && entry.slot == slot && entry.kind == kind &&
                entry.mode == mode)
            {
                return entry.value;
            }
            probe = (probe + 1) & mask_;
        }
    }

    void Insert(HotIndex slot, std::uint32_t kind, IngressMode mode, HotIndex value)
    {
        EnsureCapacityForInsert();
        InsertNoGrow(slot, kind, mode, value);
    }

    void Erase(HotIndex slot, std::uint32_t kind, IngressMode mode) noexcept
    {
        if (mask_ == 0)
        {
            return;
        }
        std::size_t probe = HashKey(slot, kind, mode) & mask_;
        for (;;)
        {
            Entry& entry = EntryAt(probe);
            if (entry.state == kEmpty)
            {
                return;
            }
            if (entry.state == kFilled && entry.slot == slot && entry.kind == kind &&
                entry.mode == mode)
            {
                entry.state = kTombstone;
                --live_;
                ++tombstones_;
                return;
            }
            probe = (probe + 1) & mask_;
        }
    }

    void Clear() noexcept
    {
        table_.clear();
        mask_ = 0;
        live_ = 0;
        tombstones_ = 0;
    }

private:
    struct Entry
    {
        HotIndex slot = kHotNoIndex;
        std::uint32_t kind = 0;
        IngressMode mode = IngressMode::Observe;
        HotIndex value = kHotNoIndex;
        std::uint8_t state = kEmpty;
    };

    static constexpr std::uint8_t kEmpty = 0;
    static constexpr std::uint8_t kFilled = 1;
    static constexpr std::uint8_t kTombstone = 2;
    static constexpr std::size_t kInitialCapacity = 8;

    [[nodiscard]] const Entry& EntryAt(std::size_t index) const noexcept
    {
        return *(table_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] Entry& EntryAt(std::size_t index) noexcept
    {
        return *(table_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] static std::size_t HashKey(HotIndex slot, std::uint32_t kind,
                                            IngressMode mode) noexcept
    {
        std::uint64_t mixed = (static_cast<std::uint64_t>(slot) << 32) |
                              static_cast<std::uint64_t>(kind);
        mixed ^= static_cast<std::uint64_t>(static_cast<std::uint8_t>(mode)) *
                 0x9E3779B97F4A7C15ULL;
        mixed ^= mixed >> 33U;
        mixed *= 0xFF51AFD7ED558CCDULL;
        mixed ^= mixed >> 33U;
        return static_cast<std::size_t>(mixed);
    }

    void EnsureCapacityForInsert()
    {
        if (mask_ == 0)
        {
            table_.assign(kInitialCapacity, Entry{});
            mask_ = kInitialCapacity - 1;
            return;
        }
        if ((live_ + tombstones_ + 1) * 2 <= table_.size())
        {
            return;
        }
        std::size_t new_capacity = table_.size();
        while ((live_ + 1) * 2 > new_capacity)
        {
            new_capacity *= 2;
        }
        Rehash(new_capacity);
    }

    void Rehash(std::size_t new_capacity)
    {
        std::vector<Entry> old;
        old.swap(table_);
        table_.assign(new_capacity, Entry{});
        mask_ = new_capacity - 1;
        live_ = 0;
        tombstones_ = 0;
        for (const Entry& entry : old)
        {
            if (entry.state == kFilled)
            {
                InsertNoGrow(entry.slot, entry.kind, entry.mode, entry.value);
            }
        }
    }

    void InsertNoGrow(HotIndex slot, std::uint32_t kind, IngressMode mode, HotIndex value)
    {
        std::size_t probe = HashKey(slot, kind, mode) & mask_;
        std::size_t first_tombstone = table_.size();
        for (;;)
        {
            Entry& entry = EntryAt(probe);
            if (entry.state == kEmpty)
            {
                if (first_tombstone != table_.size())
                {
                    Entry& target = EntryAt(first_tombstone);
                    target.slot = slot;
                    target.kind = kind;
                    target.mode = mode;
                    target.value = value;
                    target.state = kFilled;
                    --tombstones_;
                }
                else
                {
                    entry.slot = slot;
                    entry.kind = kind;
                    entry.mode = mode;
                    entry.value = value;
                    entry.state = kFilled;
                }
                ++live_;
                return;
            }
            if (entry.state == kFilled && entry.slot == slot && entry.kind == kind &&
                entry.mode == mode)
            {
                entry.value = value;
                return;
            }
            if (entry.state == kTombstone && first_tombstone == table_.size())
            {
                first_tombstone = probe;
            }
            probe = (probe + 1) & mask_;
        }
    }

    std::vector<Entry> table_;
    std::size_t mask_ = 0;
    std::size_t live_ = 0;
    std::size_t tombstones_ = 0;
};

class HotDispatch
{
public:
    using HandlerRef = IngressHandlerRef;

    struct Group
    {
        HotIndex slot = kHotNoIndex;
        HotIndex next_free = kHotNoIndex;
        HotIndex next_in_slot = kHotNoIndex;
        EventKind kind;
        IngressMode mode = IngressMode::Observe;
        bool synchronous = false;
        bool live = false;
        std::vector<HandlerRef> handlers;

        Group(HotIndex slot_, EventKind kind_, IngressMode mode_, bool synchronous_) noexcept
            : slot(slot_), kind(kind_), mode(mode_), synchronous(synchronous_)
        {
        }
    };

    struct Slot
    {
        HookToken token;
        HotIndex single_group = kHotNoIndex;
        HotIndex first_group = kHotNoIndex;
        HotIndex self = kHotNoIndex;
        HotIndex next_free = kHotNoIndex;
        std::uint32_t group_count = 0;
        bool active = false;

        explicit Slot(const HookToken& token_) noexcept : token(token_) {}
    };

    // ---- hot read-only lookups (no allocation, no mutation) ----------------

    [[nodiscard]] TEMPLATE_INGRESS_HOT_INLINE const Slot* FindSlot(const HookToken& token) noexcept
    {
        // One-entry hint: repeated events for the same token (the dominant
        // single-hook-point case) skip the point-index probe. The hint is only
        // a derived lookup accelerator and is always re-validated against the
        // slot's active flag and full token, so stale/reused slots and old
        // tokens still fall through to the point index below.
        const HotIndex cached = cached_slot_;
        if (cached < slot_count_)
        {
            const Slot& entry = SlotAt(cached);
            if (entry.active && entry.token == token)
            {
                return &entry;
            }
        }
        const HotIndex slot = point_index_.Find(token.point.value());
        if (slot >= slot_count_)
        {
            return nullptr;
        }
        const Slot& entry = SlotAt(slot);
        if (!entry.active || !(entry.token == token))
        {
            return nullptr;
        }
        cached_slot_ = slot;
        return &entry;
    }

    // Single-capability fast path (inline, no hash probe); installs with more
    // than one capability go through FindGroupIndexed.
    [[nodiscard]] TEMPLATE_INGRESS_HOT_INLINE HotIndex FindGroup(const Slot& entry, EventKind kind,
                                                                 IngressMode mode) const noexcept
    {
        if (entry.group_count == 1)
        {
            const HotIndex candidate = entry.single_group;
            if (candidate < group_count_)
            {
                const Group& group = GroupRef(candidate);
                if (group.live && group.slot == entry.self && group.kind == kind &&
                    group.mode == mode)
                {
                    return candidate;
                }
            }
            return kHotNoIndex;
        }
        return FindGroupIndexed(entry, kind, mode);
    }

    [[nodiscard]] HotIndex FindGroupAt(HotIndex slot, EventKind kind, IngressMode mode) const noexcept
    {
        if (slot >= slot_count_)
        {
            return kHotNoIndex;
        }
        return FindGroup(SlotAt(slot), kind, mode);
    }

    // Validates a queued event's cached (slot, group) resolution against the
    // current table without repeating the point/group probes.
    [[nodiscard]] TEMPLATE_INGRESS_HOT_INLINE bool CacheValid(HotIndex slot, HotIndex group,
                                                              const HookToken& token,
                                                              EventKind kind,
                                                              IngressMode mode) const noexcept
    {
        if (slot >= slot_count_ || group >= group_count_)
        {
            return false;
        }
        const Slot& entry = SlotAt(slot);
        if (!entry.active || !(entry.token == token))
        {
            return false;
        }
        const Group& candidate = GroupRef(group);
        return candidate.live && candidate.slot == slot && candidate.kind == kind &&
               candidate.mode == mode;
    }

    [[nodiscard]] TEMPLATE_INGRESS_HOT_INLINE const Group& GroupAt(HotIndex group) const noexcept
    {
        return GroupRef(group);
    }

    // ---- control-plane maintenance (never called during dispatch) ---------

    HotIndex AddInstall(const HookToken& token, std::span<const IngressCapability> capabilities)
    {
        HotIndex slot = kHotNoIndex;
        if (free_slot_head_ != kHotNoIndex)
        {
            slot = free_slot_head_;
            free_slot_head_ = SlotAt(slot).next_free;
            Slot& entry = SlotRef(slot);
            entry.token = token;
            entry.single_group = kHotNoIndex;
            entry.first_group = kHotNoIndex;
            entry.self = slot;
            entry.next_free = kHotNoIndex;
            entry.group_count = 0;
            entry.active = true;
        }
        else
        {
            slot = static_cast<HotIndex>(slots_.size());
            slots_.emplace_back(token);
            Slot& entry = SlotRef(slot);
            entry.self = slot;
            entry.active = true;
            slot_count_ = slots_.size();
        }
        for (const IngressCapability& capability : capabilities)
        {
            const HotIndex group =
                CreateGroup(slot, capability.event_kind, capability.mode, capability.synchronous);
            Slot& entry = SlotRef(slot);
            if (entry.group_count == 0)
            {
                entry.single_group = group;
            }
            GroupMut(group).next_in_slot = entry.first_group;
            entry.first_group = group;
            ++entry.group_count;
        }
        point_index_.Insert(token.point.value(), slot);
        cached_slot_ = slot;
        return slot;
    }

    void AppendHandler(HotIndex slot, EventKind kind, IngressMode mode, HandlerRef handler)
    {
        const HotIndex group = FindGroupAt(slot, kind, mode);
        if (group != kHotNoIndex)
        {
            GroupMut(group).handlers.push_back(handler);
        }
    }

    void ClearHandlers(HotIndex slot) noexcept
    {
        if (slot >= slot_count_)
        {
            return;
        }
        for (HotIndex group = SlotAt(slot).first_group; group != kHotNoIndex;
             group = GroupRef(group).next_in_slot)
        {
            GroupMut(group).handlers.clear();
        }
    }

    // Withdraws an install from dispatch (uninstall attempt / quarantine) and
    // releases its groups. The slot stays allocated (inactive) until
    // RemoveInstall so the point index never dangles during teardown.
    void Quarantine(HotIndex slot) noexcept
    {
        if (slot >= slot_count_)
        {
            return;
        }
        Slot& entry = SlotRef(slot);
        entry.active = false;
        if (cached_slot_ == slot)
        {
            cached_slot_ = kHotNoIndex;
        }
        HotIndex group = entry.first_group;
        while (group != kHotNoIndex)
        {
            Group& current = GroupMut(group);
            const HotIndex next = current.next_in_slot;
            group_index_.Erase(current.slot, current.kind.value(), current.mode);
            current.live = false;
            current.handlers.clear();
            current.next_in_slot = kHotNoIndex;
            current.next_free = free_group_head_;
            free_group_head_ = group;
            group = next;
        }
        entry.single_group = kHotNoIndex;
        entry.first_group = kHotNoIndex;
        entry.group_count = 0;
    }

    void RemoveInstall(HotIndex slot) noexcept
    {
        if (slot >= slot_count_)
        {
            return;
        }
        Quarantine(slot);
        Slot& entry = SlotRef(slot);
        point_index_.Erase(entry.token.point.value());
        entry.next_free = free_slot_head_;
        free_slot_head_ = slot;
    }

    // Drops every slot/group/index entry (runtime destruction path). Intrusive
    // free lists are reset as well; no allocation and no throw.
    void Reset() noexcept
    {
        slots_.clear();
        groups_.clear();
        point_index_.Clear();
        group_index_.Clear();
        free_slot_head_ = kHotNoIndex;
        free_group_head_ = kHotNoIndex;
        cached_slot_ = kHotNoIndex;
        slot_count_ = 0;
        group_count_ = 0;
    }

private:
    // Iterator-based access for the hot path: std::vector::operator[] adds a
    // libstdc++ bounds assertion under _GLIBCXX_ASSERTIONS (the strict
    // toolchain defines it), which would put a size division into every hot
    // lookup. Release-mode iterator arithmetic/dereference has no assertion.
    [[nodiscard]] const Slot& SlotAt(HotIndex index) const noexcept
    {
        return *(slots_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] Slot& SlotRef(HotIndex index) noexcept
    {
        return *(slots_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] const Group& GroupRef(HotIndex index) const noexcept
    {
        return *(groups_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] Group& GroupMut(HotIndex index) noexcept
    {
        return *(groups_.begin() + static_cast<std::ptrdiff_t>(index));
    }

    [[nodiscard]] HotIndex FindGroupIndexed(const Slot& entry, EventKind kind,
                                            IngressMode mode) const noexcept
    {
        if (entry.group_count == 0)
        {
            return kHotNoIndex;
        }
        const HotIndex candidate = group_index_.Find(entry.self, kind.value(), mode);
        if (candidate >= group_count_)
        {
            return kHotNoIndex;
        }
        const Group& group = GroupRef(candidate);
        if (!group.live || group.slot != entry.self || !(group.kind == kind) || group.mode != mode)
        {
            return kHotNoIndex;
        }
        return candidate;
    }

    HotIndex CreateGroup(HotIndex slot, EventKind kind, IngressMode mode, bool synchronous)
    {
        HotIndex index = kHotNoIndex;
        if (free_group_head_ != kHotNoIndex)
        {
            index = free_group_head_;
            free_group_head_ = GroupRef(index).next_free;
            Group& group = GroupMut(index);
            group.slot = slot;
            group.kind = kind;
            group.mode = mode;
            group.synchronous = synchronous;
            group.live = true;
            group.next_free = kHotNoIndex;
            group.next_in_slot = kHotNoIndex;
            group.handlers.clear();
        }
        else
        {
            index = static_cast<HotIndex>(groups_.size());
            groups_.emplace_back(slot, kind, mode, synchronous);
            GroupMut(index).live = true;
            group_count_ = groups_.size();
        }
        group_index_.Insert(slot, kind.value(), mode, index);
        return index;
    }

    std::vector<Slot> slots_;
    std::vector<Group> groups_;
    HotPointIndex point_index_;
    HotGroupIndex group_index_;
    HotIndex free_slot_head_ = kHotNoIndex;
    HotIndex free_group_head_ = kHotNoIndex;
    HotIndex cached_slot_ = kHotNoIndex;
    std::size_t slot_count_ = 0;
    std::size_t group_count_ = 0;
};

#undef TEMPLATE_INGRESS_HOT_INLINE

} // namespace template_ext::ingress_detail
