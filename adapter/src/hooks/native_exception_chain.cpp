#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>

#include "native_exception_chain.hpp"
#include "call_site.hpp"
#include "thread_pause.hpp"

#include <array>
#include <atomic>
#include <stdexcept>

extern "C" {
uintptr_t vector_native_stack_enter_original = 0;
uintptr_t vector_native_stack_leave_original = 0;
}

namespace vector_platform::game {
namespace {

thread_local NativeExceptionFrame* active_frame = nullptr;
std::atomic<bool> installed = false;
uintptr_t native_stack_gateway = 0;

}

extern "C" void __cdecl vector_enter_native_exception_chain(NativeExceptionFrame* frame) noexcept {
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const ExceptionStackBounds native{reinterpret_cast<uintptr_t>(tib->StackLimit),
                                      reinterpret_cast<uintptr_t>(tib->StackBase)};
    uintptr_t head{};
    if (!find_native_exception_head(frame->suspended_head, frame->suspended_stack, native, head)) {
        __fastfail(FAST_FAIL_INVALID_EXCEPTION_CHAIN);
    }
    frame->previous = active_frame;
    active_frame = frame;
    vector_set_exception_chain(head);
}

extern "C" bool __cdecl vector_leave_native_exception_chain(NativeExceptionFrame* frame) noexcept {
    if (frame != active_frame) return false;
    vector_set_exception_chain(frame->suspended_head);
    active_frame = frame->previous;
    return true;
}

#if defined(_MSC_VER)
extern "C" __declspec(naked) bool __cdecl vector_call_native_stack(uintptr_t, NativeStackCallback, void*) noexcept {
    __asm {
        mov edx, [esp + 4]
        mov eax, [esp + 8]
        mov ecx, [esp + 12]
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        push 0
        push ecx
        xor ecx, ecx
        call edx
        add esp, 48
        ret
    }
}

extern "C" __declspec(naked) void vector_native_stack_enter() {
    __asm {
        pop eax
        push 0
        push dword ptr fs:[4]
        push dword ptr fs:[8]
        push dword ptr fs:[0]
        push eax
        call dword ptr [vector_native_stack_enter_original]
        pushfd
        pushad
        lea eax, [esp + 40]
        push eax
        call vector_enter_native_exception_chain
        add esp, 4
        popad
        popfd
        ret
    }
}

extern "C" __declspec(naked) void vector_native_stack_leave() {
    __asm {
        call dword ptr [vector_native_stack_leave_original]
        pushfd
        pushad
        lea eax, [esp + 40]
        push eax
        call vector_leave_native_exception_chain
        add esp, 4
        mov dword ptr [esp + 28], eax
        popad
        popfd
        pop ecx
        test al, al
        jz untracked
        add esp, 16
    untracked:
        jmp ecx
    }
}

#else
extern "C" __attribute__((naked)) bool __cdecl vector_call_native_stack(uintptr_t, NativeStackCallback, void*) noexcept {
    __asm__("movl 4(%esp), %edx\nmovl 8(%esp), %eax\nmovl 12(%esp), %ecx\n"
            ".rept 11\npushl $0\n.endr\npushl %ecx\nxorl %ecx, %ecx\n"
            "calll *%edx\naddl $48, %esp\nret\n");
}

extern "C" __attribute__((naked)) void vector_set_exception_chain(uintptr_t) {
    __asm__("movl 4(%esp), %eax\nmovl %eax, %fs:0\nret\n");
}

extern "C" __attribute__((naked)) void vector_native_stack_enter() {
    __asm__("popl %eax\npushl $0\npushl %fs:4\npushl %fs:8\npushl %fs:0\npushl %eax\n"
            "calll *_vector_native_stack_enter_original\npushfl\npushal\nleal 40(%esp), %eax\n"
            "pushl %eax\ncalll _vector_enter_native_exception_chain\naddl $4, %esp\npopal\npopfl\nret\n");
}

extern "C" __attribute__((naked)) void vector_native_stack_leave() {
    __asm__("calll *_vector_native_stack_leave_original\npushfl\npushal\nleal 40(%esp), %eax\n"
            "pushl %eax\ncalll _vector_leave_native_exception_chain\naddl $4, %esp\n"
            "movl %eax, 28(%esp)\npopal\npopfl\npopl %ecx\ntestb %al, %al\njz 1f\n"
            "addl $16, %esp\n1:\njmpl *%ecx\n");
}
#endif

bool run_on_native_stack(NativeStackCallback callback, void* context) noexcept {
    return installed.load() && vector_call_native_stack(native_stack_gateway, callback, context);
}

void install_native_exception_chain_repair(uintptr_t executable) {
    static_assert(sizeof(NativeExceptionFrame) == 16);
    static_assert(offsetof(NativeExceptionFrame, suspended_head) == 0);
    static_assert(offsetof(NativeExceptionFrame, suspended_stack) == 4);
    static_assert(offsetof(NativeExceptionFrame, previous) == 12);
    constexpr uintptr_t enter_site = 0x69348;
    constexpr uintptr_t leave_site = 0x693a9;
    constexpr uintptr_t enter_original = 0x68ec0;
    constexpr uintptr_t leave_original = 0x68ef0;
    constexpr uintptr_t gateway = 0x69330;
    auto enter = ImagePatch::call(executable + enter_site, executable + enter_original,
                                 reinterpret_cast<uintptr_t>(vector_native_stack_enter));
    auto leave = ImagePatch::call(executable + leave_site, executable + leave_original,
                                 reinterpret_cast<uintptr_t>(vector_native_stack_leave));
    if (installed.load()) {
        if (!enter.matches(true) || !leave.matches(true)) {
            throw std::runtime_error("Vector's installed native exception-chain repair was changed");
        }
        return;
    }
    const std::array sites{executable + enter_site, executable + leave_site};
    ThreadPause pause(sites);
    if (!enter.matches(false) || !leave.matches(false)) {
        throw std::runtime_error("Vector's native stack transition calls do not match the supported image");
    }
    vector_native_stack_enter_original = executable + enter_original;
    vector_native_stack_leave_original = executable + leave_original;
    if (!enter.replace(true) || !leave.replace(true)) {
        const auto restored_leave = leave.matches(false) || leave.replace(false);
        const auto restored_enter = enter.matches(false) || enter.replace(false);
        if (!restored_leave || !restored_enter) {
            __fastfail(FAST_FAIL_INVALID_EXCEPTION_CHAIN);
        }
        throw std::runtime_error("Cannot install Vector's native exception-chain repair");
    }
    native_stack_gateway = executable + gateway;
    installed.store(true);
}

}