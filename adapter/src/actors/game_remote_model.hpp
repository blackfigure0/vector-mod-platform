#ifndef VECTOR_ADAPTER_GAME_REMOTE_MODEL_HPP
#define VECTOR_ADAPTER_GAME_REMOTE_MODEL_HPP

#include "core/game.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace vector_platform::game {

struct ModelVertex {
    std::array<float, 4> reference{};
    std::array<float, 4> shape{};
    std::array<float, 3> surface{};
    std::array<uint8_t, 4> color{};
};
static_assert(sizeof(ModelVertex) == 48);

enum class VertexRole : uint8_t { first_cap, second_cap, segment, node };
enum class SurfaceKind : uint8_t { first_texture, second_texture, solid };
enum class ModelPart : uint8_t { first_batch, second_batch, fill };

struct PlanarPoint {
    double x{}, y{};
};

using NodePosition = std::array<double, 3>;

struct WorldBounds {
    float left{}, bottom{}, right{}, top{};
};

struct ModelCapsule {
    uint16_t first{}, second{};
    float first_margin{}, second_margin{};
};

using QuadCorners = std::array<std::array<float, 2>, 4>;

struct ModelQuad {
    uint16_t capsule{};
    VertexRole role{};
    bool hidden{};
    QuadCorners shape{};
    QuadCorners coordinates{};
    std::array<std::array<uint8_t, 4>, 4> colors{};
};

struct ModelTriangle {
    std::array<uint16_t, 3> nodes{};
};

struct NodeBlend {
    uint16_t source{};
    double weight{};
};

struct ModelDescription {
    size_t primary_count{};
    std::vector<std::vector<NodeBlend>> secondary;
    std::vector<ModelCapsule> capsules;
    std::array<ModelPart, 3> order{ModelPart::first_batch, ModelPart::second_batch, ModelPart::fill};
    std::array<std::vector<ModelQuad>, 2> batches;
    std::vector<ModelTriangle> triangles;
    std::array<uint8_t, 3> fill{};
    std::array<uint32_t, 2> blend{};
};

class SkinnedModel final {
public:
    static constexpr size_t node_limit = 128;
    static constexpr size_t vertex_limit = 2048;
    static constexpr size_t index_limit = 3072;

    SkinnedModel() = default;
    explicit SkinnedModel(ModelDescription);

    [[nodiscard]] bool valid() const noexcept { return !vertices_.empty(); }
    [[nodiscard]] size_t node_count() const noexcept { return description_.primary_count + description_.secondary.size(); }
    [[nodiscard]] const ModelDescription& description() const noexcept { return description_; }
    [[nodiscard]] std::span<const ModelVertex> vertices() const noexcept { return vertices_; }
    [[nodiscard]] std::span<const uint16_t> indices() const noexcept { return indices_; }

    bool skin(std::span<const NodePosition> primary, double height, std::span<float> nodes) const noexcept;
    [[nodiscard]] WorldBounds bounds(std::span<const float> nodes) const noexcept;

    static bool place(std::span<const float> nodes, const ModelCapsule&, const ModelQuad&, size_t corner,
                      std::array<float, 2>& position) noexcept;
    static bool fit(std::span<const float> nodes, const ModelCapsule&, const QuadCorners& corners, ModelQuad&) noexcept;

private:
    struct ShapeBounds {
        float left{}, bottom{}, right{}, top{};
        bool visible{};
    };

    void build();

    ModelDescription description_;
    std::vector<ModelVertex> vertices_;
    std::vector<uint16_t> indices_;
    std::vector<std::array<ShapeBounds, 3>> capsule_bounds_;
    std::vector<uint16_t> fill_nodes_;
};

enum class CaptureResult { ready, retry, unsupported };

class NativeModel final {
public:
    explicit NativeModel(Address image) noexcept : image_(image) {}

    CaptureResult capture(Address object, SkinnedModel&) const;
    [[nodiscard]] double height() const noexcept;
    [[nodiscard]] uint32_t texture_name(Address texture) const noexcept;
    [[nodiscard]] std::array<Address, 2> textures(Address object) const noexcept;

private:
    struct Layout;
    struct Sample;

    bool read_layout(Address object, Layout&) const;
    bool read_batch(Address object, size_t slot, Layout&) const;
    bool identity_node(Address node) const noexcept;
    bool sample(Address object, const Layout&, std::span<const PlanarPoint> primary, double depth_shift, Sample&) const;
    void write_primary(const Layout&, std::span<const PlanarPoint> positions, double depth_shift) const noexcept;
    void refresh(Address object) const noexcept;

    Address image_;
};

}

#endif