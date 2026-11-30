#include "template_ext/sourcemod_paths.h"

#include <iostream>

int main()
{
    namespace fs = std::filesystem;
    using template_ext::GameRootFromGameDir;
    using template_ext::StripTrailingSeparators;

    if (StripTrailingSeparators("/home/container/left4dead2/") !=
        fs::path("/home/container/left4dead2"))
        return 1;
    if (StripTrailingSeparators("/") != fs::path("/"))
        return 1;
    if (GameRootFromGameDir("/home/container/left4dead2/") !=
        fs::path("/home/container"))
        return 1;
    if (GameRootFromGameDir("/home/container/left4dead2") !=
        fs::path("/home/container"))
        return 1;

    std::cout << "path tests passed\n";
    return 0;
}
