#ifndef VECTOR_ADAPTER_NATIVE_BINDINGS_HPP
#define VECTOR_ADAPTER_NATIVE_BINDINGS_HPP

#include "game.hpp"

namespace vector_platform::game {

template<class Function>
struct NativeFunction {
    Address rva;

    Function at(Address image) const noexcept {
        return reinterpret_cast<Function>(image + rva);
    }
};

template<class Function>
struct NativeMethodSlot {
    Address offset;

    Function of(Address object) const noexcept {
        return reinterpret_cast<Function>(get(get(object) + offset));
    }
};

}

#endif