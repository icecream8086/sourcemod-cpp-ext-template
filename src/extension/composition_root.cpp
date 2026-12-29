#include "composition_root.h"

#include "template_ext/ignore_exception.h"

#if defined(TEMPLATE_EXT_ENGINE_BINDING)
#include "binding/ingress/host_callback_provider.h"
#include "sourcemod_engine_binding.h"

#include <memory>
#include <utility>
#endif

#if defined(TEMPLATE_EXT_HAS_ASYNC_LOG)
#include "template_ext/async_log.h"
#endif

namespace template_ext::extension
{

Runtime::Runtime() : event_sink(std::make_unique<NullEventSink>()) {}

Runtime::~Runtime()
{
    Shutdown();
}

Runtime::Runtime(Runtime &&other) noexcept
    : features(other.features),
      distance(other.distance),
      using_avx2(other.using_avx2),
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
      engine(std::move(other.engine)),
      ingress(std::move(other.ingress)),
#endif
      event_sink(std::move(other.event_sink)),
      log_error(std::move(other.log_error))
{
}

Runtime &Runtime::operator=(Runtime &&other) noexcept
{
    if (this == &other)
        return *this;
    Shutdown();
    features = other.features;
    distance = other.distance;
    using_avx2 = other.using_avx2;
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    engine = std::move(other.engine);
    ingress = std::move(other.ingress);
#endif
    event_sink = std::move(other.event_sink);
    log_error = std::move(other.log_error);
    return *this;
}

void Runtime::Shutdown() noexcept
{
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    // Reverse assembly order: ingress (disarms leases, uninstalls providers
    // and unregisters host callbacks) before the engine binding (unwatches
    // listeners). Downstream services that own a WorkerPool must shut it down
    // before calling Runtime::Shutdown() so worker diagnostics can still use
    // the sink.
    ingress.reset();
    engine.reset();
#endif
    // Sink last: AsyncLog::Stop drains its queue and joins the log worker.
    event_sink.reset();
}

Runtime MakeRuntime(RuntimeOptions options)
{
    Runtime runtime;
    runtime.features = DetectCpuFeatures();
    runtime.distance = SelectDistanceBatchFn(runtime.features, options.force_scalar);
    runtime.using_avx2 = runtime.distance == &DistanceBatchAVX2;

#if defined(TEMPLATE_EXT_HAS_ASYNC_LOG)
    if (options.log_path.has_value())
    {
        try
        {
            auto logger = std::make_unique<AsyncLog>();
            Result<void> started =
                logger->Start(AsyncLogConfig{*options.log_path});
            if (started.has_value())
                runtime.event_sink = std::move(logger);
            else
                runtime.log_error = started.error();
        }
        catch (...)
        {
            // Allocation failures while creating the logger must not escape
            // into SDK_OnLoad; fall back to the NullEventSink with a reason.
            IgnoreCaughtException();
            try
            {
                runtime.log_error =
                    Error{ErrorKind::Internal, "async log initialization failed"};
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
        }
    }
#else
    if (options.log_path.has_value())
    {
        // The caller asked for file logging but this build has no AsyncLog.
        // Do not silently pretend success: record why the Null sink is used.
        try
        {
            runtime.log_error =
                Error{ErrorKind::Other, "async log support is not compiled in"};
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }
#endif

#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    try
    {
        runtime.engine = binding::SourceModEngineBinding::Create();
    }
    catch (...)
    {
        // Allocation failure while building the engine binding must not cross
        // the SDK boundary. Leave engine null; load diagnostics report the
        // unavailable/fail-closed binding status below.
        IgnoreCaughtException();
        runtime.engine.reset();
    }

    // Zero-hook EngineIngress wiring: the SourceMod public-callback port feeds
    // the real HostCallbackProvider, which the IngressRuntime owns and routes
    // through the private provider seam. Bind the main-thread safe point before
    // Status()/Install() can observe the provider; without it the provider
    // fails closed. A null/unavailable port (playerhelpers or g_pSM missing)
    // is reported by Status() and rejects Install, never silently degraded.
    // SafetyHookProvider is a separate optional target and is deliberately not
    // linked into the extension's default zero-hook path.
    try
    {
        auto provider = std::make_unique<binding::HostCallbackProvider>(
            binding::MakeSourceModHostCallbackPort());
        binding::HostCallbackProvider *const provider_ref = provider.get();

        ingress_detail::IngressRuntimeDependencies deps;
        deps.config.queue_capacity = 64;
        deps.providers.push_back(std::move(provider));
        std::unique_ptr<IngressRuntime> ingress =
            ingress_detail::MakeIngressRuntime(std::move(deps));

        // The runtime owns the provider and does not move; the pointer stays
        // valid when the runtime's unique_ptr is moved into Runtime below.
        provider_ref->BindSafePoint(*ingress);
        runtime.ingress = std::move(ingress);
    }
    catch (...)
    {
        // Allocation failure while assembling ingress must not cross the SDK
        // boundary. Leave ingress null (fail-closed, nothing registered); the
        // extension reports the unavailable status on load.
        IgnoreCaughtException();
        runtime.ingress.reset();
    }
#endif
    return runtime;
}

} // namespace template_ext::extension
