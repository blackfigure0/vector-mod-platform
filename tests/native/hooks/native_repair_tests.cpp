#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "hooks/native_buffer_upload.hpp"
#include "core/game.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>
#include <objbase.h>
#include <tlhelp32.h>
#include <winternl.h>
#include "hooks/native_music_player.hpp"
#include <chrono>
#include "hooks/call_site.hpp"

#define CHECK(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

using namespace vector_platform::game;

struct Buffer {
    uint32_t owned;
    Address data;
    uint32_t bytes;
    uint32_t usage;
    uint32_t target;
};
static_assert(offsetof(Buffer, data) == 4);

Address image{};
Address next_storage{};
bool next_owned = true;
void* unreadable_replacement_page{};
DWORD replacement_page_protection{};
std::vector<Address> released;
Buffer* nested_buffer{};
bool nested_requested = false;
unsigned uploads{};
intptr_t expected_upload_bytes = 16;

using Update = void (__thiscall*)(Address, intptr_t, const void*, uint32_t);
using Upload = void (__cdecl*)(uint32_t, intptr_t, const void*, uint32_t);

template<class Function>
Function call_target(Address offset) {
    const auto site = image + offset;
    return reinterpret_cast<Function>(site + 5 + get<Address>(site + 1));
}

void execute_upload(Buffer& buffer, Address source, intptr_t bytes = 16) {
    call_target<Update>(0x1CF4D5)(reinterpret_cast<Address>(&buffer), bytes, reinterpret_cast<void*>(source), 0x88E8);
    call_target<Upload>(0x1CF4E4)(0x8892, bytes, reinterpret_cast<void*>(source), 0x88E8);
}

void __fastcall update_mirror(Address address, void*, intptr_t bytes, const void*, uint32_t usage) {
    auto& buffer = *reinterpret_cast<Buffer*>(address);
    buffer.owned = next_owned;
    buffer.data = next_storage;
    buffer.bytes = static_cast<uint32_t>(bytes);
    buffer.usage = usage;
    if (unreadable_replacement_page) {
        CHECK(VirtualProtect(unreadable_replacement_page, 1, PAGE_NOACCESS, &replacement_page_protection));
    }
}

void __cdecl release_storage(Address pointer) {
    CHECK(std::ranges::find(released, pointer) == released.end());
    released.push_back(pointer);
}

void __cdecl upload(uint32_t target, intptr_t bytes, const void* source, uint32_t usage) {
    CHECK(target == 0x8892 && bytes == expected_upload_bytes && usage == 0x88E8);
    CHECK(std::ranges::find(released, reinterpret_cast<Address>(source)) == released.end());
    ++uploads;
    if (nested_requested) {
        nested_requested = false;
        next_storage = 0x6000;
        execute_upload(*nested_buffer, nested_buffer->data);
        CHECK(std::ranges::find(released, reinterpret_cast<Address>(source)) == released.end());
    }
}

class Image final {
public:
    Image() : base(reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))) {
        CHECK(base);
        image = base;
        call(0x1CF4D5, base + 0x1D5731);
        call(0x1CF4E4, base + 0x1F17B0);
        call(0x1D571C, base + 0x1F1AA0);
        constexpr std::array<uint8_t, 15> prefix{0x55,0x8B,0xEC,0x83,0xEC,0x10,0x56,0x8B,0xF1,0x57,
                                               0x5F,0x5E,0x8B,0xE5,0x5D};
        std::memcpy(reinterpret_cast<void*>(base + 0x1D5731), prefix.data(), prefix.size());
        jump(0x1D5731 + prefix.size(), reinterpret_cast<Address>(update_mirror));
        jump(0x1F17B0, reinterpret_cast<Address>(upload));
        jump(0x1F1AA0, reinterpret_cast<Address>(release_storage));
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(base), 0x300000);
    }
    ~Image() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    void call(Address offset, Address target) { branch(offset, target, 0xE8); }
    void jump(Address offset, Address target) { branch(offset, target, 0xE9); }
    const Address base;

