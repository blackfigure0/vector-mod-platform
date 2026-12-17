#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <vmod/catalog.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace vmod {
namespace {
namespace fs = std::filesystem;

[[noreturn]] void invalid(const std::string& error) {
    throw std::invalid_argument(error);
}

bool device(std::string_view name) {
    if (name == "con" || name == "prn" || name == "aux" || name == "nul") {
        return true;
    }
    return name.size() == 4 && (name.starts_with("com") || name.starts_with("lpt"))
        && name.back() >= '0' && name.back() <= '9';
}

std::string lower(std::string_view text) {
    std::string result(text);
    for (auto& ch : result) {
        if (ch >= 'A' && ch <= 'Z') {
            ch += 'a' - 'A';
        }
    }
    return result;
}

std::array<int, 3> version(std::string_view value) {
    std::array<int, 3> result{};
    for (auto& component : result) {
        const auto end = value.find('.');
        const auto part = value.substr(0, end);
        if (part.empty() || part.size() > 9 || (part.size() > 1 && part.front() == '0')
            || part.front() < '0' || part.front() > '9') {
            invalid("Invalid version");
        }
        const auto [last, error] = std::from_chars(part.data(), part.data() + part.size(), component);
        if (error != std::errc{} || last != part.data() + part.size()
            || ((end == std::string_view::npos) != (&component == &result.back()))) {
            invalid("Expected major.minor.patch");
        }
        value.remove_prefix(end == std::string_view::npos ? value.size() : end + 1);
    }
    return result;
}

bool satisfies(const std::array<int, 3>& current, const std::string& range) {
    if (range == "*") {
        return true;
    }
    if (range.size() > 128) {
        invalid("Invalid version range");
    }
    std::istringstream expression(range);
    bool valid = true;
    size_t count = 0;
    for (std::string token; expression >> token;) {
        if (++count > 8) {
            invalid("Too many conditions in version range");
        }
        std::string_view condition = token;
        const auto op = condition.find_first_of("0123456789");
        const auto comparison = condition.substr(0, op);
        if (op == std::string_view::npos) {
            invalid("Invalid version condition");
        }
        const auto required = version(condition.substr(op));
        if (comparison == ">=") {
            valid &= current >= required;
        } else if (comparison == "<=") {
            valid &= current <= required;
        } else if (comparison == ">") {
            valid &= current > required;
        } else if (comparison == "<") {
            valid &= current < required;
        } else if (comparison == "==" || comparison.empty()) {
            valid &= current == required;
        } else {
            invalid("Invalid version comparison");
        }
    }
    if (!count) {
        invalid("Empty version range");
    }
    return valid;
}

void bounded_text(const Json& value, size_t limit, bool allow_empty = false) {
    const auto& string = value.get_ref<const std::string&>();
    if ((!allow_empty && string.empty()) || string.size() > limit || string.find('\0') != string.npos) {
        invalid("Invalid text length or value");
    }
}

void preference(const Json& setting, const Json& value) {
    const auto kind = setting.at("type").get<std::string>();
    if (kind == "bool" && value.is_boolean()) {
        return;
    }
    if (kind == "string" && value.is_string()) {
        bounded_text(value, setting.value("max_length", 256u), true);
        return;
    }
    if (kind == "enum" && value.is_string()
        && std::ranges::find(setting.at("options"), value) != setting.at("options").end()) {
        return;
    }
    if (kind == "keybind" && value.is_number_integer() && value.get<double>() >= 0
        && value.get<double>() <= 254) {
        return;
    }
    const bool integer = kind == "int" && value.is_number_integer()
        && value.get<double>() >= INT32_MIN && value.get<double>() <= INT32_MAX;
    if (integer || (kind == "float" && value.is_number())) {
        const double number = value.get<double>();
        if (std::isfinite(number) && std::abs(number) <= 9007199254740992.0
            && number >= setting.value("min", -9007199254740992.0)
            && number <= setting.value("max", 9007199254740992.0)) {
            return;
        }
    }
    invalid("Invalid " + kind + " setting value");
}

void validate_setting(const Json& setting) {
    const auto kind = setting.at("type").get<std::string>();
    bounded_text(setting.at("name"), 256);
    if (setting.contains("description")) {
        bounded_text(setting["description"], 1024);
    }
    if (kind == "enum") {
        const auto& options = setting.at("options");
        if (!options.is_array() || options.empty() || options.size() > 64) {
            invalid("Invalid enum options");
        }
        std::set<std::string> unique;
        for (const auto& option : options) {
            bounded_text(option, 256);
            if (!unique.insert(option.get<std::string>()).second) {
                invalid("Duplicate enum option");
            }
        }
    }
    if (kind == "string" && setting.contains("max_length")) {
        const auto& size = setting["max_length"];
        if (!size.is_number_integer() || size.get<double>() < 1 || size.get<double>() > 4096) {
            invalid("Invalid string limit");
        }
    }
    if (kind == "int" || kind == "float") {
        for (const auto key : {"min", "max"}) {
            if (setting.contains(key) && (!setting[key].is_number()
                || std::abs(setting[key].get<double>()) > 9007199254740992.0)) {
                invalid("Invalid numeric bound");
            }
        }
        if (setting.contains("min") && setting.contains("max")
            && setting["min"].get<double>() > setting["max"].get<double>()) {
            invalid("Setting minimum exceeds maximum");
        }
    }
    preference(setting, setting.at("default"));
}

void require_unlinked(const fs::path& path) {
    if (fs::canonical(path) != path) {
        invalid("Unexpected link in installed mod");
    }
}

Json saved_settings(const InstalledMod& mod, const fs::path& profile) {
    const auto file = profile / (mod.manifest.id + ".json");
    auto result = fs::exists(file) ? read_json(file) : Json::object();
    if (!result.is_object()) {
        invalid("Preferences must be a JSON object");
    }
    return result;
}

Settings resolved_settings(const Manifest& manifest, const Json& stored, const PackageDiagnostic& report = {}) {
    Settings values;
    for (const auto& [key, setting] : manifest.settings.items()) {
        const auto* value = &setting["default"];
        if (const auto saved = stored.find(key); saved != stored.end()) {
            try {
                preference(setting, *saved);
                value = &*saved;
            } catch (const std::invalid_argument&) {
                if (report) report(manifest.id, "settings_default", key);
            }
        }
        values.emplace(key, value->is_string() ? value->get<std::string>() : value->dump());
    }
    return values;
}

class SettingsLock final {
public:
    explicit SettingsLock(const fs::path& path)
        : handle_(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr)) {
        if (handle_ == INVALID_HANDLE_VALUE) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                    "Lock profile settings");
        }
    }
    ~SettingsLock() { CloseHandle(handle_); }
    SettingsLock(const SettingsLock&) = delete;
    SettingsLock& operator=(const SettingsLock&) = delete;
