#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <tlhelp32.h>

#include "game_session.hpp"
#include "game_process_tree.hpp"
#include "startup_channel.hpp"
#include "startup_diagnostics.hpp"
#include <vector/attachment.hpp>
#include <vector/game_build.hpp>
#include <vector/windows_channel.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cwchar>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace vector_platform {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

std::atomic<bool> interrupted = false;

std::filesystem::path game_process_path(const std::filesystem::path& executable) {
    if (std::ranges::all_of(executable.native(), [](wchar_t ch) { return ch <= 127; })) return executable;
    const auto size = GetShortPathNameW(executable.c_str(), nullptr, 0);
    if (!size) return executable;
    std::wstring alias(size, L'\0');
    const auto count = GetShortPathNameW(executable.c_str(), alias.data(), size);
    if (!count || count >= size) return executable;
    alias.resize(count);
    return std::filesystem::equivalent(executable, alias) ? std::filesystem::path(alias) : executable;
}

BOOL WINAPI stop_on_interrupt(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    interrupted = true;
    return TRUE;
}

class ConsoleInterrupt final {
public:
    ConsoleInterrupt() {
        interrupted = false;
        if (!SetConsoleCtrlHandler(stop_on_interrupt, TRUE)) {
            throw std::system_error(GetLastError(), std::system_category(), "Handle Vector launch cancellation");
        }
    }
    ~ConsoleInterrupt() { SetConsoleCtrlHandler(stop_on_interrupt, FALSE); }
    ConsoleInterrupt(const ConsoleInterrupt&) = delete;
    ConsoleInterrupt& operator=(const ConsoleInterrupt&) = delete;
};

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}

class Handle {
public:
    explicit Handle(HANDLE value = nullptr) : value_(value) {}
    ~Handle() { if (value_) CloseHandle(value_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            if (value_) CloseHandle(value_);
            value_ = std::exchange(other.value_, nullptr);
        }
        return *this;
    }
    [[nodiscard]] HANDLE get() const { return value_; }
    explicit operator bool() const { return value_ != nullptr; }

private:
    HANDLE value_;
};

