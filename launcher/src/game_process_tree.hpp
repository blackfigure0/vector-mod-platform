#ifndef VECTOR_LAUNCHER_GAME_PROCESS_TREE_HPP
#define VECTOR_LAUNCHER_GAME_PROCESS_TREE_HPP

#include <windows.h>

#include <chrono>
#include <system_error>

namespace vector_platform {

class GameProcessTree final {
public:
    GameProcessTree() : job_(CreateJobObjectW(nullptr, nullptr)) {
        if (!job_) throw_error("Create Vector process job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            const auto error = GetLastError();
            CloseHandle(job_);
            job_ = nullptr;
            throw std::system_error(error, std::system_category(), "Configure Vector process job");
        }
    }

    ~GameProcessTree() {
        static_cast<void>(stop());
        CloseHandle(job_);
    }
    GameProcessTree(const GameProcessTree&) = delete;
    GameProcessTree& operator=(const GameProcessTree&) = delete;

    void assign(HANDLE process) {
        if (!AssignProcessToJobObject(job_, process)) {
            const auto error = GetLastError();
            TerminateProcess(process, ERROR_PROCESS_ABORTED);
            WaitForSingleObject(process, 2000);
            throw std::system_error(error, std::system_category(), "Own Vector process tree");
        }
    }

    bool stop() noexcept {
        return TerminateJobObject(job_, ERROR_CANCELLED) && wait_until_empty(std::chrono::seconds(2));
    }

    bool wait_until_empty(std::chrono::milliseconds timeout) const noexcept {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        do {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION status{};
            if (!QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &status, sizeof(status), nullptr)) return false;
            if (!status.ActiveProcesses) return true;
            Sleep(10);
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    }

private:
    [[noreturn]] static void throw_error(const char* operation) {
        throw std::system_error(GetLastError(), std::system_category(), operation);
    }

    HANDLE job_;
};

}

#endif