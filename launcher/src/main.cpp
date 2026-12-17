#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_session.hpp"
#include <vector/camera_view_percent.hpp>
#include "packages.hpp"
#include <vector/attachment.hpp>
#include <vector/game_build.hpp>
#include <vector/frame_channel.hpp>
#include <vmod/catalog.hpp>
#include <vmod/localization.hpp>
#include <vmod/windows_text.hpp>

#include <array>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
namespace fs = std::filesystem;

std::filesystem::path launcher_directory() {
    std::array<wchar_t, 32768> exe{};
    const auto size = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!size || size >= exe.size()) {
        throw std::runtime_error("Cannot identify vmod.exe");
    }
    return std::filesystem::path(exe.data()).parent_path();
}

fs::path data_directory() {
    std::array<wchar_t, 32768> buffer{};
    const auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!size || size >= buffer.size()) {
        throw std::runtime_error("Set --data when LOCALAPPDATA is unavailable");
    }
    return fs::path(buffer.data()) / "VectorPlatform";
}

std::string utf8(std::wstring_view text) {
    auto result = vmod::windows::utf8(text);
    if (!result) throw std::invalid_argument("Invalid Unicode argument");
    return std::move(*result);
}

class Arguments final {
public:
    explicit Arguments(std::span<wchar_t*> arguments) {
        for (size_t index = 0; index < arguments.size(); ++index) {
            const std::wstring_view word(arguments[index]);
            if (!word.starts_with(L"--")) {
                words.emplace_back(word);
                continue;
            }
            if (word == L"--help") {
                help = true;
                continue;
            }
            const size_t count = word == L"--set" ? 2 : 1;
            if (arguments.size() - index - 1 < count || values_.contains(word)) {
                throw std::invalid_argument("Missing or repeated option: " + utf8(word));
            }
            auto& values = values_[std::wstring(word)];
            for (size_t item = 0; item < count; ++item) {
                values.emplace_back(arguments[++index]);
            }
        }
    }

    std::wstring option(std::wstring_view name, std::wstring fallback = {}) {
        auto values = option_values(name);
        return values.empty() ? std::move(fallback) : std::move(values.front());
    }

    std::vector<std::wstring> option_values(std::wstring_view name) {
        const auto found = values_.find(name);
        if (found == values_.end()) {
            return {};
        }
        auto values = std::move(found->second);
        values_.erase(found);
        return values;
    }

    fs::path path(std::wstring_view name) {
        auto value = option(name);
        if (value.empty()) {
            throw std::invalid_argument("A path is required for " + utf8(name));
        }
        return value;
    }

    void check(size_t count) const {
        if (!values_.empty()) {
            throw std::invalid_argument("Unknown option " + utf8(values_.begin()->first));
        }
        if (words.size() != count) {
            throw std::invalid_argument("Unexpected argument count");
        }
    }

    std::vector<std::wstring> words;
    bool help = false;

private:
    std::map<std::wstring, std::vector<std::wstring>, std::less<>> values_;
};

std::wstring quote(std::wstring_view arg) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (const auto character : arg) {
        if (character == L'\\') {
            ++slashes;
        } else {
            result.append(character == L'"' ? slashes * 2 + 1 : slashes, L'\\');
            slashes = 0;
            result.push_back(character);
        }
    }
    result.append(slashes * 2, L'\\');
    return result + L"\"";
}

void execute(const std::vector<std::wstring>& arguments) {
    std::wstring command;
    for (const auto& argument : arguments) {
        if (!command.empty()) {
            command += L' ';
        }
        command += quote(argument);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info)) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Start CMake");
    }
    CloseHandle(info.hThread);
    const auto wait = WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 0;
    const bool success = wait == WAIT_OBJECT_0 && GetExitCodeProcess(info.hProcess, &code) && code == 0;
    CloseHandle(info.hProcess);
    if (!success) {
        throw std::runtime_error("CMake failed with exit status " + std::to_string(code));
    }
}

