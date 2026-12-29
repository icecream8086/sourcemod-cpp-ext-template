#pragma once

// Test-only SDK-free fakes for HostCallbackProvider and HostSafePointDriver.
//
// FakeHostCallbackPort implements the injectable IHostCallbackPort seam and
// records every registration/unregistration call. Knobs inject returned
// errors, thrown exceptions (with or without retained partial state), and
// repeated unregistration failures so rollback/quarantine retries can be
// exercised deterministically. Fake sinks are only invoked explicitly by the
// tests through FakeHostPortState::FireClient / FireGameFrame, mirroring
// SourceMod's main-thread callback timing.
//
// RecordingEventSink is a standalone IIngressEventSink recording Emit/Post
// calls with optional failure/throwing/queue-limit knobs for direct provider
// tests that do not need an IngressRuntime.

#include "binding/ingress/host_callback_provider.h"
#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

#include <cstddef>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace template_ext::test
{

struct FakeHostPortState
{
    IngressStatus status{true, true, "fake host port ready"};
    bool throw_on_status = false;

    // Remaining failures for the corresponding port call; each failure
    // decrements the counter and returns an Io error without changing state.
    int register_client_failures_remaining = 0;
    int register_frame_failures_remaining = 0;
    int unregister_client_failures_remaining = 0;
    int unregister_frame_failures_remaining = 0;

    bool throw_on_register_client = false;
    bool throw_on_register_frame = false;
    bool throw_on_unregister_client = false;
    bool throw_on_unregister_frame = false;
    // When a registration throws, optionally retain the sink first so the
    // provider sees an ambiguous partial registration.
    bool partial_on_register_throw = false;

    int register_client_calls = 0;
    int unregister_client_calls = 0;
    int register_frame_calls = 0;
    int unregister_frame_calls = 0;

    binding::IHostCallbackSink* client_sink = nullptr;
    binding::IHostCallbackSink* frame_sink = nullptr;

    // Simulate host callback delivery from the game main thread.
    void FireClient(EventKind kind, int argument) const
    {
        if (client_sink != nullptr)
        {
            client_sink->OnHostClientCallback(kind, argument);
        }
    }

    void FireGameFrame(bool simulating) const
    {
        if (frame_sink != nullptr)
        {
            frame_sink->OnHostGameFrame(simulating);
        }
    }
};

class FakeHostCallbackPort final : public binding::IHostCallbackPort
{
public:
    explicit FakeHostCallbackPort(std::shared_ptr<FakeHostPortState> state = std::make_shared<FakeHostPortState>())
        : state_(std::move(state))
    {
    }

    [[nodiscard]] std::shared_ptr<FakeHostPortState> state() const noexcept { return state_; }

    [[nodiscard]] IngressStatus Status() const override
    {
        if (state_->throw_on_status)
        {
            throw std::runtime_error("fake host port Status threw");
        }
        return state_->status;
    }

    [[nodiscard]] Result<void> RegisterClientListener(
        binding::IHostCallbackSink* sink STRICT_LIFETIME_CAPTURE_BY_THIS) override
    {
        ++state_->register_client_calls;
        if (state_->throw_on_register_client)
        {
            if (state_->partial_on_register_throw)
            {
                state_->client_sink = sink;
            }
            throw std::runtime_error("fake host port: register client listener threw");
        }
        if (state_->register_client_failures_remaining > 0)
        {
            --state_->register_client_failures_remaining;
            return Fail(ErrorKind::Io, "fake host port: register client listener failed");
        }
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "fake host port: null client listener sink");
        }
        if (state_->client_sink != nullptr)
        {
            return Fail(ErrorKind::Conflict, "fake host port: client listener sink already registered");
        }
        state_->client_sink = sink;
        return {};
    }

    [[nodiscard]] Result<void> UnregisterClientListener(binding::IHostCallbackSink* sink
                                                            STRICT_NOESCAPE) override
    {
        ++state_->unregister_client_calls;
        if (state_->throw_on_unregister_client)
        {
            throw std::runtime_error("fake host port: unregister client listener threw");
        }
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "fake host port: null client listener sink");
        }
        if (state_->client_sink != sink)
        {
            return {};
        }
        if (state_->unregister_client_failures_remaining > 0)
        {
            --state_->unregister_client_failures_remaining;
            return Fail(ErrorKind::Io, "fake host port: unregister client listener failed");
        }
        state_->client_sink = nullptr;
        return {};
    }

    [[nodiscard]] Result<void> RegisterGameFrameHook(
        binding::IHostCallbackSink* sink STRICT_LIFETIME_CAPTURE_BY_THIS) override
    {
        ++state_->register_frame_calls;
        if (state_->throw_on_register_frame)
        {
            if (state_->partial_on_register_throw)
            {
                state_->frame_sink = sink;
            }
            throw std::runtime_error("fake host port: register game-frame hook threw");
        }
        if (state_->register_frame_failures_remaining > 0)
        {
            --state_->register_frame_failures_remaining;
            return Fail(ErrorKind::Io, "fake host port: register game-frame hook failed");
        }
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "fake host port: null game-frame sink");
        }
        if (state_->frame_sink != nullptr)
        {
            return Fail(ErrorKind::Conflict, "fake host port: game-frame sink already registered");
        }
        state_->frame_sink = sink;
        return {};
    }

    [[nodiscard]] Result<void> UnregisterGameFrameHook(binding::IHostCallbackSink* sink
                                                           STRICT_NOESCAPE) override
    {
        ++state_->unregister_frame_calls;
        if (state_->throw_on_unregister_frame)
        {
            throw std::runtime_error("fake host port: unregister game-frame hook threw");
        }
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "fake host port: null game-frame sink");
        }
        if (state_->frame_sink != sink)
        {
            return {};
        }
        if (state_->unregister_frame_failures_remaining > 0)
        {
            --state_->unregister_frame_failures_remaining;
            return Fail(ErrorKind::Io, "fake host port: unregister game-frame hook failed");
        }
        state_->frame_sink = nullptr;
        return {};
    }

