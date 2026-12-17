#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <vmod/catalog.hpp>
#include <vmod/modules.hpp>

#include <algorithm>
#include <set>
#include <stdexcept>

namespace vmod {
namespace {

using PackageIds = std::set<std::string, std::less<>>;

bool dependencies_ready(std::string_view id, const std::map<std::string, std::string>& dependencies,
                        const PackageIds& available, const PackageDiagnostic& report) {
    const auto missing = std::ranges::find_if(dependencies, [&](const auto& dependency) {
        return !available.contains(dependency.first);
    });
    if (missing == dependencies.end()) return true;
    report(id, "resolve_dependencies", "Dependency unavailable: " + missing->first);
    return false;
}

}

std::vector<PreparedMod> prepare_packages(const std::filesystem::path& data, std::wstring_view name,
                                          const PackageDiagnostic& report, const std::filesystem::path& mods_directory) {
    const auto profile = profile_directory(data, name);
    if (std::filesystem::exists(profile) && !std::filesystem::is_directory(profile)) {
        throw std::runtime_error("Profile path must be a directory");
    }
    const auto directory = mods_directory.empty() ? data / "mods" : mods_directory;
    auto mods = load_order(installed_mods(directory, profile, report), report);
    std::vector<PreparedMod> packages;
    PackageIds prepared;
    for (auto& mod : mods) {
        const auto& id = mod.manifest.id;
        if (!dependencies_ready(id, mod.manifest.requires_mods, prepared, report)) continue;

        ModConfig configuration;
        try {
            configuration = load_config(mod, profile, report);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& error) {
            report(id, "read_settings", error.what());
            continue;
        }
        const auto handle = LoadLibraryExW((mod.root / mod.manifest.entry).c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!handle) {
            const auto error = GetLastError();
            report(id, "load_dll", "Windows error " + std::to_string(error));
            continue;
        }

        const auto start = reinterpret_cast<vmod_start_fn>(GetProcAddress(handle, "vmod_start"));
        const auto stop = reinterpret_cast<vmod_stop_fn>(GetProcAddress(handle, "vmod_stop"));
        if (!start) {
            report(id, "load_dll", "Missing vmod_start export");
            continue;
        }
        prepared.insert(id);
        auto dependencies = std::move(mod.manifest.requires_mods);
        configuration.save_settings = [mod = std::move(mod), profile](std::string_view json) {
            return set_preferences(mod, profile, parse_json(json));
        };
        packages.push_back({std::move(configuration), start, stop, std::move(dependencies)});
    }
    return packages;
}

void start_packages(Runtime& runtime, std::vector<PreparedMod> packages, const PackageDiagnostic& report) {
    PackageIds started;
    for (auto& mod : packages) {
        const auto id = mod.configuration.id;
        if (!dependencies_ready(id, mod.dependencies, started, report)) continue;
        vmod_status status;
        try {
            status = runtime.start(std::move(mod.configuration), mod.start, mod.stop);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& error) {
            report(id, "start_package", error.what());
            continue;
        }
        if (status == VMOD_OK) started.insert(id);
        else report(id, "start_package", "vmod_start returned status " + std::to_string(status));
    }
}

}