void new_mod(const fs::path& requested, const fs::path& installed, const std::string& id, const std::string& name) {
    const auto target = fs::absolute(requested);
    if (fs::exists(target)) {
        throw std::runtime_error("Project directory already exists");
    }
    const auto source = installed / "share/vmod/templates/minimal";
    auto manifest = vmod::read_json(source / "mod.json");
    manifest["id"] = vmod::identifier(id);
    manifest["name"] = name;
    static_cast<void>(vmod::parse_manifest(manifest));
    fs::create_directories(target.parent_path());
    const auto staged = target.parent_path() / (L".vmod-new-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(staged)) {
        throw std::runtime_error("Project staging already exists");
    }
    try {
        fs::create_directory(staged / "src");
        fs::create_directory(staged / "resources");
        fs::copy_file(source / "CMakeLists.txt", staged / "CMakeLists.txt");
        fs::copy_file(source / "src/main.cpp", staged / "src/main.cpp");
        vmod::write_json(staged / "mod.json", manifest);
        fs::rename(staged, target);
    } catch (...) {
        std::error_code ignored;
        fs::remove_all(staged, ignored);
        throw;
    }
}

void build_mod(const fs::path& project, const fs::path& sdk, const std::wstring& cmake,
               const std::wstring& configuration, const fs::path& toolchain) {
    if (configuration != L"Release" && configuration != L"Debug") {
        throw std::invalid_argument("Build configuration must be Release or Debug");
    }
    const auto directory = fs::canonical(project);
    const auto manifest = vmod::parse_manifest(vmod::read_json(directory / "mod.json"));
    const auto installed = fs::canonical(sdk);
    if (!fs::exists(installed / "lib/cmake/vmod/vmodConfig.cmake")) {
        throw std::runtime_error("Select an installed SDK");
    }
    const auto output = directory / "build" / (toolchain.empty() ? "windows-x86" : "toolchain-x86");
    std::vector<std::wstring> generate{cmake, L"-S", directory.wstring(), L"-B", output.wstring(),
        L"-Dvmod_DIR=" + (installed / "lib/cmake/vmod").wstring()};
    if (toolchain.empty()) {
        generate.insert(generate.end(), {L"-G", L"Visual Studio 17 2022", L"-A", L"Win32"});
    } else {
        generate.insert(generate.end(), {L"-G", L"Ninja Multi-Config",
            L"-DCMAKE_TOOLCHAIN_FILE=" + fs::canonical(toolchain).wstring()});
    }
    execute(generate);
    execute({cmake, L"--build", output.wstring(), L"--config", configuration});
    const auto package = directory / "dist" / (manifest.id + ".vmod");
    vmod::pack_project(directory, output / configuration / "mod.dll", package);
    std::wcout << package.wstring() << L'\n';
}

class LaunchProfile final {
public:
    LaunchProfile(const fs::path& data, std::wstring requested) : name_(std::move(requested)) {
        if (name_ == L"auto") {
            for (unsigned slot = 1; slot <= 64; ++slot) {
                name_ = L"player-" + std::to_wstring(slot);
                if (reserve(data)) {
                    return;
                }
            }
            throw std::runtime_error("All 64 player profiles are currently in use");
        }
        static_cast<void>(vmod::profile_directory(data, name_));
        if (name_ != L"default" && !reserve(data)) {
            throw std::runtime_error("The profile is in use. Use --profile auto or select another profile");
        }
    }

    const std::wstring& name() const noexcept { return name_; }

private:
    struct Close {
        void operator()(void* handle) const noexcept { CloseHandle(handle); }
    };

    bool reserve(const fs::path& data) {
        const auto profile = vmod::profile_directory(data, name_);
        fs::create_directories(profile);
        const auto marker = profile / "session.lock";
        const auto handle = CreateFileW(marker.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            if (error == ERROR_SHARING_VIOLATION) {
                return false;
            }
            throw std::system_error(static_cast<int>(error), std::system_category(), "Reserve profile");
        }
        lease_.reset(handle);
        return true;
    }

    std::wstring name_;
    std::unique_ptr<void, Close> lease_;
};

vmod::Json describe_settings(const vmod::InstalledMod& mod, vmod::Json values, std::string_view language) {
    vmod::Localization localization;
    if (!mod.manifest.resources.empty()) {
        const auto path = mod.root / mod.manifest.resources / "locales";
        std::error_code error;
        const auto status = fs::symlink_status(path, error);
        if (status.type() != fs::file_type::not_found) {
            if (!error && fs::is_directory(status) && fs::canonical(path, error) == path && !error) {
                std::vector<std::string> problems;
                localization = vmod::Localization::load_directory(path, problems);
                for (const auto& problem : problems)
                    std::cerr << "Vector settings: " << mod.manifest.id << " localization " << problem << '\n';
            } else {
                std::cerr << "Vector settings: " << mod.manifest.id << " localization directory is unavailable\n";
            }
        }
    }
    const vmod::Translator translator(localization, language);
    for (auto& [key, value] : values.items()) {
        const auto& definition = mod.manifest.settings.at(key);
        vmod::Json entry = {{"name", translator.text(definition.at("name").get<std::string>())},
                            {"value", std::move(value)}};
        if (definition.contains("description"))
            entry["description"] = translator.text(definition.at("description").get<std::string>());
        value = std::move(entry);
    }
    return values;
}