private:
    HANDLE handle_;
};

}

std::string identifier(std::string_view id) {
    static const std::regex syntax("[a-z][a-z0-9_-]{0,31}(\\.[a-z][a-z0-9_-]{0,31})+");
    if (id.size() > 96 || !std::regex_match(id.begin(), id.end(), syntax)
        || device(id.substr(0, id.find('.')))) {
        invalid("Invalid mod identifier");
    }
    return std::string(id);
}

fs::path relative_path(std::string_view path) {
    if (path.empty() || path.size() > 240) {
        invalid("Invalid package path length");
    }
    for (size_t start = 0;;) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == path.npos ? path.npos : end - start);
        if (part.empty() || part.size() > 96 || part.back() == '.'
            || device(lower(part.substr(0, part.find('.'))))
            || !std::ranges::all_of(part, [](char ch) {
                return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
                    || ch == '.' || ch == '_' || ch == '-';
            })) {
            invalid("Invalid package path: " + std::string(path));
        }
        if (end == path.npos) {
            break;
        }
        start = end + 1;
    }
    return fs::path(path);
}

Json parse_json(std::string_view text) {
    if (text.size() > max_manifest) {
        invalid("JSON is larger than 256 KiB");
    }
    std::vector<std::set<std::string>> keys;
    auto unique_keys = [&](int depth, Json::parse_event_t event, Json& value) {
        if (depth > 32) {
            invalid("JSON exceeds maximum nesting depth");
        }
        switch (event) {
        case Json::parse_event_t::object_start:
            keys.emplace_back();
            break;
        case Json::parse_event_t::object_end:
            keys.pop_back();
            break;
        case Json::parse_event_t::key:
            if (!keys.back().insert(value.get<std::string>()).second) {
                invalid("Duplicate JSON key");
            }
            break;
        default:
            break;
        }
        return true;
    };
    try {
        return Json::parse(text.begin(), text.end(), unique_keys);
    } catch (const Json::parse_error& error) {
        throw std::runtime_error("Invalid JSON at byte " + std::to_string(error.byte));
    }
}

