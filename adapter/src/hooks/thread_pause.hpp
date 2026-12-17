#ifndef VECTOR_ADAPTER_THREAD_PAUSE_HPP
#define VECTOR_ADAPTER_THREAD_PAUSE_HPP

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>

#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace vector_platform::game {

class ThreadPause final {
public:
    explicit ThreadPause(std::span<const uintptr_t> sites) {
        try {
            discover();
            if (!pause(sites)) {
                release();
                throw std::runtime_error("Cannot acquire a safe point for Vector's frame calls");
            }
        } catch (...) {
            release();
            throw;
        }
    }

    ~ThreadPause() { release(); }
    ThreadPause(const ThreadPause&) = delete;
    ThreadPause& operator=(const ThreadPause&) = delete;

private:
    struct Thread {
        HANDLE handle;
        bool suspended = false;
    };

    void discover() {
        const auto handle = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (handle == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("Cannot enumerate Vector threads");
        }
        struct Snapshot {
            HANDLE handle;
            ~Snapshot() { CloseHandle(handle); }
        } snapshot{handle};
        const auto process = GetCurrentProcessId();
        const auto self = GetCurrentThreadId();
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        if (!Thread32First(handle, &entry)) {
            throw std::runtime_error("Cannot read the Vector thread list");
        }
        do {
            if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) {
                continue;
            }
            const auto thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | SYNCHRONIZE,
                                           FALSE, entry.th32ThreadID);
            if (!thread) {
                if (GetLastError() == ERROR_INVALID_PARAMETER) {
                    continue;
                }
                throw std::runtime_error("Cannot acquire a Vector thread");
            }
            try {
                threads_.push_back({thread});
            } catch (...) {
                CloseHandle(thread);
                throw;
            }
        } while (Thread32Next(handle, &entry));
    }

    bool pause(std::span<const uintptr_t> sites) noexcept {
        for (auto& thread : threads_) {
            thread.suspended = SuspendThread(thread.handle) != DWORD(-1);
            if (!thread.suspended) {
                if (WaitForSingleObject(thread.handle, 0) == WAIT_OBJECT_0) {
                    continue;
                }
                return false;
            }
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(thread.handle, &context)) {
                return false;
            }
            for (const auto site : sites) {
                if (context.Eip > site && context.Eip < site + 5) {
                    return false;
                }
            }
        }
        return true;
    }

    void release() noexcept {
        for (auto& thread : threads_) {
            if (thread.suspended) {
                ResumeThread(thread.handle);
            }
            CloseHandle(thread.handle);
        }
        threads_.clear();
    }

    std::vector<Thread> threads_;
};

}

#endif