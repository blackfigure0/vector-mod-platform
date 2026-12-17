#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <uuids.h>

#include "native_music_player.hpp"
#include "call_site.hpp"
#include "thread_pause.hpp"

#include <array>
#include <atomic>
#include <stdexcept>

namespace vector_platform::game {
namespace {

constexpr uintptr_t player_initialize_call = 0x53D03;
constexpr uintptr_t player_uninitialize_jump = 0x541E5;
constexpr uintptr_t initialize_import = 0x90478;
constexpr uintptr_t uninitialize_import = 0x90474;

using InitializeApartment = HRESULT (__stdcall*)(void*);

const InitializeApartment* original_initialize{};
std::atomic<bool> installed = false;
std::atomic<IUnknown*> object_thread_graph = nullptr;
thread_local bool player_apartment_retained = false;

void retain_object_thread_graph() noexcept {
    if (object_thread_graph.load()) return;
    IUnknown* graph{};
    if (FAILED(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown,
                                reinterpret_cast<void**>(&graph)))) {
        return;
    }
    IUnknown* absent = nullptr;
    if (!object_thread_graph.compare_exchange_strong(absent, graph)) graph->Release();
}

void retain_player_apartment() noexcept {
    if (player_apartment_retained) return;
    player_apartment_retained = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    if (player_apartment_retained) retain_object_thread_graph();
}

HRESULT __stdcall initialize_player_apartment(void* reserved) noexcept {
    const auto result = (*original_initialize)(reserved);
    if (SUCCEEDED(result)) retain_player_apartment();
    return result;
}

const InitializeApartment player_initialize_entry = initialize_player_apartment;

}

void install_native_music_player_repair(uintptr_t executable) {
    auto initialize = ImagePatch::indirect(executable + player_initialize_call, IndirectTransfer::call,
                                           executable + initialize_import,
                                           reinterpret_cast<uintptr_t>(&player_initialize_entry));
    if (installed.load()) {
        if (!initialize.matches(true)) {
            throw std::runtime_error("Vector's installed music player repair was changed");
        }
        return;
    }
    const auto uninitialize = ImagePatch::indirect(executable + player_uninitialize_jump, IndirectTransfer::jump,
                                                   executable + uninitialize_import, executable + uninitialize_import);
    const std::array sites{executable + player_initialize_call};
    ThreadPause pause(sites);
    if (!initialize.matches(false) || !uninitialize.matches(false)) {
        throw std::runtime_error("Vector's music player apartment calls do not match the supported executable");
    }
    original_initialize = reinterpret_cast<const InitializeApartment*>(executable + initialize_import);
    if (!initialize.replace(true)) {
        const auto restored = initialize.matches(false) || initialize.replace(false);
        throw std::runtime_error(restored ? "Cannot install Vector's music player repair"
                                          : "Cannot install or remove Vector's music player repair");
    }
    installed.store(true);
}

}