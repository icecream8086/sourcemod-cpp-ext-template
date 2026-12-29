#pragma once

// Cold-only status formatting helpers. Never included from public headers or
// from the hot tick path.

#include "template_ext/hot_view.h"
#include "template_ext/result.h"

namespace template_ext::hot_detail
{

[[nodiscard]] const char* HotStatusName(HotStatus status) noexcept;
[[nodiscard]] Error ToHotError(HotStatus status);

} // namespace template_ext::hot_detail