std::wstring token() {
    std::array<UCHAR, 16> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), bytes.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        throw std::runtime_error("Cannot create a Vector Platform session");
    }
    bytes.front() |= 1;
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring result;
    for (auto byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

std::wstring child_environment(std::wstring_view nonce, const std::filesystem::path& data,
                               std::wstring_view profile, std::optional<int> camera_view_percent,
                               const std::filesystem::path& mods) {
    auto* raw = GetEnvironmentStringsW();
    if (!raw) {
        fail("Read launcher environment");
    }
    struct FreeEnvironment {
        wchar_t* data;
        ~FreeEnvironment() { FreeEnvironmentStringsW(data); }
    } cleanup{raw};
    std::vector<std::wstring> values;
    for (auto* current = raw; *current; current += std::wcslen(current) + 1) {
        constexpr wchar_t prefix[] = L"VECTOR_PLATFORM_";
        if (CompareStringOrdinal(current, static_cast<int>(std::wcslen(prefix)), prefix,
                                 static_cast<int>(std::wcslen(prefix)), TRUE) != CSTR_EQUAL) {
            values.emplace_back(current);
        }
    }
    values.emplace_back(L"VECTOR_PLATFORM_CHILD_GRACE=1");
    values.emplace_back(std::wstring(session_variable) + L"=" + std::wstring(nonce));
    values.emplace_back(std::wstring(data_variable) + L"=" + data.wstring());
    values.emplace_back(std::wstring(profile_variable) + L"=" + std::wstring(profile));
    values.emplace_back(std::wstring(mods_variable) + L"=" + mods.wstring());
    if (camera_view_percent) {
        values.emplace_back(std::wstring(camera_view_percent_variable) + L"=" + std::to_wstring(*camera_view_percent));
    }
    std::ranges::sort(values, [](const auto& left, const auto& right) {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    std::wstring result;
    for (const auto& value : values) {
        result.append(value);
        result.push_back(L'\0');
    }
    return result;
}

struct Window {
    DWORD pid;
    HWND window = nullptr;
    LONG area = 0;
};

BOOL CALLBACK find_window(HWND window, LPARAM context) {
    auto& result = *reinterpret_cast<Window*>(context);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == result.pid && IsWindowVisible(window) && !GetWindow(window, GW_OWNER)) {
        RECT client{};
        if (GetClientRect(window, &client) && client.right >= 100 && client.bottom >= 100
            && client.right * client.bottom > result.area) {
            result.window = window;
            result.area = client.right * client.bottom;
        }
    }
    return TRUE;
}

bool ended(HANDLE process) {
    return WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
}

HWND wait_for_window(DWORD pid, HANDLE process, const StartupDiagnostics& diagnostic) {
    const auto deadline = Clock::now() + 30s;
    while (!interrupted && !ended(process) && Clock::now() < deadline) {
        Window result{pid};
        EnumWindows(find_window, reinterpret_cast<LPARAM>(&result));
        if (result.window) {
            return result.window;
        }
        Sleep(20);
    }
    diagnostic.event(interrupted ? "startup_cancelled" : "window_failed");
    throw std::runtime_error(std::string(interrupted ? "Vector startup cancelled while waiting for a window"
        : ended(process) ? "Vector exited before opening a game window" : "Vector game window timed out")
        + " (PID " + std::to_string(pid) + ", " + diagnostic.process_state() + ")");
}

Handle reserve(DWORD pid) {
    const auto name = L"Local\\VectorMultiplayerGame-" + std::to_wstring(pid);
    SetLastError(ERROR_SUCCESS);
    Handle mutex(CreateMutexW(nullptr, FALSE, name.c_str()));
    const auto status = GetLastError();
    if (!mutex) {
        fail("Reserve Vector process");
    }
    if (status == ERROR_ALREADY_EXISTS) {
        throw std::runtime_error("The launched Vector process is already reserved");
    }
    return mutex;
}

class Bootstrap final {
public:
    Bootstrap(HWND window, const std::filesystem::path& dll) {
        library_ = LoadLibraryExW(dll.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library_) {
            fail("Open Vector Adapter");
        }
        try {
            const auto callback = hook_entry();
            const auto thread = GetWindowThreadProcessId(window, nullptr);
            hook_ = SetWindowsHookExW(WH_CALLWNDPROC, callback, library_, thread);
            if (!hook_) {
                fail("Attach Vector Adapter to the launched game thread");
            }
        } catch (...) {
            FreeLibrary(library_);
            throw;
        }
    }

    ~Bootstrap() {
        UnhookWindowsHookEx(hook_);
        FreeLibrary(library_);
    }
    Bootstrap(const Bootstrap&) = delete;
    Bootstrap& operator=(const Bootstrap&) = delete;

private:
    HOOKPROC hook_entry() const {
        for (const auto symbol : {"VectorAdapterHook", "_VectorAdapterHook@12", "VectorAdapterHook@12"}) {
            if (const auto entry = GetProcAddress(library_, symbol)) {
                return reinterpret_cast<HOOKPROC>(entry);
            }
        }
        throw std::runtime_error("Vector Adapter is missing its x86 entry point");
    }

    HMODULE library_ = nullptr;
    HHOOK hook_ = nullptr;
};

class ChannelView final {
public:
    explicit ChannelView(std::wstring_view name)
        : mutex_(OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, (std::wstring(name) + L"-lock").c_str())) {
        if (!mutex_) { error_ = GetLastError(); return; }
        mapping_ = Handle(OpenFileMappingW(FILE_MAP_WRITE, FALSE, (std::wstring(name) + L"-data").c_str()));
        if (!mapping_) { error_ = GetLastError(); return; }
        view_ = static_cast<Channel*>(MapViewOfFile(mapping_.get(), FILE_MAP_WRITE, 0, 0, sizeof(Channel)));
        if (!view_) error_ = GetLastError();
    }

    ~ChannelView() { if (view_) UnmapViewOfFile(view_); }
    ChannelView(const ChannelView&) = delete;
    ChannelView& operator=(const ChannelView&) = delete;

    [[nodiscard]] bool exists() const { return view_ != nullptr; }
    ChannelLock lock() const { return ChannelLock(mutex_.get(), view_, 50); }
    DWORD error() const { return error_; }

private:
    Handle mutex_;
    Handle mapping_;
    Channel* view_ = nullptr;
    DWORD error_ = 0;
};

struct UnmapReport {
    void operator()(BootstrapReport* data) const { UnmapViewOfFile(data); }
};

struct Attachment {
    std::unique_ptr<ChannelView> channel;
    Handle report_handle;
    std::unique_ptr<BootstrapReport, UnmapReport> report;
};

uint64_t ticks() {
    LARGE_INTEGER elapsed{};
    if (!QueryPerformanceCounter(&elapsed)) {
        fail("Read QPC");
    }
    return static_cast<uint64_t>(elapsed.QuadPart);
}

uint64_t process_creation(HANDLE process) {
    FILETIME created{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exit, &kernel, &user)) {
        fail("Read Vector process identity");
    }
    return uint64_t(created.dwHighDateTime) << 32 | created.dwLowDateTime;
}

