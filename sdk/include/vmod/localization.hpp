#ifndef VMOD_LOCALIZATION_HPP
#define VMOD_LOCALIZATION_HPP

#include <vmod/sdk.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace vmod {

using TranslationTable = std::map<std::string, std::string, std::less<>>;

struct TextArgument {
    std::string_view name;
    std::string_view value;
};

struct TranslationParseResult {
    std::optional<TranslationTable> table;
    std::string error;
};

namespace localization_detail {

class FlatJsonObjectParser final {
public:
    explicit FlatJsonObjectParser(std::string_view text) noexcept : text_(text) {}

    TranslationParseResult parse() {
        skip_byte_order_mark();
        TranslationTable table;
        skip_whitespace();
        if (!consume('{')) return failure("expected '{' at the start of the file");
        skip_whitespace();
        if (consume('}')) return finish(std::move(table));
        while (true) {
            skip_whitespace();
            auto key = parse_string("expected a text key in quotes");
            if (!key) return failure(error_);
            skip_whitespace();
            if (!consume(':')) return failure("expected ':' after a text key");
            skip_whitespace();
            auto value = parse_string("expected a text value in quotes");
            if (!value) return failure(error_);
            if (!table.emplace(std::move(*key), std::move(*value)).second) return failure("duplicate text key");
            skip_whitespace();
            if (consume('}')) return finish(std::move(table));
            if (!consume(',')) return failure("expected ',' or '}' after a text value");
        }
    }

private:
    static constexpr std::string_view byte_order_mark = "\xEF\xBB\xBF";
    static constexpr char32_t maximum_code_point = 0x10FFFF;
    static constexpr char32_t first_high_surrogate = 0xD800;
    static constexpr char32_t first_low_surrogate = 0xDC00;
    static constexpr char32_t last_surrogate = 0xDFFF;

    void skip_byte_order_mark() noexcept {
        if (text_.starts_with(byte_order_mark)) position_ = byte_order_mark.size();
    }

    void skip_whitespace() noexcept {
        while (position_ < text_.size()) {
            const auto character = text_[position_];
            if (character != ' ' && character != '\t' && character != '\n' && character != '\r') return;
            ++position_;
        }
    }

    bool consume(char expected) noexcept {
        if (position_ >= text_.size() || text_[position_] != expected) return false;
        ++position_;
        return true;
    }

    TranslationParseResult finish(TranslationTable table) {
        skip_whitespace();
        if (position_ != text_.size()) return failure("unexpected text after the closing '}'");
        return {std::move(table), {}};
    }

