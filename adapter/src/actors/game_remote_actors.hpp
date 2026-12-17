#pragma once

#include "game_actor.hpp"
#include "rendering/game_phantom_composite.hpp"
#include "game_remote_model.hpp"
#include "game_remote_renderer.hpp"

#include <span>
#include <string>
#include <vector>

namespace vector_platform::game {

class RemoteActors final {
public:
    RemoteActors(Address image, PhantomComposite& composite, PhantomComposite::StackCall stack_call = nullptr) noexcept;
    ~RemoteActors() { clear(); }
    RemoteActors(const RemoteActors&) = delete;
    RemoteActors& operator=(const RemoteActors&) = delete;

    vmod_status draw(const Root&, uint64_t generation, std::span<const vmod_remote_actor>, const SceneActor&,
                     float opacity, std::span<const float> opacities) noexcept;
    void synchronize(const Root&, uint64_t generation) noexcept;
    vmod_status prepare_infected(const Root&, uint64_t generation) noexcept;
    void clear() noexcept;

private:
    struct Binding {
        Address root;
        Address scene;
        Address manager;
        Address actor;
        Address parent;
        uint64_t generation;
        bool operator==(const Binding&) const = default;
    };

    struct Node {
        Address address;
        std::string name;
        std::array<double, 3> pivot_offset;
        int point_index = -1;
        bool derived = false;
    };

    struct Graph {
        Address object = 0;
        float opacity = 1.f;
        uint32_t player = 0;
        uint32_t rgb = 0;
        vmod_player_model outfit{};
        bool visible = false;
        bool shocked = false;
        bool native = true;
        bool pose_requires_native = false;
        bool capturable = false;
        unsigned capture_attempts = 0;
        std::vector<Node> nodes;
        std::vector<std::array<char, 65>> pose_layout;
        std::vector<NodePosition> positions;
        int pivot_index = -1;
        SkinnedModel model;
    };

    struct RejectedPose {
        uint32_t player = 0;
        uint32_t rgb = 0;
        vmod_player_model outfit{};
        std::vector<std::array<char, 65>> names;
    };

    [[nodiscard]] Binding binding(const Root&, uint64_t generation) const noexcept;
    bool create(Graph&, size_t slot, const vmod_remote_actor&);
    bool construct(Graph&, const vmod_remote_actor&, Address parent);
    void retire(Graph&, size_t slot) noexcept;
    bool map_pose(Graph&, const vmod_remote_actor&);
    bool rejected(const vmod_remote_actor&) const noexcept;
    void remember_rejection(const vmod_remote_actor&);
    void position(Graph&, const vmod_remote_actor&) noexcept;
    void apply(const Graph&) noexcept;
    void capture(Graph&, size_t slot);
    void make_native(Graph&, size_t slot) noexcept;
    void clear_models() noexcept;
    void detach(Graph&, size_t slot) noexcept;
    void sweep() noexcept;
    void render() noexcept;
    bool attach_group(Address&) noexcept;
    void detach_group(Address&) noexcept;
    static void __fastcall visit_group(Address node, void*) noexcept;

    Address image_;
    PhantomComposite& composite_;
    NativeModel native_model_;
    RemoteRenderer renderer_;
    Binding binding_{};
    Address group_{}, original_table_{};
    std::array<Address, 0x1C4 / sizeof(Address)> group_table_{};
    float opacity_ = 1.f;
    bool individual_ = false;
    vmod_status render_status_ = VMOD_OK;
    static thread_local RemoteActors* grouped_;
    std::array<Graph, VMOD_REMOTE_ACTOR_LIMIT> graphs_{};
    std::array<Graph, VMOD_REMOTE_ACTOR_LIMIT> prepared_{};
    bool preparing_ = false;
    std::vector<uint8_t> order_;
    std::vector<RemoteDrawItem> items_;
    Binding rejection_binding_{};
    std::array<RejectedPose, VMOD_REMOTE_ACTOR_LIMIT> rejected_{};
    size_t next_rejection_ = 0;
    size_t rejection_count_ = 0;
};

}