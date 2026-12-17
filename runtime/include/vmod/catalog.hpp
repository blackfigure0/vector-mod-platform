#ifndef VMOD_CATALOG_HPP
#define VMOD_CATALOG_HPP

#include <vmod/runtime.hpp>

#include <array>
#include <filesystem>
#include <map>
#include <string>

#include <json.hpp>

namespace vmod {

using Json = nlohmann::json;
constexpr size_t max_manifest = 256 * 1024;
constexpr size_t max_mods = 64;

struct Manifest {
    std::string id;
    std::string name;
    std::array<int, 3> version;
    std::filesystem::path entry;
    std::filesystem::path resources;
    std::map<std::string, std::string> requires_mods;
    Json settings;
};

struct InstalledMod {
    Manifest manifest;
    std::filesystem::path root;
};

std::string identifier(std::string_view id);
std::filesystem::path relative_path(std::string_view path);
Manifest parse_manifest(const Json& manifest);
Json read_json(const std::filesystem::path& path);
Json parse_json(std::string_view text);
void write_json(const std::filesystem::path& path, const Json& document);
std::vector<InstalledMod> load_order(std::vector<InstalledMod> mods, const PackageDiagnostic& report = {});
InstalledMod installed_mod(const std::filesystem::path& directory, std::string_view id);
std::vector<InstalledMod> installed_mods(const std::filesystem::path& directory,
                                         const std::filesystem::path& profile = {}, const PackageDiagnostic& report = {});
std::filesystem::path profile_directory(const std::filesystem::path& data, std::wstring_view profile);
ModConfig load_config(const InstalledMod& mod, const std::filesystem::path& profile, const PackageDiagnostic& report = {});
Settings set_preferences(const InstalledMod& mod, const std::filesystem::path& profile, const Json& updates);
void set_preference(const InstalledMod& mod, const std::filesystem::path& profile,
                    std::string_view key, const Json& value);
std::vector<uint8_t> read_file(const std::filesystem::path& source, size_t limit);
void require_x86_dll(const std::filesystem::path& path);
constexpr size_t max_dll = 32 * 1024 * 1024;
constexpr size_t max_package = 128 * 1024 * 1024;

}

#endif