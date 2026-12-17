#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "core/bootstrap_attempt.hpp"
#include "core/game.hpp"
#include "game_process_tree.hpp"
#include "startup_channel.hpp"
#include "startup_diagnostics.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#define CHECK(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {
using namespace vector_platform;

void slow_runtime_retains_lease() {
    Channel channel{};
    initialize(channel, 37, 91, 123, 1000, 0);
    CHECK(renew(channel, 37, 1000));
    for (uint64_t time = 1500; time <= 10000; time += 500) {
        CHECK(refresh_startup_channel(channel, 37, 91, 123, time) == StartupChannelState::pending);
        CHECK(!expire(channel, time + 400));
    }
    channel.capabilities = Capability::capture;
    CHECK(refresh_startup_channel(channel, 37, 91, 123, 10500) == StartupChannelState::ready);
    CHECK(channel.active && channel.heartbeat == 10500);
}

void invalid_or_stopped_channel_is_not_renewed() {
    Channel original{};
    initialize(original, 37, 91, 123, 1000, 0);
    CHECK(renew(original, 37, 1000));
    for (auto field : {&Channel::magic, &Channel::version, &Channel::size, &Channel::producer_bits, &Channel::pid}) {
        auto channel = original;
        ++(channel.*field);
        CHECK(refresh_startup_channel(channel, 37, 91, 123, 2000) == StartupChannelState::invalid);
        CHECK(channel.heartbeat == 1000);
    }
    auto channel = original;
    CHECK(refresh_startup_channel(channel, 38, 91, 123, 2000) == StartupChannelState::invalid);
    CHECK(refresh_startup_channel(channel, 37, 92, 123, 2000) == StartupChannelState::invalid);
    CHECK(refresh_startup_channel(channel, 37, 91, 124, 2000) == StartupChannelState::invalid);
    CHECK(channel.heartbeat == 1000);
    channel.qpc_frequency = 0;
    CHECK(refresh_startup_channel(channel, 37, 91, 123, 2000) == StartupChannelState::invalid);
    channel = original;
    CHECK(expire(channel, 5000));
    CHECK(refresh_startup_channel(channel, 37, 91, 123, 5100) == StartupChannelState::stopped);
    CHECK(!channel.active && channel.heartbeat == 1000);
}

void bootstrap_reentry_waits_for_current_attempt() {
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    {
        BootstrapAttempt outer(busy);
        CHECK(outer);
        { BootstrapAttempt nested(busy); CHECK(!nested); }
        { BootstrapAttempt still_nested(busy); CHECK(!still_nested); }
    }
    try {
        BootstrapAttempt retry(busy);
        CHECK(retry);
        throw std::runtime_error("test failure");
    } catch (const std::runtime_error&) {}
    BootstrapAttempt after_failure(busy);
    CHECK(after_failure);
}

void mapped_image_requires_unique_original_signatures() {
    using namespace vector_platform::game;
    const auto image = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x100000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    const auto duplicate = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x100000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    CHECK(image && duplicate);
    const auto original = find_image();
    CHECK(!original.image && !original.ambiguous);
    constexpr std::array<unsigned char, 13> before{0x56,0x8B,0xF1,0xE8,0x98,0x6C,0xFF,0xFF,0x84,0xC0,0x0F,0x84,0x32};
    constexpr std::array<unsigned char, 7> after{0x8B,0x81,0x04,0x02,0x00,0x00,0xC3};
    std::memcpy(image + 0x91110, before.data(), before.size());
    CHECK(!find_image().image);
    std::memcpy(image + 0x944D0, after.data(), after.size());
    auto search = find_image();
    CHECK(search.image == reinterpret_cast<Address>(image) && !search.ambiguous);
    DWORD protection{};
    CHECK(VirtualProtect(image + 0x80000, 0x1000, PAGE_READONLY, &protection));
    search = find_image();
    CHECK(search.image == reinterpret_cast<Address>(image) && !search.ambiguous);
    std::memcpy(duplicate + 0x91110, before.data(), before.size());
    std::memcpy(duplicate + 0x944D0, after.data(), after.size());
    search = find_image();
    CHECK(!search.image && search.ambiguous);
    CHECK(VirtualFree(duplicate, 0, MEM_RELEASE));
    image[0x944D0] = 0;
    search = find_image();
    CHECK(!search.image && !search.ambiguous);
    CHECK(VirtualFree(image, 0, MEM_RELEASE));
}

struct ProcessIds {
    volatile long ready;
    DWORD child;
    DWORD grandchild;
};

