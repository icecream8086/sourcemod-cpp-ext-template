#pragma once

// Lifetime and function-effect annotations used by the L4D2 strict profile.
//
// Clang's lifetime analysis only reports on interfaces that carry
// [[clang::lifetimebound]] / lifetime capture annotations; without them it
// stays silent. These macros are pure compile-time attributes and are empty
// on compilers that do not support them.
//
// Absorbed from sourcemod-lobby-guard/include/lobby_guard/lifetime.hpp:
//   STRICT_LIFETIMEBOUND             return reference/pointer tied to input/*this
//   STRICT_LIFETIME_CAPTURE_BY_THIS  constructor/method stores a reference or
//                                    callback in *this (caller must outlive us)
//   STRICT_NOESCAPE                  pointer is only used during the call
//   STRICT_NONBLOCKING               function must not block
//   STRICT_NONALLOCATING             function must not allocate

#if defined(__clang__) && __has_attribute(lifetimebound)
#define STRICT_LIFETIMEBOUND [[clang::lifetimebound]]
#else
#define STRICT_LIFETIMEBOUND
#endif

#if defined(__clang__) && __has_attribute(lifetime_capture_by_this)
#define STRICT_LIFETIME_CAPTURE_BY_THIS [[clang::lifetime_capture_by_this]]
#else
#define STRICT_LIFETIME_CAPTURE_BY_THIS
#endif

#if defined(__clang__) && __has_attribute(noescape)
#define STRICT_NOESCAPE [[clang::noescape]]
#else
#define STRICT_NOESCAPE
#endif

#if defined(__clang__) && __has_attribute(nonblocking)
#define STRICT_NONBLOCKING [[clang::nonblocking]]
#else
#define STRICT_NONBLOCKING
#endif

#if defined(__clang__) && __has_attribute(nonallocating)
#define STRICT_NONALLOCATING [[clang::nonallocating]]
#else
#define STRICT_NONALLOCATING
#endif
