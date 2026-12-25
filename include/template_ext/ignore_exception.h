#pragma once

namespace template_ext
{

// Explicit marker for exception boundaries at SDK/engine callbacks and worker
// thread boundaries. Using a named call instead of an empty catch documents
// intent and satisfies clang-tidy's bugprone-empty-catch; the handler has
// already recorded the failure where recording is possible.
inline void IgnoreCaughtException() noexcept {}

} // namespace template_ext