private:
    std::shared_ptr<FakeHostPortState> state_;
};

struct RecordingSinkState
{
    std::vector<IngressEvent> emitted;
    std::vector<IngressEvent> posted;
    std::size_t post_limit = std::numeric_limits<std::size_t>::max();
    bool fail_emit = false;
    bool fail_post = false;
    bool throw_on_emit = false;
    bool throw_on_post = false;
};

class RecordingEventSink final : public ingress_detail::IIngressEventSink
{
public:
    explicit RecordingEventSink(std::shared_ptr<RecordingSinkState> state = std::make_shared<RecordingSinkState>())
        : state_(std::move(state))
    {
    }

    [[nodiscard]] std::shared_ptr<RecordingSinkState> state() const noexcept { return state_; }

    [[nodiscard]] Result<IngressVerdict> Emit(const IngressEvent& event) override
    {
        if (state_->throw_on_emit)
        {
            throw std::runtime_error("recording sink Emit threw");
        }
        if (state_->fail_emit)
        {
            return Fail(ErrorKind::Io, "recording sink Emit failed");
        }
        state_->emitted.push_back(event);
        return IngressVerdict{};
    }

    [[nodiscard]] Result<void> Post(const IngressEvent& event) override
    {
        if (state_->throw_on_post)
        {
            throw std::runtime_error("recording sink Post threw");
        }
        if (state_->fail_post)
        {
            return Fail(ErrorKind::Io, "recording sink Post failed");
        }
        if (state_->posted.size() >= state_->post_limit)
        {
            return Fail(ErrorKind::Conflict, "recording sink Post queue full");
        }
        state_->posted.push_back(event);
        return {};
    }

private:
    std::shared_ptr<RecordingSinkState> state_;
};

} // namespace template_ext::test