std::vector<uint8_t> read_file(const fs::path& file, size_t limit) {
    const auto size = fs::file_size(file);
    if (size > limit) {
        invalid("File exceeds its size limit");
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::ifstream stream(file, std::ios::binary);
    if (!stream || (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
        || stream.peek() != std::char_traits<char>::eof()) {
        throw std::runtime_error("Cannot read file consistently");
    }
    return bytes;
}

Json read_json(const fs::path& path) {
    const auto bytes = read_file(path, max_manifest);
    return parse_json(bytes.empty() ? std::string_view{} :
                      std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

void write_json(const fs::path& path, const Json& document) {
    const auto encoded = document.dump(2) + "\n";
    if (encoded.size() > max_manifest) {
        invalid("Saved settings exceed 256 KiB");
    }
    fs::create_directories(path.parent_path());
    const auto temporary = fs::path(path.wstring() + L".tmp-" + std::to_wstring(GetCurrentProcessId()));
    try {
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output.write(encoded.data(), static_cast<std::streamsize>(encoded.size()));
            output.close();
            if (!output) {
                throw std::runtime_error("Cannot write profile settings");
            }
        }
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Save profile settings");
        }
    } catch (...) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
}

Manifest parse_manifest(const Json& value) {
    if (!value.is_object() || !value.at("schema").is_number_integer() || value["schema"] != 1
        || !value.at("abi").is_number_integer() || value["abi"] != VMOD_ABI_VERSION
        || !satisfies({VMOD_SDK_VERSION_MAJOR, VMOD_SDK_VERSION_MINOR, VMOD_SDK_VERSION_PATCH}, value.at("sdk").get<std::string>())) {
        invalid("Incompatible mod manifest, ABI or SDK version");
    }
    if (value.value("apply", std::string("restart")) != "restart") {
        invalid("Settings apply on restart");
    }
    bounded_text(value.at("name"), 256);
    Manifest manifest{
        identifier(value.at("id").get<std::string>()), value.at("name").get<std::string>(),
        version(value.at("version").get<std::string>()),
        relative_path(value.at("entry").at("windows-x86").get<std::string>()), {}, {},
        value.value("settings", Json::object()),
    };
    const auto binary = lower(manifest.entry.generic_string());
    if (!manifest.entry.has_parent_path() || !binary.ends_with(".dll")) {
        invalid("The Windows x86 entry must be a DLL in a package subdirectory");
    }
    if (value.contains("resources")) {
        manifest.resources = relative_path(value["resources"].get<std::string>());
        const auto path = lower(manifest.resources.generic_string());
        if (binary == path || binary.starts_with(path + "/") || path == "mod.json" || path.starts_with("mod.json/")) {
            invalid("Resources require a separate directory");
        }
    }
    const auto deps = value.value("dependencies", Json::object());
    if (!deps.is_object() || deps.size() > max_mods || !manifest.settings.is_object()
        || manifest.settings.size() > 128) {
        invalid("Invalid dependency or setting count");
    }
    for (const auto& [key, entry] : deps.items()) {
        const auto range = entry.get<std::string>();
        static_cast<void>(satisfies({0, 0, 0}, range));
        manifest.requires_mods.emplace(identifier(key), range);
    }
    static const std::regex setting_key("[a-z][a-z0-9_-]{0,63}");
    for (const auto& [key, entry] : manifest.settings.items()) {
        if (!std::regex_match(key, setting_key)) {
            invalid("Invalid setting key");
        }
        validate_setting(entry);
    }
    return manifest;
}

std::vector<InstalledMod> load_order(std::vector<InstalledMod> mods, const PackageDiagnostic& report) {
    if (mods.size() > max_mods) {
        invalid("Too many mods");
    }
    std::map<std::string, size_t> indices;
    for (size_t index = 0; index < mods.size(); ++index) {
        if (!indices.emplace(mods[index].manifest.id, index).second) {
            invalid("Duplicate mod identifier");
        }
    }
    enum class Visit { pending, visiting, ready, failed };
    std::vector<Visit> state(mods.size(), Visit::pending);
    std::vector<InstalledMod> ordered;
    ordered.reserve(mods.size());
    const auto visit = [&](auto&& self, size_t index) -> bool {
        const auto& mod = mods[index];
        if (state[index] == Visit::ready) return true;
        if (state[index] == Visit::failed) return false;
        if (state[index] == Visit::visiting) {
            invalid("Circular mod dependency at " + mod.manifest.id);
        }
        state[index] = Visit::visiting;
        try {
            for (const auto& [dep, range] : mod.manifest.requires_mods) {
                const auto found = indices.find(dep);
                if (found == indices.end() || !satisfies(mods[found->second].manifest.version, range)) {
                    invalid("Requires a compatible " + dep);
                }
                if (!self(self, found->second)) invalid("Dependency unavailable: " + dep);
            }
        } catch (const std::invalid_argument& error) {
            if (!report) throw;
            state[index] = Visit::failed;
            report(mod.manifest.id, "resolve_dependencies", error.what());
            return false;
        }
        ordered.push_back(mod);
        state[index] = Visit::ready;
        return true;
    };
    for (const auto& item : indices) {
        visit(visit, item.second);
    }
    return ordered;
}

static InstalledMod read_installed_mod(const fs::path& folder) {
    require_unlinked(folder);
    const auto file = folder / "mod.json";
    require_unlinked(file);
    auto manifest = parse_manifest(read_json(file));
    if (folder.filename() != fs::path(manifest.id)) {
        invalid("Installed folder differs from the mod identifier");
    }
    const auto entry = folder / manifest.entry;
    require_unlinked(entry);
    require_x86_dll(entry);
    if (!manifest.resources.empty()) {
        require_unlinked(folder / manifest.resources);
        if (!fs::is_directory(folder / manifest.resources)) {
            invalid("Installed resources must be a directory");
        }
    }
    return {std::move(manifest), folder};
}

InstalledMod installed_mod(const fs::path& directory, std::string_view id) {
    const auto name = identifier(id);
    if (!fs::is_directory(directory / name)) invalid("Mod is not installed: " + name);
    return read_installed_mod(fs::canonical(directory) / name);
}

std::vector<InstalledMod> installed_mods(const fs::path& path, const fs::path& profile, const PackageDiagnostic& report) {
    if (!fs::exists(path)) {
        return {};
    }
    const auto directory = fs::canonical(path);
    std::vector<InstalledMod> mods;
    size_t candidates = 0;
    for (const auto& folder : fs::directory_iterator(directory)) {
        const auto name = folder.path().filename();
        if (name.wstring().starts_with(L".")) continue;
        std::error_code error;
        const auto is_directory = folder.is_directory(error);
        if (!is_directory && !error) continue;
        if (++candidates > max_mods) invalid("Too many installed mods");
        try {
            if (error) throw fs::filesystem_error("Inspect package directory", folder.path(), error);
            if (!profile.empty() && fs::exists(profile / (name.wstring() + L".disabled"))) continue;
            mods.push_back(read_installed_mod(folder.path()));
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& error) {
            if (!report) throw;
            const auto utf8 = name.u8string();
            report(std::string_view(reinterpret_cast<const char*>(utf8.data()), utf8.size()), "inspect_package", error.what());
        }
    }
    return mods;
}

fs::path profile_directory(const fs::path& data, std::wstring_view profile) {
    static const std::wregex syntax(L"[a-z0-9][a-z0-9_-]{0,31}");
    if (!std::regex_match(profile.begin(), profile.end(), syntax)) {
        invalid("Invalid profile identifier");
    }
    return data / "profiles" / (L"profile-" + std::wstring(profile));
}

ModConfig load_config(const InstalledMod& mod, const fs::path& profile, const PackageDiagnostic& report) {
    ModConfig result{mod.manifest.id, {}, resolved_settings(mod.manifest, saved_settings(mod, profile), report)};
    if (!mod.manifest.resources.empty()) {
        result.resources = mod.root / mod.manifest.resources;
    }
    return result;
}

Settings set_preferences(const InstalledMod& mod, const fs::path& profile, const Json& updates) {
    if (!updates.is_object() || updates.empty()) {
        invalid("Settings update must be a nonempty JSON object");
    }
    for (const auto& [key, value] : updates.items()) {
        if (!mod.manifest.settings.contains(key)) {
            invalid("Unknown setting " + key);
        }
        preference(mod.manifest.settings[key], value);
    }
    fs::create_directories(profile);
    SettingsLock lock(profile / (mod.manifest.id + ".lock"));
    auto stored = saved_settings(mod, profile);
    stored.update(updates);
    auto values = resolved_settings(mod.manifest, stored);
    write_json(profile / (mod.manifest.id + ".json"), stored);
    return values;
}

void set_preference(const InstalledMod& mod, const fs::path& profile, std::string_view key, const Json& value) {
    static_cast<void>(set_preferences(mod, profile, Json{{std::string(key), value}}));
}

void require_x86_dll(const fs::path& path) {
    const auto bytes = read_file(path, max_dll);
    const auto word = [&](size_t offset) {
        return uint32_t(bytes[offset]) | uint32_t(bytes[offset + 1]) << 8;
    };
    if (bytes.size() < 64 || word(0) != 0x5A4D) {
        invalid("Mod entry must be a PE image");
    }
    const size_t header = word(60) | word(62) << 16;
    if (header < 64 || header > bytes.size() - 26 || word(header) != 0x4550 || word(header + 2)
        || word(header + 4) != 0x14C || word(header + 24) != 0x10B
        || (word(header + 22) & 0x2002) != 0x2002
        || word(header + 20) < 96 || word(header + 6) < 1 || word(header + 6) > 96
        || header + 24 + word(header + 20) + 40 * word(header + 6) > bytes.size()) {
        invalid("Mod entry must be a Windows x86 DLL");
    }
}

}