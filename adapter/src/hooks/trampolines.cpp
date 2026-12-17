#include <cstdint>

extern "C" {
uintptr_t vector_frame_original = 0;
uintptr_t vector_update_original = 0;
uintptr_t vector_update_resume = 0;
float vector_camera_view_scale = 1.0f;

void __cdecl vector_capture_tick() noexcept;
void __cdecl vector_update_tick() noexcept;
}

#if defined(_MSC_VER)
extern "C" __declspec(naked) void vector_camera_view_initial_scale() {
    __asm {
        push eax
        mov eax, dword ptr [vector_camera_view_scale]
        mov dword ptr [esp + 8], eax
        pop eax
        ret
    }
}

extern "C" __declspec(naked) void vector_camera_view_scale_store() {
    __asm {
        mulss xmm3, dword ptr [vector_camera_view_scale]
        movss dword ptr [esp + 4], xmm3
        ret
    }
}

extern "C" __declspec(naked) void vector_frame_hook() {
    __asm {
        pushfd
        pushad
        mov ebp, esp
        sub esp, 544
        and esp, -16
        fxsave [esp]
        cld
        call vector_capture_tick
        fxrstor [esp]
        mov esp, ebp
        popad
        popfd
        jmp dword ptr [vector_frame_original]
    }
}

extern "C" __declspec(naked) void vector_update_hook() {
    __asm {
        mov dword ptr [esp], offset native_return
        jmp dword ptr [vector_update_original]
    native_return:
        pushfd
        pushad
        mov ebp, esp
        sub esp, 544
        and esp, -16
        fxsave [esp]
        cld
        call vector_update_tick
        fxrstor [esp]
        mov esp, ebp
        popad
        popfd
        jmp dword ptr [vector_update_resume]
    }
}
#else
#define SAVE_CPU "pushfl\npushal\nmovl %esp, %ebp\nsubl $544, %esp\nandl $-16, %esp\nfxsave (%esp)\ncld\n"
#define LOAD_CPU "fxrstor (%esp)\nmovl %ebp, %esp\npopal\npopfl\n"

extern "C" __attribute__((naked)) void vector_camera_view_initial_scale() {
    __asm__("pushl %eax\nmovl _vector_camera_view_scale, %eax\nmovl %eax, 8(%esp)\npopl %eax\nret\n");
}

extern "C" __attribute__((naked)) void vector_camera_view_scale_store() {
    __asm__("mulss _vector_camera_view_scale, %xmm3\nmovss %xmm3, 4(%esp)\nret\n");
}

extern "C" __attribute__((naked)) void vector_frame_hook() {
    __asm__(SAVE_CPU "calll _vector_capture_tick\n" LOAD_CPU "jmpl *_vector_frame_original\n");
}

extern "C" __attribute__((naked)) void vector_update_hook() {
    __asm__("movl $1f, (%esp)\njmpl *_vector_update_original\n1:\n" SAVE_CPU "calll _vector_update_tick\n" LOAD_CPU "jmpl *_vector_update_resume\n");
}
#endif