std::string adapter_mapping_state(DWORD pid) {
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE32 | TH32CS_SNAPMODULE, pid);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return "adapter_mapping=unknown module_error=" + std::to_string(GetLastError());
    }
    Handle modules(snapshot);
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL found = Module32FirstW(modules.get(), &entry); found; found = Module32NextW(modules.get(), &entry)) {
        if (CompareStringOrdinal(entry.szModule, -1, adapter_filename, -1, TRUE) == CSTR_EQUAL) {
            return "adapter_mapping=present";
        }
    }
    const auto error = GetLastError();
    return error == ERROR_NO_MORE_FILES ? "adapter_mapping=absent"
        : "adapter_mapping=unknown module_error=" + std::to_string(error);
}

Attachment connect(const std::filesystem::path& dll, HWND window, DWORD pid, HANDLE process,
                   std::wstring_view nonce, const StartupDiagnostics& diagnostic) {
    const auto name = channel_name(nonce);
    const auto bootstrap_name = report_name(pid);
    SetLastError(ERROR_SUCCESS);
    Handle report_handle(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                            sizeof(BootstrapReport), bootstrap_name.c_str()));
    if (!report_handle) {
        fail("Create Vector Adapter startup report");
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        throw std::runtime_error("A startup report already exists for this Vector PID");
    }
    std::unique_ptr<BootstrapReport, UnmapReport> report(
        static_cast<BootstrapReport*>(MapViewOfFile(report_handle.get(), FILE_MAP_WRITE, 0, 0, sizeof(BootstrapReport))));
    if (!report) {
        fail("Open Vector Adapter startup report");
    }
    std::ranges::copy(nonce, report->token);
    Bootstrap bootstrap(window, dll);
    diagnostic.event("bootstrap_hook_installed", "window_thread=" + std::to_string(GetWindowThreadProcessId(window, nullptr)));
    const auto message = RegisterWindowMessageW(attach_message_name);
    if (!message) {
        fail("Register Vector Platform attachment");
    }
    const auto session = channel_session(nonce);
    const auto birth = process_creation(process);
    const auto deadline = Clock::now() + 20s;
    auto next_diagnostic = Clock::now();
    long last_phase = -2;
    while (!interrupted && !ended(process) && Clock::now() < deadline) {
        DWORD_PTR response = 0;
        SetLastError(ERROR_SUCCESS);
        const auto sent = SendMessageTimeoutW(window, message, pid, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 400, &response);
        const auto send_error = sent ? ERROR_SUCCESS : GetLastError();
        Sleep(150);
        const auto phase = InterlockedCompareExchange(&report->phase, 0, 0);
        if (ended(process) || interrupted) break;
        if (InterlockedCompareExchange(&report->phase, 0, 0) == -1) {
            diagnostic.event("bootstrap_failed", StartupDiagnostics::bootstrap(*report));
            throw std::runtime_error(report->error);
        }
        auto channel = std::make_unique<ChannelView>(name);
        std::string channel_state = channel->exists() ? "channel=locked" : "channel=absent";
        if (channel->exists()) {
            if (auto lock = channel->lock(); auto* data = lock.get()) {
                const auto readiness = refresh_startup_channel(*data, session, pid, birth, ticks());
                channel_state = "channel=mapped active=" + std::to_string(data->active)
                    + " capabilities=" + std::to_string(data->capabilities)
                    + " sequence=" + std::to_string(data->snapshot.sequence);
                if (readiness == StartupChannelState::invalid) {
                    diagnostic.event("channel_invalid", StartupDiagnostics::bootstrap(*report) + " " + channel_state);
                    throw std::runtime_error("Invalid Vector Adapter channel");
                }
                if (readiness == StartupChannelState::stopped) {
                    diagnostic.event("channel_stopped", StartupDiagnostics::bootstrap(*report) + " " + channel_state);
                    throw std::runtime_error("Vector Adapter channel stopped before readiness");
                }
                if (readiness == StartupChannelState::ready) {
                    diagnostic.event("channel_ready", StartupDiagnostics::bootstrap(*report));
                    if (report->error[0]) diagnostic.event("package_warnings", report->error);
                    return {std::move(channel), std::move(report_handle), std::move(report)};
                }
            }
        }
        if (phase != last_phase || Clock::now() >= next_diagnostic) {
            diagnostic.event("attachment_wait", StartupDiagnostics::bootstrap(*report)
                + " message_sent=" + std::to_string(sent != 0) + " message_error=" + std::to_string(send_error)
                + " " + channel_state + " channel_error=" + std::to_string(channel->error()));
            last_phase = phase;
            next_diagnostic = Clock::now() + 1s;
        }
    }
    if (!interrupted && !ended(process)
        && InterlockedCompareExchange(&report->phase, 0, 0) == static_cast<long>(BootstrapPhase::failed)) {
        diagnostic.event("bootstrap_failed", StartupDiagnostics::bootstrap(*report));
        throw std::runtime_error(report->error);
    }
    diagnostic.event(interrupted ? "startup_cancelled" : "attachment_failed", StartupDiagnostics::bootstrap(*report)
        + " " + adapter_mapping_state(pid)
        + " window_valid=" + std::to_string(IsWindow(window) != 0));
    throw std::runtime_error(std::string(interrupted ? "Vector startup cancelled before adapter readiness"
        : ended(process) ? "Vector exited before adapter readiness" : "Vector Adapter readiness timed out")
        + " (PID " + std::to_string(pid) + ", " + diagnostic.process_state() + ", " + StartupDiagnostics::bootstrap(*report) + ")");
}