private:
    void branch(Address offset, Address target, uint8_t opcode) {
        const auto address = base + offset;
        const auto distance = target - (address + 5);
        *reinterpret_cast<uint8_t*>(address) = opcode;
        std::memcpy(reinterpret_cast<void*>(address + 1), &distance, 4);
    }
};

bool installation_is_rejected(Address image_base) {
    try { install_native_buffer_upload_repair(image_base); }
    catch (const std::runtime_error&) { return true; }
    return false;
}

void owned_storage_survives_upload_and_is_released_once() {
    released.clear();
    Buffer buffer{1, 0x1000, 0, 0, 0};
    next_storage = 0x2000;
    next_owned = true;
    execute_upload(buffer, buffer.data);
    CHECK(buffer.data == 0x2000 && buffer.owned);
    CHECK(released == std::vector<Address>{0x1000});
}

void borrowed_storage_is_not_freed() {
    released.clear();
    Buffer buffer{0, 0x3000, 0, 0, 0};
    next_storage = 0x4000;
    next_owned = true;
    execute_upload(buffer, buffer.data);
    CHECK(released.empty() && buffer.data == 0x4000);
}

void borrowed_replacement_keeps_previous_owned_storage_alive() {
    std::array<uint8_t, 32> previous_storage{};
    for (size_t index = 0; index < previous_storage.size(); ++index) previous_storage[index] = static_cast<uint8_t>(index);
    const auto previous = reinterpret_cast<Address>(previous_storage.data());
    for (const auto borrowed : {previous, previous + 4, previous + previous_storage.size() - 1, Address{0x14000}}) {
        released.clear();
        Buffer buffer{1, previous, static_cast<uint32_t>(previous_storage.size()), 0, 0};
        next_storage = borrowed;
        next_owned = false;
        execute_upload(buffer, borrowed);
        CHECK(released.empty());
        CHECK(!buffer.owned && buffer.data == borrowed);
        next_storage = 0x15000;
        next_owned = true;
        execute_upload(buffer, 0x15000);
        CHECK(released.empty() && buffer.owned && buffer.data == 0x15000);
    }
    CHECK(previous_storage[4] == 4 && previous_storage.back() == previous_storage.size() - 1);
}

