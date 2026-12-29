#include "binding/l4d2/l4d2_reference.h"

#include "binding/build_info.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace template_ext::binding::l4d2
{

Result<BuildId> NormalizeL4D2ExpectedBuildId(std::string_view expected_build_id)
{
    try
    {
        auto parsed = BuildId::Parse(expected_build_id);
        if (!parsed)
        {
            // Preserve the historical L4D2-specific messages: "l4d2 expected "
            // + BuildId::Parse's generic reason ("build id is required" /
            // "build id must be exactly 40 hexadecimal characters" /
            // "build id must not be a placeholder").
            if (parsed.error().kind == ErrorKind::InvalidArgument)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 expected " + parsed.error().message);
            }
            return Fail(parsed.error());
        }
        return parsed;
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 expected build id validation threw an exception");
    }
}

Result<void> VerifyL4D2ModuleBuildId(std::optional<BuildId> actual_build_id,
                                     const BuildId& expected_build_id)
{
    try
    {
        if (!actual_build_id.has_value())
        {
            return Fail(ErrorKind::Permission, "l4d2 server module has no build id");
        }
        if (!(*actual_build_id == expected_build_id))
        {
            return Fail(ErrorKind::Permission,
                        "l4d2 server module build id does not match the expected build id");
        }
        return {};
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 build id verification threw an exception");
    }
}

Result<L4D2ServerModule> SystemL4D2Environment::FindServerModule() const
{
    try
    {
        const auto module = build_info::FindModule("server_srv.so");
        if (!module)
        {
            return Fail(ErrorKind::NotFound, "l4d2 server module 'server_srv.so' is not loaded");
        }
        const std::string_view path(module->path.data());
        const std::size_t slash = path.find_last_of('/');
        const std::string_view basename =
            slash == std::string_view::npos ? path : path.substr(slash + 1u);
        if (basename != "server_srv.so")
        {
            return Fail(ErrorKind::NotFound, "l4d2 server module 'server_srv.so' is not loaded");
        }
        auto module_path = ModulePath::From(path);
        if (!module_path)
        {
            return Fail(module_path.error());
        }
        std::optional<BuildId> build_id;
        if (module->HasBuildId())
        {
            // build_info.h is unchanged: its char[41] is validated and converted
            // to the strong type here. A note whose hex is not a well-formed
            // 40-char BuildId (for example a shorter note) is malformed and
            // fails closed immediately.
            auto parsed = BuildId::Parse(std::string_view(module->build_id.data()));
            if (!parsed)
            {
                return Fail(ErrorKind::Permission,
                            "l4d2 server module build id is malformed");
            }
            build_id = *parsed;
        }
        return L4D2ServerModule{std::move(*module_path), module->base, build_id};
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 server module lookup threw an exception");
    }
}

Result<std::uintptr_t>
SystemL4D2Environment::ResolveServerSymbol(const L4D2ServerModule& module,
                                           std::string_view linux_symbol) const
{
    // ModulePath is non-empty by construction; keep the defensive raw check
    // for forged values.
    if (module.path.View().empty())
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 server module path is empty");
    }
    if (linux_symbol.empty())
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 server symbol name is empty");
    }
    try
    {
        auto file_build_id = ReadL4D2ElfBuildId(module.path);
        if (!file_build_id)
        {
            return Fail(file_build_id.error());
        }
        if (!module.build_id.has_value())
        {
            return Fail(ErrorKind::Permission, "l4d2 loaded server module has no valid build id");
        }
        if (!(*module.build_id == *file_build_id))
        {
            return Fail(ErrorKind::Permission,
                        "l4d2 server_srv.so on disk does not match the loaded module build id");
        }
        return ResolveL4D2ElfSymbol(module.path, module.load_bias, linux_symbol);
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 server symbol resolution threw an exception");
    }
}

Result<L4D2PreparedTakeDamage>
PrepareL4D2TakeDamageHook(const L4D2Gamedata& gamedata, const L4D2TakeDamageConfig& config,
                          const L4D2Environment& environment)
{
    if (!IsL4D2ReferencePlatformSupported())
    {
        return Fail(ErrorKind::Permission,
                    "l4d2 reference binding supports only Linux i386 (32-bit)");
    }
    // Defensive re-validation at the use boundary: config.expected_build_id is
    // already a typed BuildId, so this can only fail for a forged value.
    auto expected = NormalizeL4D2ExpectedBuildId(config.expected_build_id.Hex());
    if (!expected)
    {
        return Fail(expected.error());
    }
    if (gamedata.game != kL4D2ReferenceGame)
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 gamedata game must be 'left4dead2'");
    }
    const L4D2GamedataSignature* signature =
        FindL4D2Signature(gamedata, kL4D2TakeDamageSignatureName);
    if (signature == nullptr)
    {
        return Fail(ErrorKind::NotFound,
                    "l4d2 gamedata does not define signature 'CBaseEntity::TakeDamage'");
    }
    if (signature->library != kL4D2TakeDamageLibrary)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 take-damage signature must use library 'server'");
    }
    if (signature->linux_signature != kL4D2TakeDamageLinuxSignature)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 take-damage gamedata Linux signature does not match the reference symbol");
    }
    try
    {
        auto module = environment.FindServerModule();
        if (!module)
        {
            return Fail(module.error());
        }
        auto build_gate = VerifyL4D2ModuleBuildId(module->build_id, *expected);
        if (!build_gate)
        {
            return Fail(build_gate.error());
        }
        auto resolved = environment.ResolveServerSymbol(*module, kL4D2TakeDamageLinuxSymbol);
        if (!resolved)
        {
            return Fail(resolved.error());
        }
        const std::uintptr_t target = *resolved;
        if (target == 0u)
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 take-damage target address is null");
        }
        if (!IsReadableExecutableMemory(target))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 take-damage target is not readable executable memory");
        }
        const L4D2TakeDamageProvider::Config provider_config{
            kL4D2TakeDamageHookPoint, kL4D2TakeDamageEventKind,
            reinterpret_cast<TypedInlineVoidPtrPtrSignature>(target), config.source};
        auto provider = L4D2TakeDamageProvider::Create(provider_config);
        if (!provider)
        {
            return Fail(provider.error());
        }
        return L4D2PreparedTakeDamage{std::move(*provider), target, *expected};
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 reference target preparation threw an exception");
    }
}

Result<L4D2PreparedTakeDamage>
PrepareL4D2TakeDamageHookFromFile(const GamedataPath& gamedata_path,
                                  const L4D2TakeDamageConfig& config,
                                  const L4D2Environment& environment)
{
    auto gamedata = LoadL4D2GamedataFile(gamedata_path);
    if (!gamedata)
    {
        return Fail(gamedata.error());
    }
    return PrepareL4D2TakeDamageHook(*gamedata, config, environment);
}

std::unique_ptr<IngressRuntime> MakeL4D2TakeDamageRuntime(L4D2PreparedTakeDamage prepared,
                                                          IngressRuntimeConfig config)
{
    ingress_detail::IngressRuntimeDependencies dependencies;
    dependencies.config = config;
    if (prepared.provider != nullptr)
    {
        dependencies.providers.push_back(std::move(prepared.provider));
    }
    return ingress_detail::MakeIngressRuntime(std::move(dependencies));
}

IngressInstallRequest MakeL4D2TakeDamageInstallRequest(SessionGeneration session,
                                                        IngressHandler* handler) noexcept
{
    return IngressInstallRequest{
        kL4D2TakeDamageHookPoint, session,
        std::span<const IngressCapability>(&kL4D2TakeDamageCapability, 1u), handler};
}

} // namespace template_ext::binding::l4d2
