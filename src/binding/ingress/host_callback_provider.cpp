#include "host_callback_provider.h"

#include "template_ext/ignore_exception.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace template_ext::binding
{
namespace
{

// The single source of truth for what the zero-hook provider advertises.
constexpr std::array<IngressCapability, 5> kHostCallbackCapabilities{
    IngressCapability{event_kinds::ClientConnected, IngressMode::Observe, false},
    IngressCapability{event_kinds::ClientPutInServer, IngressMode::Observe, false},
    IngressCapability{event_kinds::ClientDisconnected, IngressMode::Observe, false},
    IngressCapability{event_kinds::ServerActivated, IngressMode::Observe, false},
    IngressCapability{event_kinds::GameFrame, IngressMode::Observe, true},
};

[[nodiscard]] constexpr bool IsClientKind(EventKind kind) noexcept
{
    return kind == event_kinds::ClientConnected || kind == event_kinds::ClientPutInServer ||
           kind == event_kinds::ClientDisconnected || kind == event_kinds::ServerActivated;
}

[[nodiscard]] constexpr bool IsSupportedCapability(const IngressCapability& candidate) noexcept
{
    for (const IngressCapability& supported : kHostCallbackCapabilities)
    {
        if (supported == candidate)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool HasInstalledCapability(const std::vector<IngressCapability>& capabilities,
                                          EventKind kind, IngressMode mode,
                                          bool synchronous) noexcept
{
    for (const IngressCapability& capability : capabilities)
    {
        if (capability.event_kind == kind && capability.mode == mode &&
            capability.synchronous == synchronous)
        {
            return true;
        }
    }
    return false;
}

class CallbackDepthGuard
{
public:
    explicit CallbackDepthGuard(int& depth) noexcept : depth_(depth) { ++depth_; }
    ~CallbackDepthGuard() noexcept { --depth_; }
    CallbackDepthGuard(const CallbackDepthGuard&) = delete;
    CallbackDepthGuard& operator=(const CallbackDepthGuard&) = delete;

private:
    int& depth_;
};

} // namespace

std::span<const IngressCapability> HostCallbackCapabilities() noexcept
{
    return std::span<const IngressCapability>(kHostCallbackCapabilities);
}

// ---------------------------------------------------------------------------
// HostSafePointDriver
// ---------------------------------------------------------------------------

void HostSafePointDriver::Bind(EngineIngress* ingress, std::size_t max_events) noexcept
{
    ingress_ = ingress;
    max_events_ = max_events;
}

Result<IngressDispatchReport> HostSafePointDriver::Run()
{
    if (ingress_ == nullptr)
    {
        return Fail(ErrorKind::Permission, "host safe-point drain is not bound to a runtime");
    }
    return ingress_->DrainSafePoint(max_events_);
}

// ---------------------------------------------------------------------------
// HostCallbackProvider
// ---------------------------------------------------------------------------

HostCallbackProvider::HostCallbackProvider(std::unique_ptr<IHostCallbackPort> port) noexcept
    : port_(std::move(port))
{
}

HostCallbackProvider::~HostCallbackProvider()
{
    // Never call the sink from here. The runtime normally uninstalls before
    // destroying providers; if a torn-down record still holds registrations,
    // make a best-effort idempotent removal so the host cannot keep calling a
    // dangling sink.
    if (record_.has_value() && port_)
    {
        record_->delivering = false;
        record_->published = false;
        (void)RollbackRegistrations(*record_);
    }
    record_.reset();
    port_.reset();
}

bool HostCallbackProvider::Installed() const noexcept
{
    return record_.has_value() && record_->published && record_->delivering;
}

bool HostCallbackProvider::PortUsable() const noexcept
{
    if (!port_)
    {
        return false;
    }
    try
    {
        const IngressStatus port_status = port_->Status();
        return port_status.verified && port_status.available;
    }
    catch (...)
    {
        IgnoreCaughtException();
        return false;
    }
}

IngressStatus HostCallbackProvider::Status() const
{
    if (!port_)
    {
        IngressStatus unavailable;
        unavailable.detail = "host callback port is null";
        return unavailable;
    }
    try
    {
        const IngressStatus port_status = port_->Status();
        if (!port_status.verified || !port_status.available)
        {
            IngressStatus unavailable;
            unavailable.detail = "host callback port unavailable";
            if (!port_status.detail.empty())
            {
                unavailable.detail += ": " + port_status.detail;
            }
            return unavailable;
        }
        if (!safe_point_.Bound())
        {
            IngressStatus unbound;
            unbound.detail = "host callback provider: safe-point drain is not bound";
            return unbound;
        }
        IngressStatus ready;
        ready.verified = true;
        ready.available = true;
        ready.detail = "host callback provider ready";
        if (!port_status.detail.empty())
        {
            ready.detail += ": " + port_status.detail;
        }
        return ready;
    }
    catch (...)
    {
        IgnoreCaughtException();
        return IngressStatus{false, false, "host callback port Status threw"};
    }
}

std::vector<IngressCapability> HostCallbackProvider::Capabilities() const
{
    if (!PortUsable() || !safe_point_.Bound())
    {
        return {};
    }
    return std::vector<IngressCapability>(kHostCallbackCapabilities.begin(),
                                          kHostCallbackCapabilities.end());
}

std::optional<Error> HostCallbackProvider::RollbackRegistrations(InstallRecord& record) noexcept
{
    std::optional<Error> first_error;
    // Stop the frame tick first, then the client listener. Both are attempted
    // even when the first fails so a single retry can finish what is left.
    if (record.frame_registered && port_)
    {
        try
        {
            const Result<void> result = port_->UnregisterGameFrameHook(this);
            if (result)
            {
                record.frame_registered = false;
            }
            else if (!first_error.has_value())
            {
                first_error = result.error();
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
            if (!first_error.has_value())
            {
                first_error = Error{ErrorKind::Internal,
                                     "host callback provider: game-frame hook unregistration threw"};
            }
        }
    }
    if (record.client_registered && port_)
    {
        try
        {
            const Result<void> result = port_->UnregisterClientListener(this);
            if (result)
            {
                record.client_registered = false;
            }
            else if (!first_error.has_value())
            {
                first_error = result.error();
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
            if (!first_error.has_value())
            {
                first_error = Error{ErrorKind::Internal,
                                     "host callback provider: client listener unregistration threw"};
            }
        }
    }
    return first_error;
}

Result<void> HostCallbackProvider::Install(const ingress_detail::IngressProviderInstallRequest& request)
{
    if (callback_depth_ > 0)
    {
        return Fail(ErrorKind::Conflict, "host callback provider: Install from inside a callback rejected");
    }
    if (!port_)
    {
        return Fail(ErrorKind::Permission, "host callback provider: port is null");
    }
    if (request.hook_point.value() == 0)
    {
        return Fail(ErrorKind::InvalidArgument, "host callback provider: invalid hook point");
    }
    if (request.token.point.value() == 0 || request.token.session.value() == 0 ||
        request.token.install.value() == 0)
    {
        return Fail(ErrorKind::InvalidArgument, "host callback provider: invalid hook token");
    }
    if (!(request.token.point == request.hook_point))
    {
        return Fail(ErrorKind::InvalidArgument, "host callback provider: token does not belong to hook point");
    }
    if (request.sink == nullptr)
    {
        return Fail(ErrorKind::InvalidArgument, "host callback provider: install requires an event sink");
    }
    if (request.capabilities.empty())
    {
        return Fail(ErrorKind::InvalidArgument, "host callback provider: install requires at least one capability");
    }
    if (record_.has_value())
    {
        return Fail(ErrorKind::Conflict,
                    "host callback provider: an install or pending teardown already exists");
    }
    if (!PortUsable())
    {
        return Fail(ErrorKind::Permission, "host callback provider: host callback port is unavailable");
    }
    if (!safe_point_.Bound())
    {
        return Fail(ErrorKind::Permission,
                    "host callback provider: safe-point drain is not bound; call BindSafePoint before Install");
    }

    InstallRecord candidate{request.token, request.hook_point};
    candidate.sink = request.sink;
    candidate.capabilities.assign(request.capabilities.begin(), request.capabilities.end());

    for (const IngressCapability& capability : candidate.capabilities)
    {
        const bool well_formed =
            capability.event_kind.value() != 0 &&
            (capability.mode == IngressMode::Observe || capability.mode == IngressMode::Intercept) &&
            !(capability.mode == IngressMode::Intercept && !capability.synchronous);
        if (!well_formed)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "host callback provider: malformed requested capability");
        }
        if (!IsSupportedCapability(capability))
        {
            return Fail(ErrorKind::Permission,
                        "host callback provider: requested capability (kind=" +
                            std::to_string(capability.event_kind.value()) +
                            ") is not supported by the zero-hook host provider");
        }
    }
    std::sort(candidate.capabilities.begin(), candidate.capabilities.end());
    candidate.capabilities.erase(
        std::unique(candidate.capabilities.begin(), candidate.capabilities.end()),
        candidate.capabilities.end());

    bool needs_client_listener = false;
    for (const IngressCapability& capability : candidate.capabilities)
    {
        if (IsClientKind(capability.event_kind))
        {
            needs_client_listener = true;
            break;
        }
    }
    // The game-frame hook is always registered: it emits the synchronous
    // GameFrame observation when requested and is the main-thread safe point
    // that drains deferred Observe events queued by client callbacks.

    if (needs_client_listener)
    {
        // Optimistically record that the port may hold the registration; a
        // returned Error means it retains nothing, an exception is ambiguous.
        candidate.client_registered = true;
        bool registered = false;
        bool threw = false;
        Error error{ErrorKind::Internal, "host callback provider: client listener registration failed"};
        try
        {
            const Result<void> result = port_->RegisterClientListener(this);
            if (result)
            {
                registered = true;
            }
            else
            {
                error = result.error();
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
            threw = true;
            error = Error{ErrorKind::Internal, "host callback provider: client listener registration threw"};
        }
        if (!registered)
        {
            if (threw)
            {
                // The port may have retained partial state. Keep a
                // non-published record so the runtime's defensive
                // Uninstall(token) retries idempotent cleanup.
                record_ = std::move(candidate);
            }
            else
            {
                candidate.client_registered = false;
            }
            return Fail(error.kind, error.message);
        }
    }

    candidate.frame_registered = true;
    {
        bool registered = false;
        bool threw = false;
        Error error{ErrorKind::Internal, "host callback provider: game-frame hook registration failed"};
        try
        {
            const Result<void> result = port_->RegisterGameFrameHook(this);
            if (result)
            {
                registered = true;
            }
            else
            {
                error = result.error();
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
            threw = true;
            error = Error{ErrorKind::Internal, "host callback provider: game-frame hook registration threw"};
        }
        if (!registered)
        {
            if (!threw)
            {
                candidate.frame_registered = false;
            }
            const std::optional<Error> rollback_error = RollbackRegistrations(candidate);
            if (rollback_error.has_value())
            {
                record_ = std::move(candidate);
                return Fail(ErrorKind::Internal,
                            "host callback provider: game-frame hook registration failed (" +
                                error.message + "); rollback failed (" + rollback_error->message + ")");
            }
            return Fail(error.kind, error.message);
        }
    }

    candidate.published = true;
    candidate.delivering = true;
    record_ = std::move(candidate);
    return {};
}

Result<void> HostCallbackProvider::Uninstall(const ingress_detail::IngressProviderUninstallRequest& request)
{
    if (callback_depth_ > 0)
    {
        return Fail(ErrorKind::Conflict, "host callback provider: Uninstall from inside a callback rejected");
    }
    if (!record_.has_value())
    {
        return {};
    }
    if (!(request.token == record_->token) || !(request.hook_point == record_->point))
    {
        // Stale, old, or unknown token: idempotent no-op, never touches the
        // current install.
        return {};
    }
    // Stop delivery before asking the host to unregister anything.
    record_->delivering = false;
    record_->published = false;

    const std::optional<Error> first_error = RollbackRegistrations(*record_);
    if (first_error.has_value())
    {
        return Fail(first_error->kind, first_error->message);
    }
    record_.reset();
    return {};
}

void HostCallbackProvider::OnHostClientCallback(EventKind kind, int client_or_max_clients) noexcept
{
    try
    {
        const CallbackDepthGuard guard(callback_depth_);
        if (!record_.has_value() || !record_->published || !record_->delivering)
        {
            return;
        }
        InstallRecord& record = *record_;
        if (!IsClientKind(kind) ||
            !HasInstalledCapability(record.capabilities, kind, IngressMode::Observe, false) ||
            record.sink == nullptr)
        {
            return;
        }
        IngressEvent event{record.token, kind, IngressMode::Observe};
        event.source = host_callback_sources::ClientListener;
        event.arg_count = 1;
        event.args[0] = static_cast<std::uint64_t>(static_cast<std::int64_t>(client_or_max_clients));
        event.sequence = ++next_sequence_;
        // Deferred Observe delivery: failures (queue full, stale token, ...)
        // are intentionally dropped and never escape into the host callback.
        const Result<void> posted = record.sink->Post(event);
        (void)posted;
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}

void HostCallbackProvider::OnHostGameFrame(bool simulating) noexcept
{
    try
    {
        const CallbackDepthGuard guard(callback_depth_);
        if (!record_.has_value() || !record_->published || !record_->delivering)
        {
            return;
        }
        InstallRecord& record = *record_;
        // Main-thread safe point: dispatch deferred Observe events first, then
        // deliver this tick's inline GameFrame observation. Drain failures are
        // dropped at the host callback boundary (the runtime remains the
        // authority on token/capability validation).
        const Result<IngressDispatchReport> drained = safe_point_.Run();
        (void)drained;
        if (!HasInstalledCapability(record.capabilities, event_kinds::GameFrame,
                                    IngressMode::Observe, true) ||
            record.sink == nullptr)
        {
            return;
        }
        IngressEvent event{record.token, event_kinds::GameFrame, IngressMode::Observe};
        event.source = host_callback_sources::GameFrameHook;
        event.arg_count = 1;
        event.args[0] = simulating ? 1U : 0U;
        event.sequence = ++next_sequence_;
        // Synchronous Observe delivery. Errors are ignored: Observe has no
        // verdict and must never throw into the host frame loop.
        const Result<IngressVerdict> emitted = record.sink->Emit(event);
        (void)emitted;
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}

} // namespace template_ext::binding
