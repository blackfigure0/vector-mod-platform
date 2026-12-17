#include <vmod/localization.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(expression) do { if (!(expression)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::abort(); } } while (false)

namespace {

std::string_view text_of(const vmod::TranslationTable& table, std::string_view key) {
    const auto entry = table.find(key);
    return entry == table.end() ? std::string_view{} : std::string_view(entry->second);
}

bool contains(const std::vector<std::string>& problems, std::string_view fragment) {
    for (const auto& problem : problems) {
        if (problem.find(fragment) != std::string::npos) return true;
    }
    return false;
}

class TemporaryLocaleDirectory final {
public:
    TemporaryLocaleDirectory() {
        std::random_device random;
        const auto parent = std::filesystem::temp_directory_path();
        do {
            path_ = parent / ("vmod-localization-tests-" + std::to_string(random()));
        } while (!std::filesystem::create_directory(path_));
    }
    TemporaryLocaleDirectory(const TemporaryLocaleDirectory&) = delete;
    TemporaryLocaleDirectory& operator=(const TemporaryLocaleDirectory&) = delete;
    ~TemporaryLocaleDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    void write(std::string_view name, std::string_view content) const {
        std::ofstream stream(path_ / name, std::ios::binary);
        stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

void parses_flat_object_with_byte_order_mark_and_escapes() {
    const auto parsed = vmod::parse_translations(
        "\xEF\xBB\xBF{\n  \"Back\": \"\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4\",\n"
        "  \"Quote\": \"\\\"a\\\\b\\/c\\n\\t\",\n  \"Snow\": \"\\u2603 \\ud83d\\ude00\"\n}\n");
    CHECK(parsed.table);
    CHECK(parsed.error.empty());
    CHECK(parsed.table->size() == 3);
    CHECK(text_of(*parsed.table, "Back") == "\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4");
    CHECK(text_of(*parsed.table, "Quote") == "\"a\\b/c\n\t");
    CHECK(text_of(*parsed.table, "Snow") == "\xE2\x98\x83 \xF0\x9F\x98\x80");
    CHECK(vmod::parse_translations(" { } ").table->empty());
}

void rejects_malformed_files_with_line_and_column() {
    const auto trailing_comma = vmod::parse_translations("{\n  \"Back\": \"Back\",\n}");
    CHECK(!trailing_comma.table);
    CHECK(trailing_comma.error.find("line 3, column 1") != std::string::npos);
    CHECK(!vmod::parse_translations("{\"Back\": 1}").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"Back\"").table);
    CHECK(!vmod::parse_translations("[\"Back\"]").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"Back\"} extra").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"line\nbreak\"}").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"\\x\"}").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"\\ud83d\"}").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"\\ude00\"}").table);
    const auto duplicate = vmod::parse_translations("{\"Back\": \"A\", \"Back\": \"B\"}");
    CHECK(!duplicate.table);
    CHECK(duplicate.error.find("duplicate") != std::string::npos);
}

void rejects_text_that_is_not_utf8() {
    const auto windows_1251 = vmod::parse_translations("{\"Back\": \"\xCD\xE0\xE7\xE0\xE4\"}");
    CHECK(!windows_1251.table);
    CHECK(windows_1251.error.find("UTF-8") != std::string::npos);
    CHECK(!vmod::parse_translations("{\"Back\": \"\xC0\xAF\"}").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"\xED\xA0\x80\"}").table);
    CHECK(!vmod::parse_translations("{\"Back\": \"\xF4\x90\x80\x80\"}").table);
}

void formats_named_placeholders_in_translation_order() {
    CHECK(vmod::placeholder_names("{seconds} left for {name}, {name}") == std::vector<std::string>({"name", "seconds"}));
    CHECK(vmod::placeholder_names("{} {Upper} {open").empty());
    CHECK(vmod::format_text("{name} waits {seconds} s", {{"seconds", "3"}, {"name", "Ann"}}) == "Ann waits 3 s");
    CHECK(vmod::format_text("{missing} {} {Upper}", {{"name", "Ann"}}) == "{missing} {} {Upper}");
}

