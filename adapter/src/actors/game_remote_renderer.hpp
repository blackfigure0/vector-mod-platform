#ifndef VECTOR_ADAPTER_GAME_REMOTE_RENDERER_HPP
#define VECTOR_ADAPTER_GAME_REMOTE_RENDERER_HPP

#include "rendering/game_gl.hpp"
#include "rendering/game_phantom_composite.hpp"
#include "game_remote_model.hpp"

#include <vmod/abi/scene.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vector_platform::game {

enum class RemotePassKind : uint8_t { direct, layer, copy };
enum class RemoteRenderResult : uint8_t { complete, retry_native, failed };

struct RemotePlanItem {
    bool requires_copy{};
    float opacity{1.f};
    gl::PixelRect rect;
};

struct RemotePass {
    RemotePassKind kind{};
    uint16_t first{};
    uint16_t count{};
    float opacity{1.f};
};

struct RemotePlan {
    std::vector<RemotePass> passes;
    std::vector<uint16_t> members;
};

void plan_remote_passes(std::span<const RemotePlanItem>, bool shared, bool layered, RemotePlan&);
gl::PixelRect project_bounds(const WorldBounds&, const std::array<float, 16>& matrix, const gl::PixelRect& mapped) noexcept;
bool supports_layer_depth(const std::array<float, 16>& matrix, bool depth_test, GLenum function) noexcept;
bool supports_layer_alpha(GLint alpha_bits, GLboolean alpha_write) noexcept;

struct RemoteDrawItem {
    Address object{};
    uint16_t slot{};
    bool native{};
    float opacity{1.f};
};

class RemoteRenderer final {
public:
    static constexpr size_t slots = VMOD_REMOTE_ACTOR_LIMIT;
    static constexpr size_t node_stride = SkinnedModel::node_limit * 2;

    RemoteRenderer(Address image, PhantomComposite& composite, PhantomComposite::StackCall stack_call) noexcept;
    ~RemoteRenderer();
    RemoteRenderer(const RemoteRenderer&) = delete;
    RemoteRenderer& operator=(const RemoteRenderer&) = delete;

    bool available() noexcept;
    bool translucency_available() noexcept;
    void assign(size_t slot, const SkinnedModel&, std::array<uint32_t, 2> textures) noexcept;
    void release(size_t slot) noexcept;
    [[nodiscard]] std::span<float> nodes(size_t slot) noexcept;
    RemoteRenderResult render(std::span<const RemoteDrawItem>, bool shared, float shared_opacity) noexcept;

    struct Device;
    struct Frame;
    struct Draw;

private:
    bool call(NativeStackCallback, void*) const noexcept;
    void visit(Address object) const noexcept;
    bool projection(std::array<float, 16>& matrix) const noexcept;
    void build_indices(std::span<const RemoteDrawItem>) noexcept;
    bool execute(Frame&, bool gpu) noexcept;

    Address image_;
    PhantomComposite& composite_;
    PhantomComposite::StackCall stack_call_;
    std::unique_ptr<Device> device_;
    std::unique_ptr<Frame> frame_;
    std::array<const SkinnedModel*, slots> models_{};
    std::array<uint64_t, slots> revisions_{};
    std::array<std::array<uint32_t, 2>, slots> texture_names_{};
    std::vector<float> nodes_;
    uint64_t next_revision_ = 1;
};

}

#endif