class Connection {
public:
    explicit Connection(Attachment& attachment) : channel_(*attachment.channel), report_(*attachment.report) {}

    Snapshot wait_for_frame(HANDLE process, FrameState state, unsigned points = 0, uint64_t after = 0) {
        const auto deadline = Clock::now() + 45s;
        Snapshot latest{};
        while (!interrupted && !ended(process) && Clock::now() < deadline) {
            if (auto lock = channel_.lock(); auto* data = lock.get()) {
                renew(*data, data->session, ticks());
                latest = data->snapshot;
                if (latest.state == state && latest.sequence > after && (!points || latest.point_count == points)) {
                    return data->snapshot;
                }
            }
            Sleep(10);
        }
        if (interrupted) throw std::runtime_error("Vector probe cancelled while waiting for a frame");
        DWORD exit_code = 0;
        GetExitCodeProcess(process, &exit_code);
        const auto diagnostic = [](volatile LONG* value) {
            return std::to_string(InterlockedCompareExchange(value, 0, 0));
        };
        throw std::runtime_error("Expected game frame did not arrive (sequence " + std::to_string(latest.sequence)
            + ", state " + std::to_string(static_cast<unsigned>(latest.state))
            + ", pose points " + std::to_string(latest.point_count)
            + ", Vector exit code " + std::to_string(exit_code)
            + ", captures " + diagnostic(&report_.captures) + ", updates " + diagnostic(&report_.updates)
            + ", main thread " + diagnostic(&report_.owner_thread) + ", frame thread " + diagnostic(&report_.frame_thread)
            + ", scene " + diagnostic(&report_.scene) + ", menu " + diagnostic(&report_.menu) + ")");
    }