void translator_falls_back_to_english_file_then_source_text() {
    vmod::Localization localization;
    std::vector<std::string> problems;
    localization.add_language("eng", {{"Back", "Return"}, {"Next", "Next"}}, problems);
    localization.add_language("rus", {{"Back", "\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4"}}, problems);
    CHECK(problems.empty());
    const vmod::Translator russian(localization, "rus");
    CHECK(russian.text("Back") == "\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4");
    CHECK(russian.text("Next") == "Next");
    CHECK(russian.text("Unlisted") == "Unlisted");
    const vmod::Translator unknown(localization, "ger");
    CHECK(unknown.text("Back") == "Return");
    const vmod::Localization empty;
    const vmod::Translator without_files(empty, "rus");
    CHECK(without_files.text("Back") == "Back");
    CHECK(without_files.format("Players {count}", {{"count", "2"}}) == "Players 2");
}

void translation_with_different_placeholders_is_ignored() {
    vmod::Localization localization;
    std::vector<std::string> problems;
    localization.add_language("rus", {{"Reloading {seconds} s", "Reloading {secs}"}, {"Watching: {player}", "{player}!"}}, problems);
    CHECK(problems.size() == 1);
    CHECK(contains(problems, "rus.json: ignored \"Reloading {seconds} s\""));
    const vmod::Translator russian(localization, "rus");
    CHECK(russian.format("Reloading {seconds} s", {{"seconds", "2.5"}}) == "Reloading 2.5 s");
    CHECK(russian.format("Watching: {player}", {{"player", "Ann"}}) == "Ann!");
}

void loads_every_valid_language_file_from_directory() {
    const TemporaryLocaleDirectory directory;
    directory.write("eng.json", "{\"Back\": \"Back\"}");
    directory.write("rus.json", "\xEF\xBB\xBF{\"Back\": \"\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4\"}");
    directory.write("chi1.json", "{\"Back\": \"\xE8\xBF\x94\xE5\x9B\x9E\"}");
    directory.write("ger.json", "{\"Back\": \"Zur\xFC" "ck\"}");
    directory.write("Russian.json", "{\"Back\": \"Back\"}");
    directory.write("notes.txt", "not a locale");
    std::vector<std::string> problems;
    const auto localization = vmod::Localization::load_directory(directory.path(), problems);
    CHECK(localization.language_codes() == std::vector<std::string>({"chi1", "eng", "rus"}));
    CHECK(problems.size() == 2);
    CHECK(contains(problems, "ger.json: ignored because the file is not valid UTF-8"));
    CHECK(contains(problems, "Russian.json: ignored because the file name must be a game language code"));
    CHECK(vmod::Translator(localization, "chi1").text("Back") == "\xE8\xBF\x94\xE5\x9B\x9E");
}

void reports_missing_directory() {
    const TemporaryLocaleDirectory directory;
    std::vector<std::string> problems;
    const auto localization = vmod::Localization::load_directory(directory.path() / "missing", problems);
    CHECK(localization.language_codes().empty());
    CHECK(problems.size() == 1);
}

struct ResourceHost {
    const std::filesystem::path& root;
    std::vector<std::string> messages;