void unreadable_replacement_does_not_retire_storage() {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    auto* const storage = static_cast<std::byte*>(VirtualAlloc(nullptr, 2 * system.dwPageSize,
                                                               MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    CHECK(storage);
    auto* const buffer = new (storage + system.dwPageSize - offsetof(Buffer, data)) Buffer{1, 0x16000, 16, 0, 0};
    released.clear();
    next_owned = true;
    next_storage = buffer->data;
    unreadable_replacement_page = storage + system.dwPageSize;
    execute_upload(*buffer, buffer->data);
    CHECK(released.empty());
    DWORD ignored{};
    CHECK(VirtualProtect(unreadable_replacement_page, 1, replacement_page_protection, &ignored));
    unreadable_replacement_page = nullptr;
    CHECK(buffer->owned && buffer->data == next_storage);
    CHECK(VirtualFree(storage, 0, MEM_RELEASE));
}

void nested_uploads_keep_separate_retired_storage() {
    released.clear();
    Buffer outer{1, 0x9000, 0, 0, 0};
    Buffer inner{1, 0x5000, 0, 0, 0};
    nested_buffer = &inner;
    nested_requested = true;
    next_storage = 0xA000;
    next_owned = true;
    execute_upload(outer, outer.data);
    CHECK((released == std::vector<Address>{0x5000,0x9000}));
}

void empty_buffers_do_not_release_null_storage() {
    released.clear();
    Buffer buffer{1, 0, 0, 0, 0};
    next_storage = 0xB000;
    next_owned = true;
    execute_upload(buffer, 0);
    CHECK(released.empty() && buffer.data == 0xB000);
    expected_upload_bytes = 0;
    next_storage = 0;
    execute_upload(buffer, 0, 0);
    CHECK(released == std::vector<Address>{0xB000});
    CHECK(buffer.data == 0 && buffer.bytes == 0);
    expected_upload_bytes = 16;
}

void failed_engine_allocation_releases_retired_storage_after_upload() {
    released.clear();
    Buffer buffer{1, 0xC000, 16, 0, 0};
    next_storage = 0;
    next_owned = true;
    execute_upload(buffer, buffer.data);
    CHECK(buffer.owned && buffer.data == 0);
    CHECK(released == std::vector<Address>{0xC000});
    next_storage = 0xD000;
    execute_upload(buffer, 0xE000);
    CHECK(buffer.owned && buffer.data == 0xD000);
    CHECK(released == std::vector<Address>{0xC000});
}

void thread_interleaving_preserves_each_pending_owner() {
    released.clear();
    Buffer outer{1, 0x10000, 16, 0, 0};
    next_storage = 0x11000;
    next_owned = true;
    call_target<Update>(0x1CF4D5)(reinterpret_cast<Address>(&outer), 16,
                                reinterpret_cast<void*>(outer.data), 0x88E8);
    std::thread other([] {
        Buffer inner{1, 0x12000, 16, 0, 0};
        next_storage = 0x13000;
        execute_upload(inner, inner.data);
        CHECK(released == std::vector<Address>{0x12000});
    });
    other.join();
    call_target<Upload>(0x1CF4E4)(0x8892, 16, reinterpret_cast<void*>(0x10000), 0x88E8);
    CHECK((released == std::vector<Address>{0x12000, 0x10000}));
}

void foreign_call_sites_are_rejected_without_changes(Image& fixture) {
    fixture.call(0x1CF4E4, reinterpret_cast<Address>(upload));
    CHECK(installation_is_rejected(fixture.base));
    CHECK(reinterpret_cast<Address>(call_target<Upload>(0x1CF4E4)) == reinterpret_cast<Address>(upload));
    fixture.call(0x1CF4E4, fixture.base + 0x1F17B0);
    fixture.call(0x1D571C, reinterpret_cast<Address>(release_storage));
    CHECK(installation_is_rejected(fixture.base));
    CHECK(reinterpret_cast<Address>(call_target<Update>(0x1CF4D5)) == fixture.base + 0x1D5731);
    CHECK(reinterpret_cast<Address>(call_target<Upload>(0x1CF4E4)) == fixture.base + 0x1F17B0);
    fixture.call(0x1D571C, fixture.base + 0x1F1AA0);
    auto* prefix = reinterpret_cast<uint8_t*>(fixture.base + 0x1D5731);
    *prefix = 0x90;
    CHECK(installation_is_rejected(fixture.base));
    CHECK(reinterpret_cast<Address>(call_target<Update>(0x1CF4D5)) == fixture.base + 0x1D5731);
    CHECK(reinterpret_cast<Address>(call_target<Upload>(0x1CF4E4)) == fixture.base + 0x1F17B0);
    *prefix = 0x55;
}

void changed_installed_call_sites_are_rejected_without_changes(Image& fixture) {
    const auto installed_mirror = call_target<Update>(0x1CF4D5);
    const auto installed_upload = call_target<Upload>(0x1CF4E4);
    fixture.call(0x1CF4D5, reinterpret_cast<Address>(update_mirror));
    CHECK(installation_is_rejected(fixture.base));
    CHECK(reinterpret_cast<Address>(call_target<Update>(0x1CF4D5)) == reinterpret_cast<Address>(update_mirror));
    fixture.call(0x1CF4D5, reinterpret_cast<Address>(installed_mirror));
    fixture.call(0x1CF4E4, reinterpret_cast<Address>(upload));
    CHECK(installation_is_rejected(fixture.base));
    CHECK(reinterpret_cast<Address>(call_target<Upload>(0x1CF4E4)) == reinterpret_cast<Address>(upload));
    fixture.call(0x1CF4E4, reinterpret_cast<Address>(installed_upload));
}

}

namespace music {
#define CHECK_MUSIC(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

using vector_platform::game::install_native_music_player_repair;

constexpr uintptr_t player_open = 0x53D01;
constexpr uintptr_t player_initialize_call = 0x53D03;
constexpr uintptr_t player_close = 0x541E5;
constexpr uintptr_t initialize_import = 0x90478;
constexpr uintptr_t uninitialize_import = 0x90474;
constexpr size_t image_size = 0x100000;

bool fail_host_initialization = false;
unsigned host_initializations = 0;

HRESULT __stdcall host_initialize(void* reserved) {
    ++host_initializations;
    return fail_host_initialization ? E_FAIL : CoInitialize(reserved);
}

void __stdcall host_uninitialize() { CoUninitialize(); }

class Executable final {
public:
    Executable() : base(reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, image_size, MEM_RESERVE | MEM_COMMIT,
                                                                 PAGE_EXECUTE_READWRITE))) {
        CHECK_MUSIC(base);
        slot(initialize_import, reinterpret_cast<uintptr_t>(host_initialize));
        slot(uninitialize_import, reinterpret_cast<uintptr_t>(host_uninitialize));
        write(player_open, {0x6A, 0x00});
        indirect(player_initialize_call, 0x15, base + initialize_import);
        write(player_initialize_call + 6, {0xC3});
        indirect(player_close, 0x25, base + uninitialize_import);
    }
    ~Executable() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
    Executable(const Executable&) = delete;
    Executable& operator=(const Executable&) = delete;

    HRESULT open_player() const { return reinterpret_cast<HRESULT (__cdecl*)()>(base + player_open)(); }
    void close_player() const { reinterpret_cast<void (__stdcall*)()>(base + player_close)(); }
    uintptr_t operand(uintptr_t offset) const {
        uintptr_t value{};
        std::memcpy(&value, reinterpret_cast<const void*>(base + offset + 2), sizeof(uint32_t));
        return value;
    }
    void indirect(uintptr_t offset, uint8_t form, uintptr_t target_slot) {
        write(offset, {0xFF, form});
        std::memcpy(reinterpret_cast<void*>(base + offset + 2), &target_slot, sizeof(uint32_t));
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(base + offset), 6);
    }

    const uintptr_t base;