    void command(HANDLE process, const Snapshot& snapshot, CommandKind kind, std::string_view level = {}) {
        const auto id = next_id_++;
        {
            auto lock = channel_.lock();
            auto* data = lock.get();
            if (!data || level.size() >= 64) {
                throw std::runtime_error("Cannot submit game command");
            }
            Command request{id, data->session, snapshot.generation, kind, 0, {}};
            std::ranges::copy(level, request.level.begin());
            if (!enqueue(*data, request)) {
                throw std::runtime_error("Game command queue is unavailable");
            }
        }
        bool called = false;
        const auto deadline = Clock::now() + 30s;
        while (!interrupted && !ended(process) && Clock::now() < deadline) {
            if (auto lock = channel_.lock(); auto* data = lock.get()) {
                renew(*data, data->session, ticks());
                while (data->receipt_read != data->receipt_write) {
                    const auto receipt = data->receipts[data->receipt_read++ % queue_capacity];
                    if (receipt.id != id || receipt.session != data->session
                        || receipt.generation != snapshot.generation) {
                        continue;
                    }
                    if (receipt.result == Result::called) {
                        called = true;
                    } else if (receipt.result == Result::ready && called) {
                        return;
                    } else if (receipt.result != Result::pending) {
                        throw std::runtime_error("Game command returned status "
                                                 + std::to_string(static_cast<unsigned>(receipt.result)));
                    }
                }
            }
            Sleep(10);
        }
        DWORD exit_code = 0;
        GetExitCodeProcess(process, &exit_code);
        throw std::runtime_error(interrupted ? "Vector probe cancelled while waiting for a command"
            : "Game command timed out (process exit code " + std::to_string(exit_code) + ")");
    }

    void keep_alive() {
        if (auto lock = channel_.lock(); auto* data = lock.get()) {
            renew(*data, data->session, ticks());
        }
    }

    bool stop(HANDLE process) {
        const auto deadline = Clock::now() + 6s;
        while (!ended(process) && Clock::now() < deadline) {
            if (auto lock = channel_.lock(); auto* data = lock.get()) {
                data->active = 0;
                if (!data->capabilities) {
                    return true;
                }
            }
            Sleep(20);
        }
        return false;
    }

    void verify_native_menu(HANDLE process, int expected) {
        const auto deadline = Clock::now() + 5s;
        while (!interrupted && !ended(process) && Clock::now() < deadline) {
            if (InterlockedCompareExchange(&report_.menu_failed, 0, 0)) {
                throw std::runtime_error("Vector could not construct the native mod controls");
            }
            const auto count = InterlockedCompareExchange(&report_.menu_buttons, 0, 0);
            if (InterlockedCompareExchange(&report_.menu_committed, 0, 0) && count == expected) {
                std::cout << "native menu buttons: " << count << std::endl;
                return;
            }
            keep_alive();
            Sleep(20);
        }
        throw std::runtime_error(interrupted ? "Vector probe cancelled while waiting for the menu"
                                            : "Native menu did not reach the expected button count");
    }

private:
    ChannelView& channel_;
    BootstrapReport& report_;
    uint64_t next_id_ = 1;
};

void verify_commands(Connection& link, HANDLE process, int expected_buttons, unsigned expected_points) {
    const auto menu = link.wait_for_frame(process, FrameState::menu);
    std::cout << "menu frame " << menu.sequence << std::endl;
    link.command(process, menu, CommandKind::load_level, "DOWNTOWN_STORY_02");
    const auto track = link.wait_for_frame(process, FrameState::playing, expected_points);
    std::cout << track.level.data() << ": " << track.point_count << " pose points ("
              << track.animation.data() << ")" << std::endl;
    link.command(process, track, CommandKind::restart);
    std::cout << "restart ready" << std::endl;
    if (expected_points || expected_buttons >= 0) {
        const auto restarted = link.wait_for_frame(process, FrameState::playing, expected_points, track.sequence);
        if (expected_points) {
            std::cout << "restarted model: " << restarted.point_count << " pose points" << std::endl;
        }
        if (expected_buttons >= 0) {
            link.command(process, restarted, CommandKind::return_to_menu);
            link.wait_for_frame(process, FrameState::menu);
            link.verify_native_menu(process, expected_buttons);
        }
    }
    if (!link.stop(process)) {
        throw std::runtime_error("Original frame calls were not confirmed after stopping");
    }
    std::cout << "original frame calls restored" << std::endl;
}

}

