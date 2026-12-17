#pragma once

#include <vmod/abi/v1.h>
#include <vmod/debug_session.hpp>

namespace vector_platform::game {

inline void report_simulation_rejection(std::string_view stage, vmod_status status, vmod::DebugSession::Json details) {
    static vmod::DebugSession debug("simulation");
    if (!debug.enabled()) return;
    details["stage"] = stage;
    details["status"] = status;
    debug.emit("rejected", std::move(details));
}

}