void print_localized_settings(const vmod::Json& settings) {
    const auto text = settings.dump(2) + '\n';
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode{};
    if (GetConsoleMode(output, &mode)) {
        const auto wide_text = vmod::windows::utf16(text);
        DWORD written{};
        if (!wide_text || !WriteConsoleW(output, wide_text->data(), static_cast<DWORD>(wide_text->size()), &written, nullptr)
            || written != wide_text->size())
            throw std::runtime_error("Cannot write settings to the console");
    } else {
        std::cout << text;
    }
}

fs::path package_directory(Arguments& args, const fs::path& data) {
    const auto path = args.option(L"--mods");
    if (path.empty()) return data / "mods";
    if (!fs::is_directory(path)) throw std::invalid_argument("--mods must name an installed package directory");
    return fs::absolute(path).lexically_normal();
}

int preferences(Arguments& args, const fs::path& directory, std::wstring_view operation) {
    const auto packages = package_directory(args, directory);
    const auto profile = vmod::profile_directory(directory, args.option(L"--profile", L"default"));
    const auto update = operation == L"settings" ? args.option_values(L"--set") : std::vector<std::wstring>{};
    const auto file = operation == L"settings" ? args.option(L"--set-file") : std::wstring{};
    const auto describe = operation == L"settings" ? args.option_values(L"--describe") : std::vector<std::wstring>{};
    const auto language = describe.empty() ? std::string{} : utf8(describe.front());
    if (!describe.empty() && !vmod::is_language_code(language)) {
        throw std::invalid_argument("--describe requires a game language code such as eng or ger");
    }
    if (!describe.empty() && (!file.empty() || !update.empty())) {
        throw std::invalid_argument("--describe can only read settings");
    }
    if (!file.empty() && !update.empty()) {
        throw std::invalid_argument("Choose one of --set and --set-file");
    }
    args.check(2);
    const auto mod = vmod::installed_mod(packages, utf8(args.words[1]));
    if (operation == L"settings") {
        if (!file.empty()) {
            static_cast<void>(vmod::set_preferences(mod, profile, vmod::read_json(file)));
        } else if (!update.empty()) {
            vmod::set_preference(mod, profile, utf8(update[0]), vmod::parse_json(utf8(update[1])));
        }
        const auto config = vmod::load_config(mod, profile, [](auto id, auto operation, auto reason) {
            std::cerr << "Vector settings: " << id << ' ' << operation << ' ' << reason << '\n';
        });
        auto values = vmod::Json::object();
        for (const auto& [key, value] : config.settings) {
            const auto type = mod.manifest.settings[key]["type"];
            values[key] = type == "string" || type == "enum" ? vmod::Json(value) : vmod::parse_json(value);
        }
        if (describe.empty()) std::cout << values.dump(2) << '\n';
        else print_localized_settings(describe_settings(mod, std::move(values), language));
    } else {
        const auto marker = profile / (mod.manifest.id + ".disabled");
        if (operation == L"disable") {
            vmod::write_json(marker, true);
        } else {
            fs::remove(marker);
        }
        std::puts("Changes apply at the next Vector launch.");
    }
    return 0;
}

void usage() {
    std::puts(
        "Usage: vmod [--data DIRECTORY] <command>\n"
        "  --mods DIRECTORY                     Override package root for run, probe and profile commands\n"
        "  run --game PATH [--profile ID|auto]   Start an independent Vector instance\n"
        "      [--camera-view-percent -75..100] Adjust gameplay view width and height\n"
        "  probe --game PATH [--profile ID] [--buttons N] [--points N]\n"
        "                                       Verify load, restart and teardown\n"
        "  doctor --game PATH                    Check the Vector installation\n"
        "  new PROJECT --id ID --name NAME       Create a C++ mod project\n"
        "  build PROJECT [--sdk DIRECTORY] [--cmake FILE] [--configuration Debug|Release]\n"
        "  pack PROJECT --dll FILE --output FILE\n"
        "  install FILE                         Validate and install a .vmod package\n"
        "  settings ID [--profile ID] [--set KEY JSON_VALUE | --set-file JSON_FILE]\n"
        "  settings ID [--profile ID] --describe LANGUAGE\n"
        "  enable|disable ID [--profile ID]");
}

