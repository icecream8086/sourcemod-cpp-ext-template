#include "template_ext/protocol.h"

namespace template_ext
{

// Anchor so the header-only protocol template still exposes a concrete static
// library target for link-order and dependency-boundary checks.
void protocol_target_anchor() noexcept {}

} // namespace template_ext
