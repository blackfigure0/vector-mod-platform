#ifndef VMOD_MODULES_HPP
#define VMOD_MODULES_HPP

#include <vmod/runtime.hpp>

namespace vmod {

struct PreparedMod {
    ModConfig configuration;
    vmod_start_fn start;
    vmod_stop_fn stop;
    std::map<std::string, std::string> dependencies;
};

std::vector<PreparedMod> prepare_packages(const std::filesystem::path& data, std::wstring_view profile,
                                          const PackageDiagnostic& report,
                                          const std::filesystem::path& mods_directory = {});
void start_packages(Runtime& runtime, std::vector<PreparedMod> packages, const PackageDiagnostic& report);

}

#endif