int run(Arguments& args) {
    if (args.help || args.words.empty()) {
        usage();
        return args.help ? 0 : 2;
    }
    const auto operation = args.words.front();
    const auto configured = args.option(L"--data");
    const auto directory = fs::absolute(configured.empty() ? data_directory() : fs::path(configured)).lexically_normal();
    const auto installed = launcher_directory().parent_path();
    if (operation == L"run" || operation == L"probe" || operation == L"doctor") {
        const auto game = args.words.size() == 2 ? fs::path(args.words[1]) : args.path(L"--game");
        if (operation == L"doctor") {
            args.check(args.words.size() == 2 ? 2 : 1);
            static_cast<void>(vector_platform::verify_game(game));
            std::puts("Supported Vector game build.");
            return 0;
        }
        const auto profile = args.option(L"--profile", L"default");
        const auto packages = package_directory(args, directory);
        std::optional<int> camera_view_percent;
        if (auto camera_option = args.option_values(L"--camera-view-percent"); !camera_option.empty()) {
            camera_view_percent = vector_platform::parse_camera_view_percent(camera_option.front());
            if (!camera_view_percent) {
                throw std::invalid_argument("--camera-view-percent must be an integer between -75 and 100");
            }
        }
        const auto buttons = operation == L"probe" ? args.option(L"--buttons") : std::wstring{};
        if (!buttons.empty() && (buttons.size() != 1 || buttons.front() < L'0' || buttons.front() > L'4')) {
            throw std::invalid_argument("--buttons must be between 0 and 4");
        }
        unsigned expected_points = 0;
        if (const auto points = operation == L"probe" ? args.option(L"--points") : std::wstring{}; !points.empty()) {
            const auto value = utf8(points);
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, expected_points);
            if (parsed.ec != std::errc{} || parsed.ptr != end || expected_points == 0
                || expected_points > vector_platform::pose_capacity) {
                throw std::invalid_argument("--points must be between 1 and the pose capacity");
            }
        }
        args.check(args.words.size() == 2 ? 2 : 1);
        const LaunchProfile active_profile(directory, profile);
        std::wcout << L"Profile: " << active_profile.name() << L'\n';
        return vector_platform::run_game(game, launcher_directory() / vector_platform::adapter_filename,
                                         directory, active_profile.name(), operation == L"probe",
                                         buttons.empty() ? -1 : static_cast<int>(buttons.front() - L'0'),
                                         expected_points, camera_view_percent, packages);
    }
    if (operation == L"new") {
        const auto id = args.option(L"--id");
        const auto name = args.option(L"--name");
        args.check(2);
        new_mod(args.words[1], installed, utf8(id), utf8(name));
    } else if (operation == L"build") {
        const auto sdk = args.option(L"--sdk", installed.wstring());
        const auto cmake = args.option(L"--cmake", L"cmake");
        const auto configuration = args.option(L"--configuration", L"Release");
        const auto toolchain = args.option(L"--toolchain");
        args.check(2);
        build_mod(args.words[1], sdk, cmake, configuration, toolchain);
    } else if (operation == L"pack") {
        const auto dll = args.path(L"--dll");
        const auto target = args.path(L"--output");
        args.check(2);
        vmod::pack_project(args.words[1], dll, target);
    } else if (operation == L"install") {
        args.check(2);
        std::wcout << vmod::install_package(args.words[1], directory / "mods").wstring() << L'\n';
    } else if (operation == L"settings" || operation == L"enable" || operation == L"disable") {
        return preferences(args, directory, operation);
    } else {
        throw std::invalid_argument("Unknown command: " + utf8(operation));
    }
    return 0;
}

}

int wmain(int argc, wchar_t** argv) {
    try {
        Arguments args(std::span(argv + 1, static_cast<size_t>(argc - 1)));
        return run(args);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "vmod: %s\n", error.what());
        return 1;
    }
}