    static vmod_status VMOD_CALL resource(void* context, vmod_string name, char* output,
                                          uint32_t capacity, uint32_t* size) {
        const auto& host = *static_cast<ResourceHost*>(context);
        const auto path = host.root / std::string_view(name.data, name.size);
        if (!std::filesystem::is_regular_file(path)) return VMOD_NOT_FOUND;
        const auto utf8 = path.u8string();
        *size = static_cast<uint32_t>(utf8.size() + 1);
        if (capacity < *size) return VMOD_BUFFER_TOO_SMALL;
        std::memcpy(output, utf8.c_str(), *size);
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL log(void* context, vmod_string message) {
        static_cast<ResourceHost*>(context)->messages.emplace_back(message.data, message.size);
        return VMOD_OK;
    }
};

void loads_partial_language_without_english_and_skips_unusable_entries() {
    const TemporaryLocaleDirectory directory;
    std::filesystem::create_directory(directory.path() / "locales");
    directory.write("locales/README.md", "Translation guide");
    directory.write("locales/ukr.json", "{\"Back\": \"Return\", \"Blank\": \"  \\t\","
        "\"Zero\": \"text\\u0000extra\", \"Long\": \"" + std::string(257, 'x') + "\"}");
    ResourceHost host{directory.path(), {}};
    vmod_api api{};
    api.abi_version = VMOD_ABI_VERSION;
    api.size = sizeof(api);
    api.context = &host;
    api.resource_path = ResourceHost::resource;
    api.log = ResourceHost::log;

    const auto localization = vmod::load_localization(api);
    CHECK(localization.language_codes() == std::vector<std::string>({"ukr"}));
    const vmod::Translator translator(localization, "ukr");
    CHECK(translator.text("Back") == "Return");
    CHECK(translator.text("Missing") == "Missing");
    CHECK(translator.text("Blank") == "Blank");
    CHECK(translator.text("Zero") == "Zero");
    CHECK(translator.text("Long") == "Long");
    CHECK(host.messages.size() == 3);
    CHECK(contains(host.messages, "Localization: ukr.json: ignored \"Zero\""));
    CHECK(contains(host.messages, "translation exceeds 256 UTF-8 bytes"));

    api.size = offsetof(vmod_api, resource_path);
    CHECK(vmod::load_localization(api).language_codes().empty());
}

void coverage_lists_missing_and_unknown_translations() {
    vmod::Localization localization;
    std::vector<std::string> problems;
    localization.add_language("eng", {{"Back", "Back"}, {"Next", "Next"}}, problems);
    localization.add_language("rus", {{"Back", "\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4"}, {"Nxt", "x"}}, problems);
    const auto coverage = vmod::language_coverage(localization, "rus");
    CHECK(coverage.missing == std::vector<std::string>({"Next"}));
    CHECK(coverage.unknown == std::vector<std::string>({"Nxt"}));
    CHECK(vmod::language_coverage(localization, "eng").missing.empty());
    CHECK(vmod::language_coverage(localization, "ger").missing.size() == 2);
}

void reads_menu_language_only_from_a_large_enough_table() {
    vmod_api api{};
    api.abi_version = VMOD_ABI_VERSION;
    api.size = sizeof(vmod_api);
    api.get_menu_language = [](void*, char* output) -> vmod_status {
        std::memcpy(output, "chi1", 5);
        return VMOD_OK;
    };
    CHECK(vmod::menu_language(api) == "chi1");
    api.size = offsetof(vmod_api, get_menu_language);
    CHECK(vmod::menu_language(api).empty());
    api.size = sizeof(vmod_api);
    api.get_menu_language = [](void*, char*) -> vmod_status { return VMOD_NOT_SUPPORTED; };
    CHECK(vmod::menu_language(api).empty());
    api.get_menu_language = nullptr;
    CHECK(vmod::menu_language(api).empty());
}

void validates_game_language_codes() {
    for (const auto code : {"eng", "rus", "chi1", "chi2", "finn", "arab", "thai"}) CHECK(vmod::is_language_code(code));
    for (const auto code : {"", "Rus", "russ1", "ru-RU", "../x"}) CHECK(!vmod::is_language_code(code));
}

}

int main() {
    parses_flat_object_with_byte_order_mark_and_escapes();
    rejects_malformed_files_with_line_and_column();
    rejects_text_that_is_not_utf8();
    formats_named_placeholders_in_translation_order();
    translator_falls_back_to_english_file_then_source_text();
    translation_with_different_placeholders_is_ignored();
    loads_every_valid_language_file_from_directory();
    reports_missing_directory();
    loads_partial_language_without_english_and_skips_unusable_entries();
    coverage_lists_missing_and_unknown_translations();
    reads_menu_language_only_from_a_large_enough_table();
    validates_game_language_codes();
    std::puts("localization tests passed");
}