#ifndef VECTOR_PACKAGES_HPP
#define VECTOR_PACKAGES_HPP

#include <filesystem>

namespace vmod {

std::filesystem::path install_package(const std::filesystem::path& archive,
                                      const std::filesystem::path& mods);
void pack_project(const std::filesystem::path& project, const std::filesystem::path& dll,
                  const std::filesystem::path& destination);

}

#endif