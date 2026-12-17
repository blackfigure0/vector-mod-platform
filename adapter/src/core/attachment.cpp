#include <vector/attachment.hpp>

#include <algorithm>
#include <stdexcept>

namespace vector_platform {

std::wstring channel_name(std::wstring_view token) {
    if (token.size() != 32 || !std::ranges::all_of(token, [](wchar_t letter) {
            return (letter >= L'0' && letter <= L'9') || (letter >= L'a' && letter <= L'f');
        })) {
        throw std::invalid_argument("Invalid Vector Platform session token");
    }
    return L"Local\\VectorPlatform-" + std::wstring(token);
}

uint64_t channel_session(std::wstring_view token) {
    const auto name = channel_name(token);
    const auto session = std::stoull(name.substr(name.size() - 32, 16), nullptr, 16);
    if (!session) {
        throw std::invalid_argument("Empty Vector Platform session");
    }
    return session;
}

std::wstring report_name(uint32_t pid) {
    return L"Local\\VectorPlatform-Bootstrap-" + std::to_wstring(pid);
}

}