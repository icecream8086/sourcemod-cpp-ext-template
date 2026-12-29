#pragma once

// Host-test synthetic / fake ingress provider. SDK-free and test-only.
//
// It implements the private provider seam and records every Install/Uninstall
// call so tests can assert transactional behavior. Scripting knobs simulate:
//   - arbitrary capability advertisements (missing, conflicting, malformed)
//   - provider status unavailable or throwing from Status/Capabilities
//   - Install failure on a given call or when a given capability is requested,
//     optionally leaving a "partially installed" live record behind (a faulty
//     provider) so the runtime's defensive rollback is exercised
//   - Uninstall failure or exception on a given call (quarantine/retry paths)
//   - event emission through the runtime-provided sink (Emit/Post helpers)
//
// Lifetime: the state object is shared with the test; provider-owned sink
// pointers in the state must not be used after the owning runtime is destroyed.

#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace template_ext::test
{

struct FakeProviderCall
{
    enum class Op : std::uint8_t
    {
        Install,
        Uninstall,
    };

    Op op = Op::Install;
    std::uint64_t sequence = 0;
    HookPointId point;
    HookToken token;
    std::vector<IngressCapability> capabilities{};
};

struct FakeProviderState
{
    IngressStatus status{true, true, "fake provider ready"};
    std::vector<IngressCapability> capabilities{};

    // 1-based call index that fails; 0 means never.
    int install_fail_at_call = 0;
    // If Install fails, still record a live install (and sink) until the
    // runtime calls Uninstall(token). Simulates a provider with partial state.
    bool partial_install_on_failure = false;
    // Fail Install when the request contains this capability.
    std::optional<IngressCapability> fail_install_if_capability{};
    ErrorKind install_failure_kind = ErrorKind::Io;

    // 1-based call index that fails; 0 means never. A failing Uninstall leaves
    // the live record in place.
    int uninstall_fail_at_call = 0;
    ErrorKind uninstall_failure_kind = ErrorKind::Io;

    bool throw_on_status = false;
    bool throw_on_capabilities = false;
    bool throw_on_install = false;
    bool throw_on_uninstall = false;

    int install_calls = 0;
    int uninstall_calls = 0;
    std::uint64_t next_sequence = 0;
    std::vector<FakeProviderCall> calls{};
    std::map<HookPointId, HookToken> live{};
    ingress_detail::IIngressEventSink* sink = nullptr;
};

class FakeIngressProvider final : public ingress_detail::IIngressProvider
{
public:
    explicit FakeIngressProvider(std::shared_ptr<FakeProviderState> state = std::make_shared<FakeProviderState>())
        : state_(std::move(state))
    {
    }

    [[nodiscard]] std::shared_ptr<FakeProviderState> state() const noexcept { return state_; }

    [[nodiscard]] IngressStatus Status() const override
    {
        if (state_->throw_on_status)
        {
            throw std::runtime_error("fake provider Status threw");
        }
        return state_->status;
    }

    [[nodiscard]] std::vector<IngressCapability> Capabilities() const override
    {
        if (state_->throw_on_capabilities)
        {
            throw std::runtime_error("fake provider Capabilities threw");
        }
        return state_->capabilities;
    }

    [[nodiscard]] Result<void> Install(const ingress_detail::IngressProviderInstallRequest& request) override
    {
        ++state_->install_calls;
        FakeProviderCall call{FakeProviderCall::Op::Install,
                              ++state_->next_sequence,
                              request.hook_point,
                              request.token,
                              std::vector<IngressCapability>(
                                  request.capabilities.begin(),
                                  request.capabilities.end())};
        state_->calls.push_back(std::move(call));

        const int current_call = state_->install_calls;
        if (state_->throw_on_install)
        {
            throw std::runtime_error("fake provider Install threw");
        }

        bool fail = state_->install_fail_at_call == current_call;
        if (!fail && state_->fail_install_if_capability.has_value())
        {
            fail = std::find(request.capabilities.begin(), request.capabilities.end(),
                             *state_->fail_install_if_capability) != request.capabilities.end();
        }
        if (fail)
        {
            if (state_->partial_install_on_failure)
            {
                state_->live.insert_or_assign(request.hook_point, request.token);
                state_->sink = request.sink;
            }
            return Fail(state_->install_failure_kind,
                        "fake provider Install failed on call " + std::to_string(current_call));
        }

        state_->live.insert_or_assign(request.hook_point, request.token);
        state_->sink = request.sink;
        return {};
    }

    [[nodiscard]] Result<void> Uninstall(const ingress_detail::IngressProviderUninstallRequest& request) override
    {
        ++state_->uninstall_calls;
        FakeProviderCall call{FakeProviderCall::Op::Uninstall,
                              ++state_->next_sequence,
                              request.hook_point,
                              request.token,
                              std::vector<IngressCapability>(
                                  request.capabilities.begin(),
                                  request.capabilities.end())};
        state_->calls.push_back(std::move(call));

        const int current_call = state_->uninstall_calls;
        if (state_->throw_on_uninstall)
        {
            throw std::runtime_error("fake provider Uninstall threw");
        }
        if (state_->uninstall_fail_at_call == current_call)
        {
            return Fail(state_->uninstall_failure_kind,
                        "fake provider Uninstall failed on call " + std::to_string(current_call));
        }

        const auto found = state_->live.find(request.hook_point);
        if (found != state_->live.end() && found->second == request.token)
        {
            state_->live.erase(found);
        }
        if (state_->live.empty())
        {
            state_->sink = nullptr;
        }
        return {};
    }

    // Synthetic emission helpers through the sink captured at Install. They
    // fail with Permission when this provider has no live sink.

    [[nodiscard]] Result<IngressVerdict> Emit(const IngressEvent& event) const
    {
        if (state_->sink == nullptr)
        {
            return Fail(ErrorKind::Permission, "fake provider has no active sink");
        }
        return state_->sink->Emit(event);
    }

    [[nodiscard]] Result<void> Post(const IngressEvent& event) const
    {
        if (state_->sink == nullptr)
        {
            return Fail(ErrorKind::Permission, "fake provider has no active sink");
        }
        return state_->sink->Post(event);
    }

private:
    std::shared_ptr<FakeProviderState> state_;
};

} // namespace template_ext::test