private:
    void slot(uintptr_t offset, uintptr_t value) {
        std::memcpy(reinterpret_cast<void*>(base + offset), &value, sizeof(uint32_t));
    }
    void write(uintptr_t offset, std::initializer_list<uint8_t> bytes) {
        std::memcpy(reinterpret_cast<void*>(base + offset), bytes.begin(), bytes.size());
    }
};

bool apartment_initialized() {
    APTTYPE type{};
    APTTYPEQUALIFIER qualifier{};
    return CoGetApartmentType(&type, &qualifier) == S_OK && qualifier != APTTYPEQUALIFIER_IMPLICIT_MTA;
}

template<class Visit>
void for_each_quartz_thread(Visit visit) {
    const auto quartz = GetModuleHandleW(L"quartz.dll");
    if (!quartz) return;
    const auto first = reinterpret_cast<uintptr_t>(quartz);
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    CHECK_MUSIC(snapshot != INVALID_HANDLE_VALUE);
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (auto more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId()) continue;
        const auto thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
        if (!thread) continue;
        uintptr_t start{};
        NtQueryInformationThread(thread, static_cast<THREADINFOCLASS>(9), &start, sizeof(start), nullptr);
        CloseHandle(thread);
        HMODULE owner{};
        if (start && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                        reinterpret_cast<LPCWSTR>(start), &owner)
            && reinterpret_cast<uintptr_t>(owner) == first) {
            visit(entry.th32ThreadID);
        }
    }
    CloseHandle(snapshot);
}

