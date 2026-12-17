#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>

#include "hooks/native_exception_chain.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

using namespace vector_platform::game;

extern "C" {
extern uintptr_t vector_native_stack_enter_original;
extern uintptr_t vector_native_stack_leave_original;
void vector_native_stack_enter();
void vector_native_stack_leave();
}

namespace {

thread_local ExceptionStackBounds native_bounds{};
thread_local ExceptionStackBounds game_bounds{};
thread_local unsigned handled{};
thread_local bool nesting{};
thread_local ExceptionRegistration* game_record{};

void set_bounds(ExceptionStackBounds bounds) {
    __writefsdword(8, static_cast<unsigned long>(bounds.limit));
    __writefsdword(4, static_cast<unsigned long>(bounds.base));
}

extern "C" void __cdecl enter_native_stack() { set_bounds(native_bounds); }
extern "C" void __cdecl leave_native_stack() { set_bounds(game_bounds); }
extern "C" void __cdecl native_body();

extern "C" __declspec(naked) void native_bridge() {
    __asm {
        push esi
        push edi
        call vector_native_stack_enter
        call native_body
        call vector_native_stack_leave
        pop edi
        pop esi
        ret
    }
}

void handled_native_exception() {
    __try {
        RaiseException(0xe0425601, 0, 0, nullptr);
    } __except (GetExceptionCode() == 0xe0425601 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        ++handled;
    }
}

extern "C" void __cdecl native_body() {
    handled_native_exception();
    if (!nesting) {
        nesting = true;
        const auto native_head = __readfsdword(0);
        const auto previous = game_record->next;
        game_record->next = native_head;
        set_bounds(game_bounds);
        vector_set_exception_chain(reinterpret_cast<uintptr_t>(game_record));
        native_bridge();
        vector_set_exception_chain(native_head);
        set_bounds(native_bounds);
        game_record->next = previous;
        nesting = false;
    }
}

bool native_handler_survives_nested_game_calls() {
    auto* memory = static_cast<ExceptionRegistration*>(VirtualAlloc(nullptr, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!memory) return false;
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    native_bounds = {reinterpret_cast<uintptr_t>(tib->StackLimit), reinterpret_cast<uintptr_t>(tib->StackBase)};
    game_bounds = {reinterpret_cast<uintptr_t>(memory), reinterpret_cast<uintptr_t>(memory) + 65536};
    const auto original_head = __readfsdword(0);
    game_record = memory;
    *game_record = {original_head, 0};
    handled = 0;
    set_bounds(game_bounds);
    vector_set_exception_chain(reinterpret_cast<uintptr_t>(memory));
    native_bridge();
    const auto restored_head = __readfsdword(0);
    vector_set_exception_chain(original_head);
    set_bounds(native_bounds);
    const auto passed = restored_head == reinterpret_cast<uintptr_t>(memory) && handled == 2;
    VirtualFree(memory, 0, MEM_RELEASE);
    return passed;
}

bool chain_boundaries_reject_invalid_records() {
    std::array<ExceptionRegistration, 3> suspended{};
    std::array<ExceptionRegistration, 2> native{};
    const auto address = [](const auto* value) { return reinterpret_cast<uintptr_t>(value); };
    const ExceptionStackBounds source{address(suspended.data()), address(suspended.data() + suspended.size())};
    const ExceptionStackBounds destination{address(native.data()), address(native.data() + native.size())};
    suspended[0].next = address(&suspended[1]);
    suspended[1].next = address(&native[0]);
    uintptr_t result{};
    if (!find_native_exception_head(address(&suspended[0]), source, destination, result) || result != address(&native[0])) return false;
    if (find_native_exception_head(address(&suspended[0]) + 1, source, destination, result)) return false;
    suspended[1].next = address(&suspended[0]);
    if (find_native_exception_head(address(&suspended[0]), source, destination, result)) return false;
    suspended[0].next = source.base - sizeof(uintptr_t);
    if (find_native_exception_head(address(&suspended[0]), source, destination, result)) return false;
    suspended[0].next = exception_chain_end;
    return find_native_exception_head(address(&suspended[0]), source, destination, result) && result == exception_chain_end;
}

bool attaching_inside_an_existing_native_call_preserves_its_return() {
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    native_bounds = {reinterpret_cast<uintptr_t>(tib->StackLimit), reinterpret_cast<uintptr_t>(tib->StackBase)};
    game_bounds = native_bounds;
    const auto head = __readfsdword(0);
    vector_native_stack_leave();
    return __readfsdword(0) == head;
}

bool unsupported_transition_calls_are_not_modified() {
    auto* image = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x70000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!image) return false;
    constexpr std::array<unsigned char, 5> entering{0xe8, 0x73, 0xfb, 0xff, 0xff};
    constexpr std::array<unsigned char, 5> leaving{0xe8, 0x42, 0xfb, 0xff, 0xff};
    std::memcpy(image + 0x69348, entering.data(), entering.size());
    image[0x693a9] = 0xcc;
    bool rejected = false;
    try {
        install_native_exception_chain_repair(reinterpret_cast<uintptr_t>(image));
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    const auto preserved = std::memcmp(image + 0x69348, entering.data(), entering.size()) == 0
        && image[0x693a9] == 0xcc;
    std::memcpy(image + 0x693a9, leaving.data(), leaving.size());
    bool accepted = false;
    try {
        install_native_exception_chain_repair(reinterpret_cast<uintptr_t>(image));
        install_native_exception_chain_repair(reinterpret_cast<uintptr_t>(image));
        accepted = image[0x69348] == 0xe8 && image[0x693a9] == 0xe8
            && std::memcmp(image + 0x69348, entering.data(), entering.size()) != 0
            && std::memcmp(image + 0x693a9, leaving.data(), leaving.size()) != 0;
    } catch (...) {
        accepted = false;
    }
    image[0x69348] = 0xcc;
    bool changed_repair_rejected = false;
    try {
        install_native_exception_chain_repair(reinterpret_cast<uintptr_t>(image));
    } catch (const std::runtime_error&) {
        changed_repair_rejected = image[0x69348] == 0xcc;
    }
    VirtualFree(image, 0, MEM_RELEASE);
    return rejected && preserved && accepted && changed_repair_rejected;
}

}

int main() {
    if (!unsupported_transition_calls_are_not_modified()) {
        std::fputs("Native gateway installation ownership check failed\n", stderr);
        return 1;
    }
    vector_native_stack_enter_original = reinterpret_cast<uintptr_t>(enter_native_stack);
    vector_native_stack_leave_original = reinterpret_cast<uintptr_t>(leave_native_stack);
    if (!chain_boundaries_reject_invalid_records()) {
        std::fputs("Native exception-chain boundary check failed\n", stderr);
        return 1;
    }
    if (!attaching_inside_an_existing_native_call_preserves_its_return()) {
        std::fputs("An existing native return changed after attachment\n", stderr);
        return 1;
    }
    if (!native_handler_survives_nested_game_calls()) {
        std::fputs("Native exception delivery or nested restoration failed\n", stderr);
        return 1;
    }
    bool first = false;
    bool second = false;
    std::thread a([&] { first = native_handler_survives_nested_game_calls(); });
    std::thread b([&] { second = native_handler_survives_nested_game_calls(); });
    a.join();
    b.join();
    if (!first || !second) {
        std::fputs("Native exception-chain thread isolation failed\n", stderr);
        return 1;
    }
    std::puts("Native stack exception delivery, nested restoration and thread ownership passed");
    return 0;
}