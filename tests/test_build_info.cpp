#include "build_info.h" // private src/binding/ helper, test-only direct access

#include <cstdio>
#include <string_view>

int main()
{
    const auto first = template_ext::build_info::FindModule("");
    if (!first || first->path[0] == '\0' || first->base == 0)
    {
        std::fprintf(stderr, "FindModule did not return a loaded module\n");
        return 1;
    }
    if (first->HasBuildId() &&
        std::string_view(first->build_id.data()).size() != 40)
    {
        std::fprintf(stderr, "build id is not 40 hex chars\n");
        return 1;
    }

    if (!template_ext::build_info::BuildIdMatches(
            *first, "ffffffffffffffffffffffffffffffffffffffff"))
    {
        // Expected: a fake id never matches a real one.
    }
    else
    {
        std::fprintf(stderr, "fake build id unexpectedly matched\n");
        return 1;
    }

    std::puts("build_info passed");
    return 0;
}
