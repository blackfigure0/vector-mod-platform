#pragma once

#include <windows.h>
#include <climits>
#include <optional>
#include <string>
#include <string_view>

namespace vmod::windows {

inline std::optional<std::wstring> utf16(std::string_view text) {
    if (text.empty()) return std::wstring{};
    if (text.size() > INT_MAX) return {};
    const auto length = static_cast<int>(text.size());
    const auto size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (!size) return {};
    std::wstring result(size, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, result.data(), size) != size) return {};
    return result;
}

inline std::optional<std::string> utf8(std::wstring_view text) {
    if (text.empty()) return std::string{};
    if (text.size() > INT_MAX) return {};
    const auto length = static_cast<int>(text.size());
    const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (!size) return {};
    std::string result(size, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, result.data(), size, nullptr, nullptr) != size)
        return {};
    return result;
}

}