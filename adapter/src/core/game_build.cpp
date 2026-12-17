#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

#include <vector/game_build.hpp>

#include <array>
#include <cwctype>
#include <fstream>
#include <stdexcept>
#include <string>

namespace vector_platform {
namespace {

class Sha256 final {
public:
    Sha256() {
        if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) {
            throw std::runtime_error("Cannot open the SHA-256 provider");
        }
        if (BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
            throw std::runtime_error("Cannot initialize SHA-256");
        }
    }
    ~Sha256() {
        BCryptDestroyHash(hash_);
        BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    std::string file(const std::filesystem::path& path) {
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            throw std::runtime_error("Cannot open selected Vector installation");
        }
        std::array<UCHAR, 32 * 1024> buffer{};
        while (input) {
            input.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
            update(buffer.data(), static_cast<ULONG>(input.gcount()));
        }
        if (!input.eof()) {
            throw std::runtime_error("Cannot read the complete Vector image");
        }
        return finish();
    }

    void update(const void* bytes, ULONG size) {
        const auto* data = static_cast<const UCHAR*>(bytes);
        if (BCryptHashData(hash_, const_cast<UCHAR*>(data), size, 0) < 0) {
            throw std::runtime_error("Cannot hash Vector installation data");
        }
    }

    std::string finish() {
        std::array<UCHAR, 32> digest{};
        if (BCryptFinishHash(hash_, digest.data(), digest.size(), 0) < 0) {
            throw std::runtime_error("Cannot finish the Vector image hash");
        }
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        for (const auto byte : digest) {
            result.push_back(hex[byte >> 4]);
            result.push_back(hex[byte & 15]);
        }
        return result;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
};

}

GameInstallation verify_game(const std::filesystem::path& executable) {
    constexpr auto supported_exe = "3f502843db7e9e9ebb74aefb9bd9efbb687b486f28c5cb96200c99c9c4f8047e";
    constexpr auto supported_image = "1afce13b13b8083682a99f5cfaf01a43b100f7ff56b4f8b6176a799624d3346e";
    const auto path = std::filesystem::canonical(executable);
    auto filename = path.filename().wstring();
    for (auto& character : filename) {
        character = static_cast<wchar_t>(std::towlower(character));
    }
    auto image = path.parent_path() / "Vector.s86";
    if (filename != L"vector.exe" || Sha256{}.file(path) != supported_exe
        || Sha256{}.file(image) != supported_image) {
        throw std::runtime_error("Unsupported Vector build (Vector.exe or Vector.s86 SHA-256 mismatch)");
    }
    return {path, std::move(image)};
}

std::string installation_key(const std::filesystem::path& image) {
    const auto path = std::filesystem::canonical(image).wstring();
    const auto length = static_cast<int>(path.size());
    const auto count = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.data(), length,
                                     nullptr, 0, nullptr, nullptr, 0);
    if (!count) {
        throw std::runtime_error("Cannot normalize the Vector image path");
    }
    std::wstring normalized(count, L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.data(), length,
                       normalized.data(), count, nullptr, nullptr, 0)) {
        throw std::runtime_error("Cannot normalize the Vector image path");
    }
    Sha256 hash;
    hash.update(normalized.data(), static_cast<ULONG>(normalized.size() * sizeof(wchar_t)));
    return hash.finish();
}

}