    TranslationParseResult failure(std::string_view reason) const {
        std::size_t line = 1;
        std::size_t column = 1;
        for (std::size_t index = 0; index < position_ && index < text_.size(); ++index) {
            if (text_[index] == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
        }
        return {std::nullopt, std::string(reason) + " (line " + std::to_string(line) + ", column " + std::to_string(column) + ")"};
    }

    std::optional<std::string> parse_string(std::string_view missing_quote_error) {
        if (!consume('"')) {
            error_ = missing_quote_error;
            return std::nullopt;
        }
        std::string result;
        while (position_ < text_.size()) {
            const auto byte = static_cast<unsigned char>(text_[position_]);
            if (byte == '"') {
                ++position_;
                return result;
            }
            if (byte < 0x20) {
                error_ = "line breaks and control characters must be escaped, for example \\n";
                return std::nullopt;
            }
            if (byte == '\\') {
                if (!append_escape(result)) return std::nullopt;
                continue;
            }
            if (!append_utf8_sequence(result)) return std::nullopt;
        }
        error_ = "text is missing its closing quote";
        return std::nullopt;
    }

    bool append_escape(std::string& result) {
        ++position_;
        if (position_ >= text_.size()) {
            error_ = "incomplete escape sequence";
            return false;
        }
        const auto escape = text_[position_++];
        switch (escape) {
        case '"': result += '"'; return true;
        case '\\': result += '\\'; return true;
        case '/': result += '/'; return true;
        case 'b': result += '\b'; return true;
        case 'f': result += '\f'; return true;
        case 'n': result += '\n'; return true;
        case 'r': result += '\r'; return true;
        case 't': result += '\t'; return true;
        case 'u': return append_unicode_escape(result);
        default:
            error_ = "unknown escape sequence";
            return false;
        }
    }

    std::optional<char32_t> parse_hex_quad() noexcept {
        if (text_.size() - position_ < 4) return std::nullopt;
        char32_t value = 0;
        for (std::size_t index = 0; index < 4; ++index) {
            const auto digit = text_[position_ + index];
            value <<= 4;
            if (digit >= '0' && digit <= '9') value |= static_cast<char32_t>(digit - '0');
            else if (digit >= 'a' && digit <= 'f') value |= static_cast<char32_t>(digit - 'a' + 10);
            else if (digit >= 'A' && digit <= 'F') value |= static_cast<char32_t>(digit - 'A' + 10);
            else return std::nullopt;
        }
        position_ += 4;
        return value;
    }

    bool append_unicode_escape(std::string& result) {
        const auto first = parse_hex_quad();
        if (!first) {
            error_ = "\\u must be followed by four hexadecimal digits";
            return false;
        }
        auto code_point = *first;
        if (code_point >= first_low_surrogate && code_point <= last_surrogate) {
            error_ = "unpaired UTF-16 surrogate in \\u escape";
            return false;
        }
        if (code_point >= first_high_surrogate && code_point < first_low_surrogate) {
            const auto has_pair = text_.substr(position_).starts_with("\\u");
            if (has_pair) position_ += 2;
            const auto second = has_pair ? parse_hex_quad() : std::nullopt;
            if (!second || *second < first_low_surrogate || *second > last_surrogate) {
                error_ = "unpaired UTF-16 surrogate in \\u escape";
                return false;
            }
            code_point = 0x10000 + ((code_point - first_high_surrogate) << 10) + (*second - first_low_surrogate);
        }
        append_code_point(result, code_point);
        return true;
    }

    static void append_code_point(std::string& result, char32_t code_point) {
        if (code_point < 0x80) {
            result += static_cast<char>(code_point);
        } else if (code_point < 0x800) {
            result += static_cast<char>(0xC0 | (code_point >> 6));
            result += static_cast<char>(0x80 | (code_point & 0x3F));
        } else if (code_point < 0x10000) {
            result += static_cast<char>(0xE0 | (code_point >> 12));
            result += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
            result += static_cast<char>(0x80 | (code_point & 0x3F));
        } else {
            result += static_cast<char>(0xF0 | (code_point >> 18));
            result += static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
            result += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
            result += static_cast<char>(0x80 | (code_point & 0x3F));
        }
    }

    bool append_utf8_sequence(std::string& result) {
        const auto lead = static_cast<unsigned char>(text_[position_]);
        std::size_t length = 1;
        char32_t code_point = lead;
        char32_t minimum = 0;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            code_point = lead & 0x1F;
            minimum = 0x80;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            code_point = lead & 0x0F;
            minimum = 0x800;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            code_point = lead & 0x07;
            minimum = 0x10000;
        } else if (lead >= 0x80) {
            error_ = "the file is not valid UTF-8; save it with UTF-8 encoding";
            return false;
        }
        if (text_.size() - position_ < length) {
            error_ = "the file is not valid UTF-8; save it with UTF-8 encoding";
            return false;
        }
        for (std::size_t index = 1; index < length; ++index) {
            const auto continuation = static_cast<unsigned char>(text_[position_ + index]);
            if ((continuation & 0xC0) != 0x80) {
                error_ = "the file is not valid UTF-8; save it with UTF-8 encoding";
                return false;
            }
            code_point = (code_point << 6) | (continuation & 0x3F);
        }
        if (code_point < minimum || code_point > maximum_code_point
            || (code_point >= first_high_surrogate && code_point <= last_surrogate)) {
            error_ = "the file is not valid UTF-8; save it with UTF-8 encoding";
            return false;
        }
        result.append(text_.substr(position_, length));
        position_ += length;
        return true;
    }

    std::string_view text_;
    std::size_t position_ = 0;
    std::string error_;
};

inline bool is_placeholder_character(char character) noexcept {
    return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || character == '_';
}

template<class Visitor>
void visit_text_parts(std::string_view text, Visitor&& visitor) {
    std::size_t literal_start = 0;
    std::size_t position = 0;
    while (position < text.size()) {
        if (text[position] != '{') {
            ++position;
            continue;
        }
        auto end = position + 1;
        while (end < text.size() && is_placeholder_character(text[end])) ++end;
        if (end == position + 1 || end >= text.size() || text[end] != '}') {
            ++position;
            continue;
        }
        visitor(text.substr(literal_start, position - literal_start), false);
        visitor(text.substr(position + 1, end - position - 1), true);
        position = end + 1;
        literal_start = position;
    }
    visitor(text.substr(literal_start), false);
}

}

