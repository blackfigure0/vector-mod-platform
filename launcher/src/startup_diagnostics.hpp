#ifndef VECTOR_LAUNCHER_STARTUP_DIAGNOSTICS_HPP
#define VECTOR_LAUNCHER_STARTUP_DIAGNOSTICS_HPP

#include <windows.h>

#include <vector/attachment.hpp>

#include <chrono>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace vector_platform {

class StartupDiagnostics final {
public:
    StartupDiagnostics(HANDLE process, DWORD pid) : process_(process), pid_(pid) {}

    void event(std::string_view name, std::string_view details = {}) const {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started_).count();
        std::cerr << "Vector startup: event=" << name << " pid=" << pid_
                  << " elapsed_ms=" << elapsed << " " << process_state();
        if (!details.empty()) std::cerr << " " << details;
        std::cerr << std::endl;
    }

    std::string process_state() const {
        const auto wait = WaitForSingleObject(process_, 0);
        if (wait == WAIT_TIMEOUT) return "process=running";
        if (wait != WAIT_OBJECT_0) return "process=unknown wait_error=" + std::to_string(GetLastError());
        DWORD code{};
        if (!GetExitCodeProcess(process_, &code)) return "process=exited exit_error=" + std::to_string(GetLastError());
        std::ostringstream result;
        result << "process=exited exit_code=" << code << " exit_hex=0x" << std::hex << code;
        return result.str();
    }

    static std::string bootstrap(BootstrapReport& report) {
        const auto read = [](volatile long& field) { return InterlockedCompareExchange(&field, 0, 0); };
        const auto phase = read(report.phase);
        return "bootstrap_phase=" + std::to_string(phase) + " bootstrap=" + bootstrap_phase_name(phase)
            + " captures=" + std::to_string(read(report.captures))
            + " updates=" + std::to_string(read(report.updates))
            + " owner_thread=" + std::to_string(read(report.owner_thread))
            + " frame_thread=" + std::to_string(read(report.frame_thread));
    }

private:
    HANDLE process_;
    DWORD pid_;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
};

}

#endif