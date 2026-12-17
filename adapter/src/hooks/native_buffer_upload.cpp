#include "native_buffer_upload.hpp"
#include "call_site.hpp"
#include "core/game.hpp"
#include "thread_pause.hpp"

#include <array>
#include <atomic>
#include <stdexcept>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address mirror_update_call = 0x1CF4D5;
constexpr Address mirror_update = 0x1D5731;
constexpr Address upload_call = 0x1CF4E4;
constexpr Address upload_original = 0x1F17B0;
constexpr Address release_storage_call = 0x1D571C;
constexpr Address release_storage = 0x1F1AA0;
constexpr Address owns_storage_field = 0;
constexpr Address storage_field = 4;

using UpdateMirror = void (__thiscall*)(Address, intptr_t, const void*, uint32_t);
using UploadBuffer = void (__cdecl*)(uint32_t, intptr_t, const void*, uint32_t);
using ReleaseStorage = void (__cdecl*)(Address);

UpdateMirror original_mirror_update{};
UploadBuffer original_upload{};
ReleaseStorage original_release_storage{};
std::atomic<bool> installed = false;
thread_local Address retired_storage{};

struct MirrorStorage {
    bool owned;
    Address data;
};

std::optional<MirrorStorage> mirror_storage(Address buffer) noexcept {
    const auto owned = read_value<uint8_t>(buffer + owns_storage_field);
    const auto data = read_value(buffer + storage_field);
    if (!owned || !data) return {};
    return MirrorStorage{*owned != 0, *data};
}

bool engine_replaced_owned_storage(MirrorStorage previous, MirrorStorage replacement) noexcept {
    return previous.owned && previous.data && replacement.owned && replacement.data != previous.data;
}

class RetiredBufferStorage final {
public:
    RetiredBufferStorage() noexcept : pointer_(std::exchange(retired_storage, 0)) {}
    ~RetiredBufferStorage() { if (pointer_) original_release_storage(pointer_); }
    RetiredBufferStorage(const RetiredBufferStorage&) = delete;
    RetiredBufferStorage& operator=(const RetiredBufferStorage&) = delete;

private:
    Address pointer_;
};

void __fastcall update_buffer_mirror(Address buffer, void*, intptr_t bytes, const void* data, uint32_t usage) noexcept {
    const auto previous = mirror_storage(buffer);
    original_mirror_update(buffer, bytes, data, usage);
    const auto replacement = mirror_storage(buffer);
    if (previous && replacement && engine_replaced_owned_storage(*previous, *replacement)) {
        retired_storage = previous->data;
    }
}

void __cdecl upload_buffer(uint32_t target, intptr_t bytes, const void* data, uint32_t usage) noexcept {
    RetiredBufferStorage previous;
    original_upload(target, bytes, data, usage);
}

}

void install_native_buffer_upload_repair(uintptr_t image) {
    auto upload = ImagePatch::call(image + upload_call, image + upload_original, reinterpret_cast<Address>(upload_buffer));
    auto mirror = ImagePatch::call(image + mirror_update_call, image + mirror_update, reinterpret_cast<Address>(update_buffer_mirror));
    if (installed.load()) {
        if (!upload.matches(true) || !mirror.matches(true)) {
            throw std::runtime_error("Vector's installed buffer-storage ownership repair was changed");
        }
        return;
    }
    constexpr std::array<uint8_t, 10> update_prefix{0x55,0x8B,0xEC,0x83,0xEC,0x10,0x56,0x8B,0xF1,0x57};
    const auto release = ImagePatch::call(image + release_storage_call, image + release_storage, image + release_storage);
    const std::array sites{image + upload_call, image + mirror_update_call};
    ThreadPause pause(sites);
    if (!upload.matches(false) || !mirror.matches(false) || !release.matches(false)
        || get<std::array<uint8_t, 10>>(image + mirror_update) != update_prefix) {
        throw std::runtime_error("Vector's buffer-storage operations do not match the supported image");
    }
    original_mirror_update = reinterpret_cast<UpdateMirror>(image + mirror_update);
    original_upload = reinterpret_cast<UploadBuffer>(image + upload_original);
    original_release_storage = reinterpret_cast<ReleaseStorage>(image + release_storage);
    if (!upload.replace(true) || !mirror.replace(true)) {
        const auto restored_mirror = mirror.matches(false) || mirror.replace(false);
        const auto restored_upload = upload.matches(false) || upload.replace(false);
        if (!restored_mirror || !restored_upload) __fastfail(FAST_FAIL_FATAL_APP_EXIT);
        throw std::runtime_error("Cannot install Vector's buffer-storage ownership repair");
    }
    installed.store(true);
}

}