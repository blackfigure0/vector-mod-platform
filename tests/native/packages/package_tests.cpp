#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <vmod/catalog.hpp>
#include <vmod/modules.hpp>
#include "packages.hpp"

#include <array>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using vmod::Json;

void check(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

template<class Operation>
bool succeeds(Operation action) {
    try {
        action();
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

template<class Operation>
void rejects(Operation action, std::string_view message) {
    check(!succeeds(action), message);
}

struct TempDir {
    fs::path path = fs::canonical(fs::temp_directory_path()) / ("vector-catalog-test-" + std::to_string(GetCurrentProcessId()));
    TempDir() {
        check(fs::create_directory(path), "Temporary directory already exists");
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

Json manifest(std::string_view id = "example.hello") {
    auto json = vmod::parse_json(R"({
        "schema": 1, "id": "example.empty", "name": "Sample", "version": "0.1.0",
        "abi": 1, "sdk": ">=0.1.0 <0.2.0",
        "entry": {"windows-x86": "bin/mod.dll"}, "resources": "resources",
        "settings": {"show-button": {"type": "bool", "name": "Visibility", "default": true}}
    })");
    json["id"] = id;
    return json;
}

void validate_documents() {
    rejects([] { vmod::parse_json(R"({"name":"one","name":"two"})"); }, "Duplicate JSON key accepted");
    for (const auto path : {"../../other", "resources/CON.txt", "bin\\library.dll", "/bin/file", "file."}) {
        rejects([&] { vmod::relative_path(path); }, "Invalid package path accepted");
    }
    auto source = manifest();
    source["abi"] = 2;
    rejects([&] { vmod::parse_manifest(source); }, "Wrong ABI accepted");
    source = manifest();
    source["settings"]["show-button"]["default"] = 1;
    rejects([&] { vmod::parse_manifest(source); }, "Wrong preference type accepted");

    auto first = manifest("example.first");
    first["dependencies"]["example.second"] = ">=0.1.0 <0.2.0";
    auto second = manifest("example.second");
    auto order = vmod::load_order({{vmod::parse_manifest(first), {}}, {vmod::parse_manifest(second), {}}});
    check(order[0].manifest.id == "example.second", "Dependency loaded after its consumer");
    rejects([&] { vmod::load_order({{vmod::parse_manifest(first), {}}}); }, "Missing dependency accepted");
    second["dependencies"]["example.first"] = "*";
    rejects([&] { vmod::load_order({{vmod::parse_manifest(first), {}}, {vmod::parse_manifest(second), {}}}); },
            "Cyclic dependencies accepted");
}

void fake_dll(const fs::path& path, uint16_t machine) {
    std::array<uint8_t, 224> bytes{};
    const auto word = [&](size_t offset, uint16_t value) {
        bytes[offset] = static_cast<uint8_t>(value);
        bytes[offset + 1] = static_cast<uint8_t>(value >> 8);
    };
    word(0, 0x5A4D);
    word(60, 64);
    word(64, 0x4550);
    word(68, machine);
    word(70, 1);
    word(84, 96);
    word(86, 0x2002);
    word(88, 0x10B);
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

void pack_and_install() {
    const TempDir temp;
    const auto project = temp.path / "project";
    const auto binary = temp.path / "mod.dll";
    const auto archive = temp.path / "hello.vmod";
    const auto mods = temp.path / "data/mods";
    const auto profile = vmod::profile_directory(temp.path / "data", L"one");
    fs::create_directories(project / "resources");
    vmod::write_json(project / "mod.json", manifest());
    std::ofstream(project / "resources/greeting.txt") << "Hello";
    fake_dll(binary, 0x8664);
    rejects([&] { vmod::pack_project(project, binary, archive); }, "64-bit DLL packaged");
    fake_dll(binary, 0x14C);
    vmod::pack_project(project, binary, archive);
    const auto installed = vmod::install_package(archive, mods);
    check(fs::is_regular_file(installed / "resources/greeting.txt"), "Package resource not copied");
    rejects([&] { vmod::install_package(archive, mods); }, "Already installed mod replaced");
    const auto list = vmod::installed_mods(mods);
    check(list.size() == 1, "Installed package not discovered");
    check(vmod::load_config(list[0], profile).settings.at("show-button") == "true", "Default preference lost");
    vmod::set_preference(list[0], profile, "show-button", false);
    check(vmod::load_config(list[0], profile).settings.at("show-button") == "false", "Preference did not persist");
    const auto other = vmod::profile_directory(temp.path / "data", L"two");
    check(vmod::load_config(list[0], other).settings.at("show-button") == "true", "Preferences leaked across profiles");
    rejects([&] { vmod::set_preferences(list[0], profile, {{"show-button", true}, {"unknown", true}}); },
            "Accepted a setting absent from the manifest");
    check(vmod::load_config(list[0], profile).settings.at("show-button") == "false", "Invalid update was applied");
    const auto updated = vmod::set_preferences(list[0], profile, {{"show-button", true}});
    check(updated.at("show-button") == "true", "Batch update did not return the saved value");
}

void check_manifest_corpus(const fs::path& path) {
    const auto corpus = vmod::read_json(path);
    const TempDir temp;
    for (const auto& test : corpus.at("manifests")) {
        auto document = corpus.at("manifest");
        document.update(test.at("patch"));
        const auto name = test.at("name").get<std::string>();
        const auto accepted = succeeds([&] { vmod::parse_manifest(document); });
        check(accepted == test.at("catalog").get<bool>(), "Manifest parse: " + name);
        if (test.contains("installed")) {
            const auto id = document.at("id").get<std::string>();
            vmod::write_json(temp.path / id / "mod.json", document);
            const auto installed = succeeds([&] { vmod::installed_mod(temp.path, id); });
            check(installed == test.at("installed").get<bool>(), "Installed package: " + name);
        }
    }
    const vmod::InstalledMod mod{vmod::parse_manifest(corpus.at("manifest")), {}};
    const auto file = temp.path / (mod.manifest.id + ".json");
    for (const auto& test : corpus.at("preferences")) {
        const auto name = test.at("name").get<std::string>();
        const auto& values = test.at("values");
        vmod::write_json(file, values);
        check(vmod::load_config(mod, temp.path).settings.at("enabled") == test.at("resolved").get<std::string>(),
              "Preference read: " + name);
        const auto saved = succeeds([&] { vmod::set_preferences(mod, temp.path, values); });
        check(saved == test.at("save").get<bool>(), "Preference write: " + name);
        check(vmod::read_json(file) == values, "Preference was modified: " + name);
    }
    std::printf("Native catalog: %zu manifests, %zu preference cases passed\n",
                corpus.at("manifests").size(), corpus.at("preferences").size());
}

void check_package_session(const fs::path& data, const fs::path& directory = {}) {
    struct Diagnostic { std::string id, operation, reason; };
    std::vector<Diagnostic> diagnostics;
    const auto report = [&](std::string_view id, std::string_view operation, std::string_view reason) {
        diagnostics.push_back({std::string(id), std::string(operation), std::string(reason)});
    };
    vmod::Runtime runtime({});
    auto packages = vmod::prepare_packages(data, L"test", report, directory);
    vmod::start_packages(runtime, std::move(packages), report);
    std::vector<std::string> buttons;
    for (const auto& button : runtime.buttons()) buttons.push_back(button.label);
    check(buttons == std::vector<std::string>{"example.z-provider", "example.a-dependent", "example.obsolete"},
          "Startup lost an independent package, changed dependency order or left a failed registration");
    const auto reported = [&](std::string_view id, std::string_view operation, std::string_view reason) {
        const auto matching = std::ranges::count_if(diagnostics, [&](const Diagnostic& event) {
            return event.id == id && event.operation == operation && event.reason.find(reason) != std::string::npos;
        });
        check(matching == 1, "Missing or repeated diagnostic for " + std::string(id));
    };
    reported("example.bad-manifest", "inspect_package", "");
    reported("example.bad-bin", "inspect_package", "");
    reported("example.fake-x86", "load_dll", "Windows error");
    reported("example.no-start", "load_dll", "Missing vmod_start");
    reported("example.corrupt", "read_settings", "");
    reported("example.obsolete", "settings_default", "show-button");
    reported("example.b-depends-rejected", "resolve_dependencies", "example.reject-start");
    reported("example.reject-start", "start_package", "status 8");
    reported("example.depends-corrupt", "resolve_dependencies", "example.corrupt");
    reported("example.depends-disabled", "resolve_dependencies", "example.disabled");
    reported("example.depends-missing", "resolve_dependencies", "example.missing");
    reported("example.incompatible", "resolve_dependencies", "example.z-provider");
    reported("example.cycle-a", "resolve_dependencies", "example.cycle-b");
    reported("example.cycle-b", "resolve_dependencies", "Circular mod dependency");
    check(diagnostics.size() == 14, "Unexpected package diagnostics");
    check(runtime.shutdown() && runtime.shutdown(), "Healthy packages could not stop twice");
    const auto profile = vmod::profile_directory(data, L"test");
    check(vmod::read_json(profile / "example.obsolete.json").at("show-button") == "obsolete",
          "Obsolete preference was rewritten during startup");
    const auto mods = directory.empty() ? data / "mods" : directory;
    check(vmod::installed_mod(mods, "example.z-provider").manifest.id == "example.z-provider",
          "Targeted launcher lookup failed because of a sibling package");
}

void check_package_isolation(const fs::path& executable, const fs::path& fixture, const fs::path& no_start,
                             bool separate_packages) {
    const TempDir temp;
    const auto mods = temp.path / "mods";
    const auto profile = vmod::profile_directory(temp.path, L"test");
    const auto install = [&](std::string_view id, std::string_view dependency = {}, std::string_view range = "*") {
        auto document = manifest(id);
        document.erase("resources");
        document["settings"]["label"] = {{"type", "string"}, {"name", "Label"}, {"default", id}};
        document["settings"]["reject-start"] = {{"type", "bool"}, {"name", "Reject"}, {"default", false}};
        if (!dependency.empty()) document["dependencies"][std::string(dependency)] = range;
        const auto root = mods / id;
        vmod::write_json(root / "mod.json", document);
        fs::create_directory(root / "bin");
        return root / "bin/mod.dll";
    };
    fs::copy_file(fixture, install("example.z-provider"));
    fs::copy_file(fixture, install("example.a-dependent", "example.z-provider"));
    fs::copy_file(fixture, install("example.obsolete"));
    fs::copy_file(fixture, install("example.corrupt"));
    fs::copy_file(fixture, install("example.depends-corrupt", "example.corrupt"));
    fs::copy_file(fixture, install("example.depends-disabled", "example.disabled"));
    fs::copy_file(fixture, install("example.b-depends-rejected", "example.reject-start"));
    fs::copy_file(fixture, install("example.depends-missing", "example.missing"));
    fs::copy_file(fixture, install("example.incompatible", "example.z-provider", ">=99.0.0"));
    fs::copy_file(fixture, install("example.cycle-a", "example.cycle-b"));
    fs::copy_file(fixture, install("example.cycle-b", "example.cycle-a"));
    fs::copy_file(fixture, install("example.reject-start"));
    fs::copy_file(no_start, install("example.no-start"));
    fake_dll(install("example.bad-bin"), 0x8664);
    fake_dll(install("example.fake-x86"), 0x14C);
    fs::create_directory(mods / "example.bad-manifest");
    std::ofstream(mods / "example.bad-manifest/mod.json") << "{";
    install("example.disabled");
    vmod::write_json(profile / "example.disabled.disabled", true);
    vmod::write_json(profile / "example.obsolete.json", {{"show-button", "obsolete"}});
    vmod::write_json(profile / "example.reject-start.json", {{"reject-start", true}});
    std::ofstream(profile / "example.corrupt.json") << "{";

    auto command = L"\"" + executable.wstring() + L"\" --session \"" + temp.path.wstring() + L"\"";
    if (separate_packages) {
        const auto directory = temp.path / "release packages";
        fs::rename(mods, directory);
        command += L" \"" + directory.wstring() + L"\"";
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    check(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child),
          "Could not start isolated package session");
    CloseHandle(child.hThread);
    const auto waited = WaitForSingleObject(child.hProcess, 15000);
    DWORD exit_code = 1;
    if (waited == WAIT_OBJECT_0) {
        GetExitCodeProcess(child.hProcess, &exit_code);
    } else {
        TerminateProcess(child.hProcess, 1);
        WaitForSingleObject(child.hProcess, 2000);
    }
    CloseHandle(child.hProcess);
    check(exit_code == 0, "Isolated package session failed");
}

const vmod_api* settings_api = nullptr;

vmod_status VMOD_CALL capture_settings_api(const vmod_api* api) {
    settings_api = api;
    return VMOD_OK;
}

void measure_settings_saves() {
    using namespace std::chrono;
    const TempDir temp;
    const auto profile = temp.path / "profile";
    const auto file = profile / "example.hello.json";
    auto document = manifest();
    document.erase("resources");
    document["settings"]["launcher-edit"] = {{"type", "bool"}, {"name", "Launcher edit"}, {"default", false}};
    const vmod::InstalledMod mod{vmod::parse_manifest(document), {}};
    auto config = vmod::load_config(mod, profile);
    milliseconds storage_delay{};
    config.save_settings = [&](std::string_view values) {
        if (storage_delay.count()) std::this_thread::sleep_for(storage_delay);
        return vmod::set_preferences(mod, profile, vmod::parse_json(values));
    };
    std::vector<std::string> diagnostics;
    vmod::Runtime runtime({.log = [&](std::string_view message) { diagnostics.emplace_back(message); }}, VMOD_CAP_SAVE_SETTINGS);
    check(runtime.start(std::move(config), capture_settings_api, nullptr) == VMOD_OK, "Settings owner failed to start");
    const auto save = [&](std::string_view values) {
        return settings_api->save_settings(settings_api->context, {values.data(), static_cast<uint32_t>(values.size())});
    };
    std::array<long long, 25> samples{};
    for (auto& sample : samples) {
        const auto started = steady_clock::now();
        check(save(R"({"show-button":false})") == VMOD_OK, "Ordinary save failed");
        sample = duration_cast<microseconds>(steady_clock::now() - started).count();
    }
    std::ranges::sort(samples);
    storage_delay = milliseconds{30};
    const auto started = steady_clock::now();
    check(save(R"({"show-button":true})") == VMOD_OK, "Delayed save failed");
    const auto delayed = duration_cast<microseconds>(steady_clock::now() - started);
    check(delayed >= storage_delay, "SDK returned before delayed storage completed");
    std::printf("Synchronous local saves: median %lld us, max %lld us (n=%zu); 30 ms simulated storage delay: %lld us\n",
                samples[samples.size() / 2], samples.back(), samples.size(), delayed.count());
    storage_delay = milliseconds{0};
    check(save(R"({"show-button":"yes"})") == VMOD_INVALID_ARGUMENT, "Invalid update did not reach the caller");

    const auto reader = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(reader != INVALID_HANDLE_VALUE, "Could not hold the original settings file open");
    const auto status = save(R"({"show-button":false})");
    CloseHandle(reader);
    check(status == VMOD_START_FAILED, "Replacement failure did not reach the caller");
    char cached[8]{};
    uint32_t size = 0;
    check(settings_api->get_setting(settings_api->context, {"show-button", 11}, cached, sizeof(cached), &size) == VMOD_OK
          && std::string_view(cached) == "true", "Failed replacement changed cached settings");
    check(vmod::read_json(file).at("show-button") == true, "Failed replacement changed the original file");
    check(!fs::exists(fs::path(file.wstring() + L".tmp-" + std::to_wstring(GetCurrentProcessId()))),
          "Failed replacement left a temporary file");
    check(diagnostics.size() == 2 && diagnostics[0].find("operation=save_settings") != std::string::npos
          && diagnostics[0].find("Invalid bool setting value") != std::string::npos
          && diagnostics[1].find("mod=example.hello operation=save_settings") != std::string::npos
          && diagnostics[1].find("Save profile settings") != std::string::npos,
          "Rejected inputs and failed replacements were not distinguishable");
    const auto lock_file = profile / "example.hello.lock";
    const auto launcher_lock = CreateFileW(lock_file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                          FILE_ATTRIBUTE_NORMAL, nullptr);
    check(launcher_lock != INVALID_HANDLE_VALUE, "Could not simulate a concurrent launcher edit");
    const auto locked_status = save(R"({"show-button":false})");
    CloseHandle(launcher_lock);
    check(locked_status == VMOD_START_FAILED && diagnostics.back().find("Lock profile settings") != std::string::npos,
          "An overlapping writer could not be distinguished from a replacement failure");
    vmod::set_preference(mod, profile, "launcher-edit", true);
    check(save(R"({"show-button":false})") == VMOD_OK, "Settings replacement could not be retried");
    check(vmod::read_json(file) == Json{{"show-button", false}, {"launcher-edit", true}},
          "Retry failed to merge the launcher edit");
}

}

int wmain(int argc, wchar_t** argv) {
    try {
        if ((argc == 3 || argc == 4) && std::wstring_view(argv[1]) == L"--session") {
            check_package_session(argv[2], argc == 4 ? argv[3] : L"");
            return 0;
        }
        check(argc == 4, "Expected the manifest corpus and two test DLLs");
        validate_documents();
        check_manifest_corpus(argv[1]);
        pack_and_install();
        measure_settings_saves();
        check_package_isolation(fs::absolute(argv[0]), argv[2], argv[3], false);
        check_package_isolation(fs::absolute(argv[0]), argv[2], argv[3], true);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}