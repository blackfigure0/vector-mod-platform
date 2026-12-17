#ifndef VECTOR_LAUNCHER_GAME_SESSION_HPP
#define VECTOR_LAUNCHER_GAME_SESSION_HPP

#include <filesystem>
#include <optional>
#include <string_view>

namespace vector_platform {

int run_game(const std::filesystem::path& executable, const std::filesystem::path& adapter,
             const std::filesystem::path& data, std::wstring_view profile, bool probe, int expected_buttons,
             unsigned expected_points, std::optional<int> camera_view_percent, const std::filesystem::path& mods);

}

#endif