int run_game(const std::filesystem::path& executable, const std::filesystem::path& dll,
             const std::filesystem::path& data, std::wstring_view profile, bool probe, int expected_buttons,
             unsigned expected_points, std::optional<int> camera_view_percent, const std::filesystem::path& mods) {
    const auto game = verify_game(executable);
    ConsoleInterrupt cancellation;
    const auto adapter = std::filesystem::canonical(dll);
    const auto nonce = token();
    auto environment = child_environment(nonce, data, profile, camera_view_percent, mods);
    const auto process_path = game_process_path(game.executable);
    auto command = L"\"" + process_path.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    GameProcessTree children;
    const auto error_mode = GetErrorMode();
    if (probe) {
        SetErrorMode(error_mode | SEM_NOGPFAULTERRORBOX);
    }
    const auto started = CreateProcessW(process_path.c_str(), command.data(), nullptr, nullptr, FALSE,
                                        CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED, environment.data(),
                                        process_path.parent_path().c_str(), &startup, &info);
    const auto start_error = started ? ERROR_SUCCESS : GetLastError();
    if (probe) {
        SetErrorMode(error_mode);
    }
    if (!started) {
        SetLastError(start_error);
        fail("Start Vector");
    }
    Handle process(info.hProcess);
    Handle thread(info.hThread);
    children.assign(process.get());
    StartupDiagnostics diagnostic(process.get(), info.dwProcessId);
    struct FinishLaunch {
        GameProcessTree& children;
        StartupDiagnostics& diagnostic;
        HANDLE process;
        bool completed = false;
        bool stop() {
            if (completed) return true;
            diagnostic.event("process_cleanup_begin");
            completed = children.stop() && WaitForSingleObject(process, 2000) == WAIT_OBJECT_0;
            diagnostic.event(completed ? "process_cleanup_complete" : "process_cleanup_failed");
            return completed;
        }
        ~FinishLaunch() {
            if (!completed) static_cast<void>(stop());
        }
    } finish{children, diagnostic, process.get()};
    diagnostic.event("process_created", "primary_thread=" + std::to_string(info.dwThreadId)
        + " process_creation=" + std::to_string(process_creation(process.get())));
    if (ResumeThread(thread.get()) == DWORD(-1)) fail("Resume owned Vector process");
    auto reservation = reserve(info.dwProcessId);
    diagnostic.event("window_wait");
    const auto window = wait_for_window(info.dwProcessId, process.get(), diagnostic);
    diagnostic.event("window_ready", "window_thread=" + std::to_string(GetWindowThreadProcessId(window, nullptr)));
    if (probe) {
        SetForegroundWindow(window);
    }
    auto channel = connect(adapter, window, info.dwProcessId, process.get(), nonce, diagnostic);
    Connection link(channel);
    if (probe) {
        verify_commands(link, process.get(), expected_buttons, expected_points);
        if (!finish.stop()) throw std::runtime_error("Vector process tree did not finish cleanup");
        return 0;
    }
    std::cout << "Vector Adapter active in PID " << info.dwProcessId
              << ". Press Ctrl+C to stop the game and adapter." << std::endl;
    while (!interrupted && !ended(process.get())) {
        link.keep_alive();
        Sleep(50);
    }
    const bool game_exited = ended(process.get());
    if (game_exited && !children.wait_until_empty(std::chrono::milliseconds(750))) {
        diagnostic.event("child_cleanup_deadline");
    }
    const bool stopped = game_exited || link.stop(process.get());
    diagnostic.event(interrupted ? "session_cancelled" : "session_exited", StartupDiagnostics::bootstrap(*channel.report));
    if (!stopped) {
        throw std::runtime_error("The adapter did not confirm removal of its frame calls");
    }
    if (!finish.stop()) throw std::runtime_error("Vector process tree did not finish cleanup");
    return 0;
}

}