int live_quartz_threads() {
    int count = 0;
    for_each_quartz_thread([&](DWORD) { ++count; });
    return count;
}

int quartz_threads_after_wake() {
    for_each_quartz_thread([](DWORD thread) { PostThreadMessageW(thread, WM_NULL, 0, 0); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (live_quartz_threads() && std::chrono::steady_clock::now() < deadline) Sleep(20);
    return live_quartz_threads();
}

template<class Scenario>
void on_new_thread(Scenario scenario) {
    std::thread worker(scenario);
    worker.join();
}

bool installation_is_rejected(const Executable& executable) {
    try { install_native_music_player_repair(executable.base); }
    catch (const std::runtime_error&) { return true; }
    return false;
}

void unrepaired_player_releases_the_last_apartment_reference(const Executable& executable) {
    on_new_thread([&] {
        CHECK_MUSIC(executable.open_player() == S_OK);
        CHECK_MUSIC(apartment_initialized());
        executable.close_player();
        CHECK_MUSIC(!apartment_initialized());
    });
}

void foreign_player_calls_are_rejected_without_changes(Executable& executable) {
    const auto foreign_slot = executable.base + initialize_import + 0x10;
    executable.indirect(player_initialize_call, 0x15, foreign_slot);
    CHECK_MUSIC(installation_is_rejected(executable));
    CHECK_MUSIC(executable.operand(player_initialize_call) == foreign_slot);
    executable.indirect(player_initialize_call, 0x15, executable.base + initialize_import);
    executable.indirect(player_close, 0x15, executable.base + uninitialize_import);
    CHECK_MUSIC(installation_is_rejected(executable));
    CHECK_MUSIC(executable.operand(player_initialize_call) == executable.base + initialize_import);
    executable.indirect(player_close, 0x25, executable.base + initialize_import);
    CHECK_MUSIC(installation_is_rejected(executable));
    CHECK_MUSIC(executable.operand(player_initialize_call) == executable.base + initialize_import);
    executable.indirect(player_close, 0x25, executable.base + uninitialize_import);
}

void repaired_player_keeps_one_apartment_reference_across_tracks(const Executable& executable) {
    on_new_thread([&] {
        const auto before = host_initializations;
        for (int track = 0; track < 3; ++track) {
            CHECK_MUSIC(executable.open_player() == (track == 0 ? S_OK : S_FALSE));
            executable.close_player();
            CHECK_MUSIC(apartment_initialized());
        }
        CHECK_MUSIC(host_initializations == before + 3);
        CoUninitialize();
        CHECK_MUSIC(!apartment_initialized());
    });
}

void failed_host_initialization_takes_no_reference(const Executable& executable) {
    on_new_thread([&] {
        fail_host_initialization = true;
        CHECK_MUSIC(executable.open_player() == E_FAIL);
        fail_host_initialization = false;
        CHECK_MUSIC(!apartment_initialized());
        CHECK_MUSIC(executable.open_player() == S_OK);
        executable.close_player();
        CHECK_MUSIC(apartment_initialized());
        CoUninitialize();
        CHECK_MUSIC(!apartment_initialized());
    });
}

void multithreaded_apartment_is_not_converted(const Executable& executable) {
    on_new_thread([&] {
        CHECK_MUSIC(CoInitializeEx(nullptr, COINIT_MULTITHREADED) == S_OK);
        CHECK_MUSIC(executable.open_player() == RPC_E_CHANGED_MODE);
        APTTYPE type{};
        APTTYPEQUALIFIER qualifier{};
        CHECK_MUSIC(CoGetApartmentType(&type, &qualifier) == S_OK && type == APTTYPE_MTA);
        CoUninitialize();
        CHECK_MUSIC(!apartment_initialized());
    });
}

void repaired_player_keeps_one_directshow_object_thread(const Executable& executable) {
    on_new_thread([&] {
        CHECK_MUSIC(executable.open_player() == S_OK);
        executable.close_player();
        CoUninitialize();
    });
    CHECK_MUSIC(live_quartz_threads() == 1);
    CHECK_MUSIC(quartz_threads_after_wake() == 1);
}

void changed_installed_call_is_rejected_without_changes(Executable& executable) {
    const auto installed_slot = executable.operand(player_initialize_call);
    executable.indirect(player_initialize_call, 0x15, executable.base + initialize_import);
    CHECK_MUSIC(installation_is_rejected(executable));
    CHECK_MUSIC(executable.operand(player_initialize_call) == executable.base + initialize_import);
    executable.indirect(player_initialize_call, 0x15, installed_slot);
}

}

int run() {
    Executable executable;
    unrepaired_player_releases_the_last_apartment_reference(executable);
    CHECK_MUSIC(live_quartz_threads() == 0);
    foreign_player_calls_are_rejected_without_changes(executable);
    install_native_music_player_repair(executable.base);
    CHECK_MUSIC(executable.operand(player_initialize_call) != executable.base + initialize_import);
    install_native_music_player_repair(executable.base);
    repaired_player_keeps_one_apartment_reference_across_tracks(executable);
    failed_host_initialization_takes_no_reference(executable);
    multithreaded_apartment_is_not_converted(executable);
    repaired_player_keeps_one_directshow_object_thread(executable);
    changed_installed_call_is_rejected_without_changes(executable);
    std::puts("native music player tests passed");
    return EXIT_SUCCESS;
}
}