inline TranslationParseResult parse_translations(std::string_view json) {
    return localization_detail::FlatJsonObjectParser(json).parse();
}

inline std::vector<std::string> placeholder_names(std::string_view text) {
    std::vector<std::string> names;
    localization_detail::visit_text_parts(text, [&](std::string_view part, bool placeholder) {
        if (placeholder) names.emplace_back(part);
    });
    std::ranges::sort(names);
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

inline std::string format_text(std::string_view pattern, std::initializer_list<TextArgument> arguments) {
    std::string result;
    result.reserve(pattern.size());
    localization_detail::visit_text_parts(pattern, [&](std::string_view part, bool placeholder) {
        if (!placeholder) {
            result += part;
            return;
        }
        const auto argument = std::ranges::find(arguments, part, &TextArgument::name);
        if (argument == arguments.end()) {
            result += '{';
            result += part;
            result += '}';
        } else {
            result += argument->value;
        }
    });
    return result;
}

inline bool is_language_code(std::string_view code) noexcept {
    constexpr std::size_t maximum_length = 4;
    return !code.empty() && code.size() <= maximum_length && std::ranges::all_of(code, [](char character) {
        return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9');
    });
}

class Localization final {
public:
    static constexpr std::string_view source_language = "eng";
    static constexpr std::string_view file_extension = ".json";
    static constexpr std::uintmax_t maximum_file_size = 1024 * 1024;
    static constexpr std::size_t maximum_translation_size = 256;

    void add_language(std::string language, TranslationTable table, std::vector<std::string>& problems) {
        for (auto entry = table.begin(); entry != table.end();) {
            const auto issue = translation_issue(entry->first, entry->second);
            if (issue.empty()) {
                ++entry;
                continue;
            }
            problems.push_back(language + std::string(file_extension) + ": ignored \"" + entry->first
                + "\" because " + std::string(issue));
            entry = table.erase(entry);
        }
        languages_.insert_or_assign(std::move(language), std::move(table));
    }

    [[nodiscard]] const TranslationTable* find_language(std::string_view language) const noexcept {
        const auto table = languages_.find(language);
        return table == languages_.end() ? nullptr : &table->second;
    }

    [[nodiscard]] std::vector<std::string> language_codes() const {
        std::vector<std::string> codes;
        codes.reserve(languages_.size());
        for (const auto& [code, table] : languages_) codes.push_back(code);
        return codes;
    }

    static Localization load_directory(const std::filesystem::path& directory, std::vector<std::string>& problems) {
        Localization localization;
        std::error_code error;
        std::vector<std::filesystem::path> paths;
        for (std::filesystem::directory_iterator file(directory, error), end; !error && file != end; file.increment(error)) {
            std::error_code type_error;
            if (file->path().extension() == file_extension
                && std::filesystem::is_regular_file(file->symlink_status(type_error))) {
                paths.push_back(file->path());
            }
        }
        if (error) {
            problems.push_back("could not read the locale directory: " + error.message());
            return localization;
        }
        std::ranges::sort(paths);
        for (const auto& path : paths) localization.load_file(path, problems);
        return localization;
    }

private:
    static std::string_view translation_issue(std::string_view key, std::string_view value) {
        if (key.empty() || key.find('\0') != std::string_view::npos) return "the key must contain usable text";
        if (value.find_first_not_of(" \r\n\t\f\v") == std::string_view::npos
            || value.find('\0') != std::string_view::npos) return "the translation must contain usable text";
        if (value.size() > maximum_translation_size) return "the translation exceeds 256 UTF-8 bytes";
        if (placeholder_names(key) != placeholder_names(value)) return "the translation must use the same {placeholders}";
        return {};
    }

    void load_file(const std::filesystem::path& path, std::vector<std::string>& problems) {
        const auto file_name = path.filename().u8string();
        const std::string display_name(file_name.begin(), file_name.end());
        const auto stem = path.stem().u8string();
        const std::string language(stem.begin(), stem.end());
        if (!is_language_code(language)) {
            problems.push_back(display_name + ": ignored because the file name must be a game language code such as rus.json");
            return;
        }
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error || size > maximum_file_size) {
            problems.push_back(display_name + ": ignored because the file cannot be read or is larger than 1 MiB");
            return;
        }
        std::ifstream stream(path, std::ios::binary);
        std::string content(static_cast<std::size_t>(size), '\0');
        if (!stream.read(content.data(), static_cast<std::streamsize>(content.size()))
            || stream.peek() != std::char_traits<char>::eof() || stream.bad()) {
            problems.push_back(display_name + ": ignored because the file cannot be read at its recorded size");
            return;
        }
        auto parsed = parse_translations(content);
        if (!parsed.table) {
            problems.push_back(display_name + ": ignored because " + parsed.error);
            return;
        }
        add_language(language, std::move(*parsed.table), problems);
    }

    std::map<std::string, TranslationTable, std::less<>> languages_;
};

