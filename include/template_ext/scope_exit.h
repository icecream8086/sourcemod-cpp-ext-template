#pragma once

#include <type_traits>
#include <utility>

namespace template_ext
{

// Generic RAII rollback guard. The callable runs when the guard leaves scope
// unless Release() was called. The callable must not throw: a destructor that
// fails would otherwise terminate during stack unwinding.
//
//   auto guard = MakeScopeExit([&]() noexcept { rollback(); });
//   if (!commit()) return;        // rollback runs
//   guard.Release();              // committed: rollback does not run
//
// Non-copyable and non-movable so ownership of the cleanup is unique and the
// rollback cannot accidentally run twice.
template <typename Fn> class ScopeExit final
{
public:
    explicit ScopeExit(Fn fn) noexcept(std::is_nothrow_move_constructible_v<Fn>)
        : fn_(std::move(fn))
    {
        static_assert(std::is_invocable_v<Fn &>,
                      "ScopeExit callable must be invocable");
        static_assert(std::is_nothrow_invocable_v<Fn &>,
                      "ScopeExit callable must be noexcept");
    }

    ScopeExit(const ScopeExit &) = delete;
    ScopeExit &operator=(const ScopeExit &) = delete;

    ~ScopeExit() noexcept
    {
        if (active_)
            fn_();
    }

    // Commit: disarm the guard. Idempotent.
    void Release() noexcept { active_ = false; }

private:
    Fn fn_;
    bool active_ = true;
};

template <typename Fn> ScopeExit(Fn) -> ScopeExit<Fn>;

template <typename Fn>
[[nodiscard]] ScopeExit<std::decay_t<Fn>> MakeScopeExit(Fn &&fn)
{
    return ScopeExit<std::decay_t<Fn>>(std::forward<Fn>(fn));
}

} // namespace template_ext