namespace calls {


int run() {
    using vector_platform::game::CallSite;
    auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!page) {
        return 1;
    }
    constexpr std::array<uint8_t, 5> original{0xE8, 0xFB, 0, 0, 0};
    constexpr std::array<uint8_t, 5> replacement{0xE8, 0xFB, 0x01, 0, 0};
    constexpr std::array<uint8_t, 5> foreign{0xEB, 0x03, 0x90, 0x90, 0x90};
    const auto address = reinterpret_cast<uintptr_t>(page);
    CallSite site(address, address + 0x100, address + 0x200);
    std::memcpy(page, original.data(), original.size());
    DWORD protection = 0;
    bool passed = VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &protection)
        && site.current() && site.install() && std::memcmp(page, replacement.data(), replacement.size()) == 0
        && !site.install() && site.restore() && site.current() && site.restore();

    if (passed) {
        VirtualProtect(page, 4096, PAGE_READWRITE, &protection);
        std::memcpy(page, foreign.data(), foreign.size());
        VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &protection);
        passed = !site.install() && !site.restore() && std::memcmp(page, foreign.data(), foreign.size()) == 0;
    }
    VirtualFree(page, 0, MEM_RELEASE);
    if (!passed) {
        std::fputs("Frame call ownership check failed\n", stderr);
    }
    return passed ? 0 : 1;
}
}

int main() {
    const auto calls_result = calls::run();
    const auto music_result = music::run();
    Image fixture;
    foreign_call_sites_are_rejected_without_changes(fixture);
    install_native_buffer_upload_repair(fixture.base);
    install_native_buffer_upload_repair(fixture.base);
    owned_storage_survives_upload_and_is_released_once();
    borrowed_storage_is_not_freed();
    borrowed_replacement_keeps_previous_owned_storage_alive();
    unreadable_replacement_does_not_retire_storage();
    nested_uploads_keep_separate_retired_storage();
    empty_buffers_do_not_release_null_storage();
    failed_engine_allocation_releases_retired_storage_after_upload();
    thread_interleaving_preserves_each_pending_owner();
    CHECK(uploads == 19);
    changed_installed_call_sites_are_rejected_without_changes(fixture);
    return (music_result) | calls_result;
}