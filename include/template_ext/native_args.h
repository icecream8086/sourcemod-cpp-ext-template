#pragma once

#include <sp_vm_api.h>

namespace template_ext
{

// Native char[] arguments are SourcePawn local addresses, not physical
// pointers. Directly casting params[N] to char* can SIGSEGV inside libc;
// always translate with LocalToPhysAddr.
[[nodiscard]] inline char *NativeString(IPluginContext *context, cell_t local)
{
    cell_t *address = nullptr;
    if (context == nullptr ||
        context->LocalToPhysAddr(local, &address) != SP_ERROR_NONE ||
        address == nullptr)
        return nullptr;
    return reinterpret_cast<char *>(address);
}

} // namespace template_ext
