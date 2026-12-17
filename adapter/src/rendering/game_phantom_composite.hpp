#pragma once

#include "hooks/native_exception_chain.hpp"

#include <memory>

namespace vector_platform::game {

class PhantomComposite final {
public:
    using StackCall = bool (*)(NativeStackCallback, void*) noexcept;
    explicit PhantomComposite(StackCall stack_call = nullptr) noexcept;
    ~PhantomComposite();
    PhantomComposite(const PhantomComposite&) = delete;
    PhantomComposite& operator=(const PhantomComposite&) = delete;

    bool available() noexcept;
    bool capture() noexcept;
    void blend(float opacity) noexcept;

private:
    struct Renderer;
    bool call(NativeStackCallback callback, void* context) const noexcept;
    StackCall stack_call_;
    std::unique_ptr<Renderer> renderer_;
};

}