std::wstring executable() {
    std::array<wchar_t, 32768> path{};
    CHECK(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.data();
}

PROCESS_INFORMATION spawn(std::wstring_view arguments, DWORD flags = 0) {
    auto command = L"\"" + executable() + L"\" " + std::wstring(arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    CHECK(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | flags,
                         nullptr, nullptr, &startup, &process));
    return process;
}

int fixture(std::wstring_view mode, const wchar_t* name) {
    if (mode == L"--finish") { Sleep(75); return 0; }
    if (mode == L"--wait") { Sleep(30000); return 0; }
    const auto mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
    CHECK(mapping);
    auto* ids = static_cast<ProcessIds*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(ProcessIds)));
    CHECK(ids);
    if (mode == L"--child") {
        const auto grandchild = spawn(L"--wait");
        ids->child = GetCurrentProcessId();
        ids->grandchild = grandchild.dwProcessId;
        CloseHandle(grandchild.hThread);
        CloseHandle(grandchild.hProcess);
        InterlockedExchange(&ids->ready, 1);
        Sleep(30000);
    } else {
        GameProcessTree children;
        const auto child = spawn(L"--child " + std::wstring(name), CREATE_SUSPENDED);
        children.assign(child.hProcess);
        CHECK(ResumeThread(child.hThread) != DWORD(-1));
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        Sleep(30000);
    }
    return 0;
}

void process_tree_cleanup(bool abrupt_owner_exit) {
    const auto name = L"Local\\VectorStartupTest-" + std::to_wstring(GetCurrentProcessId())
        + L"-" + std::to_wstring(GetTickCount64());
    const auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(ProcessIds), name.c_str());
    CHECK(mapping && GetLastError() != ERROR_ALREADY_EXISTS);
    auto* ids = static_cast<ProcessIds*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(ProcessIds)));
    CHECK(ids);
    GameProcessTree children;
    const auto owner = spawn(std::wstring(abrupt_owner_exit ? L"--owner " : L"--child ") + name, CREATE_SUSPENDED);
    children.assign(owner.hProcess);
    CHECK(ResumeThread(owner.hThread) != DWORD(-1));
    const auto deadline = GetTickCount64() + 5000;
    while (!InterlockedCompareExchange(&ids->ready, 0, 0) && GetTickCount64() < deadline) Sleep(10);
    CHECK(ids->ready);
    const auto child = OpenProcess(SYNCHRONIZE, FALSE, ids->child);
    const auto grandchild = OpenProcess(SYNCHRONIZE, FALSE, ids->grandchild);
    CHECK(child && grandchild);
    if (abrupt_owner_exit) CHECK(TerminateProcess(owner.hProcess, 97));
    else CHECK(children.stop());
    CHECK(WaitForSingleObject(owner.hProcess, 2000) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(child, 2000) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(grandchild, 2000) == WAIT_OBJECT_0);
    CHECK(children.stop());
    CloseHandle(child);
    CloseHandle(grandchild);
    CloseHandle(owner.hThread);
    CloseHandle(owner.hProcess);
    UnmapViewOfFile(ids);
    CloseHandle(mapping);
}

void child_cleanup_is_bounded() {
    GameProcessTree children;
    const auto child = spawn(L"--finish", CREATE_SUSPENDED);
    children.assign(child.hProcess);
    CHECK(!children.wait_until_empty(std::chrono::milliseconds(20)));
    CHECK(WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT);
    CHECK(ResumeThread(child.hThread) != DWORD(-1));
    CHECK(children.wait_until_empty(std::chrono::seconds(2)));
    DWORD code{};
    CHECK(WaitForSingleObject(child.hProcess, 1000) == WAIT_OBJECT_0);
    CHECK(GetExitCodeProcess(child.hProcess, &code) && code == 0);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
}

void exit_diagnostics_distinguish_running_from_failure() {
    auto process = spawn(L"--wait");
    StartupDiagnostics diagnostic(process.hProcess, process.dwProcessId);
    CHECK(diagnostic.process_state() == "process=running");
    CHECK(TerminateProcess(process.hProcess, 0xc0000409));
    CHECK(WaitForSingleObject(process.hProcess, 2000) == WAIT_OBJECT_0);
    CHECK(diagnostic.process_state().find("exit_hex=0xc0000409") != std::string::npos);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}
}

int wmain(int count, wchar_t** arguments) {
    if (count > 1) return fixture(arguments[1], count > 2 ? arguments[2] : L"");
    slow_runtime_retains_lease();
    invalid_or_stopped_channel_is_not_renewed();
    bootstrap_reentry_waits_for_current_attempt();
    mapped_image_requires_unique_original_signatures();
    child_cleanup_is_bounded();
    process_tree_cleanup(false);
    process_tree_cleanup(true);
    exit_diagnostics_distinguish_running_from_failure();
    std::puts("Startup lease, identity, reentry, process-tree cleanup and exit diagnostics passed");
}