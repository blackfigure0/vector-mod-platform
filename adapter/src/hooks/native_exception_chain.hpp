#ifndef VECTOR_NATIVE_EXCEPTION_CHAIN_HPP
#define VECTOR_NATIVE_EXCEPTION_CHAIN_HPP

#include <cstdint>

extern "C" void __cdecl vector_set_exception_chain(uintptr_t head);

namespace vector_platform::game {

struct ExceptionStackBounds {
    uintptr_t limit;
    uintptr_t base;

    bool contains_record(uintptr_t address) const noexcept {
        return base >= sizeof(uintptr_t) * 2 && address >= limit
            && address <= base - sizeof(uintptr_t) * 2 && address % alignof(uintptr_t) == 0;
    }
};

struct ExceptionRegistration {
    uintptr_t next;
    uintptr_t handler;
};

struct NativeExceptionFrame {
    uintptr_t suspended_head;
    ExceptionStackBounds suspended_stack;
    NativeExceptionFrame* previous;
};

inline constexpr uintptr_t exception_chain_end = uintptr_t(-1);

inline bool find_native_exception_head(uintptr_t head, ExceptionStackBounds suspended,
                                       ExceptionStackBounds native, uintptr_t& result) noexcept {
    while (head != exception_chain_end) {
        if (native.contains_record(head)) {
            result = head;
            return true;
        }
        if (!suspended.contains_record(head)) return false;
        const auto next = reinterpret_cast<const ExceptionRegistration*>(head)->next;
        if (next != exception_chain_end && !native.contains_record(next) && next <= head) return false;
        head = next;
    }
    result = exception_chain_end;
    return true;
}

void install_native_exception_chain_repair(uintptr_t executable);
using NativeStackCallback = bool (*)(void*) noexcept;
bool run_on_native_stack(NativeStackCallback callback, void* context) noexcept;

}

#endif