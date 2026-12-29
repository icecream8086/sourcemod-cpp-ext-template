// Public-header isolation / API-shape check.
//
// Compiled WITHOUT the private provider include path (-Isrc/runtime is absent):
//   g++ -std=c++20 -Wall -Wextra -Werror -pedantic
//       -Iinclude -Ithird_party/tl_expected/include
//       tests/ingress/test_public_header.cpp -o /tmp/template_ingress_public_header_test
//
// Success proves that include/template_ext/engine_ingress.h is self-contained,
// exposes no provider-only types, and can be consumed by SDK-free modules.

#include "template_ext/engine_ingress.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <type_traits>
#include <unordered_set>
#include <vector>

static_assert(std::is_abstract_v<template_ext::EngineIngress>);
static_assert(std::is_base_of_v<template_ext::EngineIngress, template_ext::IngressRuntime>);
static_assert(!std::is_copy_constructible_v<template_ext::EngineIngress>);
static_assert(!std::is_move_constructible_v<template_ext::EngineIngress>);
static_assert(!std::is_copy_constructible_v<template_ext::IngressRuntime>);
static_assert(!std::is_copy_assignable_v<template_ext::IngressRuntime>);
static_assert(!std::is_move_constructible_v<template_ext::IngressRuntime>);
static_assert(!std::is_move_assignable_v<template_ext::IngressRuntime>);
static_assert(!std::is_default_constructible_v<template_ext::IngressRuntime>);
static_assert(!std::is_constructible_v<template_ext::IngressRuntime>);

static_assert(std::is_trivially_copyable_v<template_ext::HookToken>);
static_assert(std::is_trivially_copyable_v<template_ext::IngressCapability>);
static_assert(std::is_trivially_copyable_v<template_ext::IngressVerdict>);
static_assert(std::is_trivially_copyable_v<template_ext::IngressEvent>);
static_assert(std::is_trivially_copyable_v<template_ext::IngressDispatchReport>);
static_assert(!std::is_default_constructible_v<template_ext::EventKind>);
static_assert(!std::is_default_constructible_v<template_ext::HookToken>);
static_assert(!std::is_default_constructible_v<template_ext::IngressCapability>);
static_assert(!std::is_default_constructible_v<template_ext::IngressEvent>);
static_assert(!std::is_default_constructible_v<template_ext::IngressInstallRequest>);
static_assert(std::is_trivially_copyable_v<template_ext::HookPointId>);
static_assert(std::is_trivially_copyable_v<template_ext::SessionGeneration>);
static_assert(std::is_trivially_copyable_v<template_ext::InstallGeneration>);
static_assert(sizeof(template_ext::IngressEvent::args) == template_ext::kIngressMaxArgs * sizeof(std::uint64_t));
static_assert(sizeof(template_ext::IngressEvent::data) == template_ext::kIngressInlineBytes);
static_assert(template_ext::kIngressMaxArgs == 4);
static_assert(template_ext::kIngressInlineBytes == 64);

int main()
{
    using namespace template_ext;

    const EventKind kinds[] = {
        event_kinds::ClientConnected, event_kinds::ClientPutInServer, event_kinds::ClientDisconnected,
        event_kinds::ServerActivated,  event_kinds::GameFrame,       event_kinds::SoundEmit,
        event_kinds::Damage,
    };
    for (const EventKind kind : kinds)
    {
        if (!kind.valid())
        {
            return 1;
        }
    }
    if (EventKind::TryFromValue(0).has_value() || !EventKind::TryFromValue(7).has_value())
    {
        return 1;
    }

    const IngressCapability first{event_kinds::SoundEmit, IngressMode::Intercept, true};
    const IngressCapability second{event_kinds::SoundEmit, IngressMode::Intercept, true};
    const IngressCapability third{event_kinds::SoundEmit, IngressMode::Observe, false};
    const std::set<IngressCapability> ordered{third, first, second};
    const std::unordered_set<IngressCapability, IngressCapabilityHash> hashed{first, second, third};
    const std::unordered_set<IngressCapability> std_hashed{first, third};
    // (event_kind, mode, synchronous) ordering: Observe(0) sorts before Intercept(1).
    if (ordered.size() != 2 || hashed.size() != 2 || std_hashed.size() != 2 || !(first == second) ||
        !(third < first) || !(first > third))
    {
        return 1;
    }

    const HookToken token{HookPointId::Valid(1), SessionGeneration::Valid(2),
                          InstallGeneration::Valid(3)};
    if (!token.valid() ||
        !(token < HookToken{HookPointId::Valid(2), SessionGeneration::Valid(2),
                            InstallGeneration::Valid(3)}))
    {
        return 1;
    }

    IngressEvent event{token, event_kinds::Damage, IngressMode::Intercept};
    if (event.arg_count != 0 || event.data_size != 0 || event.kind.valid() == false)
    {
        return 1;
    }
    return 0;
}