class Translator final {
public:
    Translator(const Localization& localization, std::string_view language)
        : language_(language),
          selected_(localization.find_language(language)),
          source_(localization.find_language(Localization::source_language)) {}
    Translator(const Localization&&, std::string_view) = delete;

    [[nodiscard]] const std::string& language() const noexcept { return language_; }

    [[nodiscard]] std::string text(std::string_view source) const {
        return std::string(pattern(source));
    }

    [[nodiscard]] std::string format(std::string_view source, std::initializer_list<TextArgument> arguments) const {
        return format_text(pattern(source), arguments);
    }

private:
    [[nodiscard]] std::string_view pattern(std::string_view source) const noexcept {
        for (const auto* table : {selected_, source_}) {
            if (!table) continue;
            const auto entry = table->find(source);
            if (entry != table->end()) return entry->second;
        }
        return source;
    }

    std::string language_;
    const TranslationTable* selected_;
    const TranslationTable* source_;
};

struct LanguageCoverage {
    std::vector<std::string> missing;
    std::vector<std::string> unknown;
};

inline LanguageCoverage language_coverage(const Localization& localization, std::string_view language) {
    LanguageCoverage coverage;
    const auto* source = localization.find_language(Localization::source_language);
    const auto* translation = localization.find_language(language);
    static const TranslationTable empty;
    if (!source) source = &empty;
    if (!translation) translation = &empty;
    for (const auto& [key, text] : *source) {
        if (!translation->contains(key)) coverage.missing.push_back(key);
    }
    for (const auto& [key, text] : *translation) {
        if (!source->contains(key)) coverage.unknown.push_back(key);
    }
    return coverage;
}

inline std::string menu_language(const vmod_api& api) {
    std::array<char, 5> code{};
    const bool has_language_query = api.abi_version == VMOD_ABI_VERSION
        && api.size >= offsetof(vmod_api, get_menu_language) + sizeof(api.get_menu_language) && api.get_menu_language;
    if (!has_language_query || api.get_menu_language(api.context, code.data()) != VMOD_OK) return {};
    code.back() = '\0';
    return std::string(code.data());
}

namespace localization_detail {

inline std::optional<std::filesystem::path> resolve_resource(const vmod_api& api, std::string_view resource) {
    constexpr std::uint32_t maximum_path_size = 32768;
    std::uint32_t size = 0;
    if (!api.resource_path || api.resource_path(api.context, view(resource), nullptr, 0, &size) != VMOD_BUFFER_TOO_SMALL
        || size == 0 || size > maximum_path_size) return std::nullopt;
    std::u8string path(size, u8'\0');
    if (api.resource_path(api.context, view(resource), reinterpret_cast<char*>(path.data()), size, &size) != VMOD_OK
        || size != path.size() || path.find(u8'\0') != path.size() - 1) return std::nullopt;
    path.pop_back();
    if (path.empty()) return std::nullopt;
    return std::filesystem::path(path);
}

}

inline Localization load_localization(const vmod_api& api, std::string_view directory = "locales") noexcept {
    if (api.abi_version != VMOD_ABI_VERSION
        || api.size < offsetof(vmod_api, resource_path) + sizeof(api.resource_path)) return {};
    try {
        const auto prefix = std::string(directory) + "/";
        const auto source_file = prefix + std::string(Localization::source_language) + std::string(Localization::file_extension);
        auto anchor = localization_detail::resolve_resource(api, prefix + "README.md");
        if (!anchor) anchor = localization_detail::resolve_resource(api, source_file);
        std::vector<std::string> problems;
        Localization localization;
        if (anchor) {
            localization = Localization::load_directory(anchor->parent_path(), problems);
        } else {
            problems.push_back(prefix + "README.md and " + source_file + " could not be resolved; built-in English text is used");
        }
        if (api.log) {
            for (const auto& problem : problems) {
                const auto message = "Localization: " + problem;
                api.log(api.context, view(message));
            }
        }
        return localization;
    } catch (...) {
        if (api.log) api.log(api.context, view("Localization: locale files could not be loaded; built-in English text is used"));
        return {};
    }
}

}

#endif