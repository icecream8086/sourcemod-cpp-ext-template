#pragma once

#include <filesystem>
#include <utility>

namespace template_ext
{

// BuildPath(Path_Game, ...) may include a trailing separator. Drop it before
// using parent_path(); otherwise "/game/left4dead2/" -> parent_path() stays
// "/game/left4dead2" instead of "/game".
[[nodiscard]] inline std::filesystem::path StripTrailingSeparators(
    std::filesystem::path path)
{
    while (!path.empty() && path != path.root_path() && path.filename().empty())
        path = path.parent_path();
    return path;
}

// V社 game root = parent of the game/mod directory (where srcds is launched).
[[nodiscard]] inline std::filesystem::path GameRootFromGameDir(
    std::filesystem::path game_dir)
{
    return StripTrailingSeparators(std::move(game_dir)).parent_path();
}

} // namespace template_ext
