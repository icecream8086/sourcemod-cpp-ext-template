#pragma once

#include <string>

namespace template_ext::interaction
{

// Pure display value produced by an Application and read by a Controller/View.
// It deliberately contains only value data (bool/string): no pointers,
// callbacks, engine handles or kernel types may appear here. The View
// (src/extension or a downstream adapter) owns all Pawn/console formatting.
struct StatusViewModel
{
    bool ready = false;
    std::string summary;
};

} // namespace template_ext::interaction
