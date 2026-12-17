#include <cstdint>
#include <cstdlib>
#include <iostream>

extern "C" {
extern uintptr_t vector_update_original;
extern uintptr_t vector_update_resume;
extern uintptr_t vector_frame_original;
void vector_update_hook();
void vector_frame_hook();

uintptr_t expected_stack{};
uintptr_t observed_stack{};
unsigned updates{};
unsigned captures{};
unsigned native_frames{};
bool capture_preceded_native_frame{};

void __cdecl vector_capture_tick() noexcept { ++captures; }
void __cdecl vector_update_tick() noexcept { ++updates; }

void __cdecl native_frame() noexcept {
    capture_preceded_native_frame = captures == 1 && native_frames == 0 && updates == 0;
    ++native_frames;
}

__declspec(naked) void original() {
    __asm {
        mov observed_stack, esp
        ret
    }
}

__declspec(naked) void invoke() {
    __asm {
        lea eax, [esp - 4]
        mov expected_stack, eax
        mov vector_update_resume, offset resume
        call vector_update_hook
    resume:
        ret
    }
}
}

int main() {
    vector_frame_original = reinterpret_cast<uintptr_t>(&native_frame);
    vector_frame_hook();
    if (!capture_preceded_native_frame || captures != 1 || native_frames != 1 || updates != 0) {
        std::cerr << "Capture must run before the first native frame and before its update callback.\n";
        return EXIT_FAILURE;
    }
    vector_update_original = reinterpret_cast<uintptr_t>(&original);
    invoke();
    if (updates != 1 || observed_stack != expected_stack) {
        std::cerr << "A native frame callee must observe the original call stack. Expected "
                  << expected_stack << ", observed " << observed_stack << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}