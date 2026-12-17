#ifndef VECTOR_GAME_BUILD_HPP
#define VECTOR_GAME_BUILD_HPP

#include <filesystem>
#include <string>

namespace vector_platform {

struct GameInstallation {
    std::filesystem::path executable;
    std::filesystem::path image;
};

[[nodiscard]] GameInstallation verify_game(const std::filesystem::path& executable);
[[nodiscard]] std::string installation_key(const std::filesystem::path& image);

}

#endif