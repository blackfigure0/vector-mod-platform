#include "game_aim.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string_view>
#include <utility>

namespace vector_platform::game {
namespace {

using Method = void (__thiscall*)(Address);
using Position = std::array<double, 3>;
constexpr Address model_table = 0x256A3C;
constexpr Address visit_method = 0x37B80;
constexpr std::size_t visit_slot = 1 + 0x130 / sizeof(Address);
constexpr std::array<std::string_view, 8> names{"NShoulder_1", "NHead", "NHeadF", "NElbow_1", "NWrist_1",
                                               "NKnuckles_1", "NFingertips_1", "NKnucklesS_1"};
constexpr std::array offsets{std::array{30., 0.}, std::array{60., 0.}, std::array{70., 0.},
                             std::array{80., 0.}, std::array{70., 8.75}};
constexpr std::size_t first_joint = 3;
std::atomic<Address> original_visit{};

template<class Value>
void store(Address address, const Value& value) noexcept {
    *reinterpret_cast<Value*>(address) = value;
}

std::array<Address, names.size()> bones(Address model) noexcept {
    const auto begin = get(model + 0x174);
    const auto end = get(model + 0x178);
    std::array<Address, 128> entries{};
    std::array<Address, names.size()> result{};
    if (!begin || end <= begin || (end - begin) % sizeof(Address) || end - begin > sizeof(entries)
        || !read(begin, entries.data(), end - begin)) return {};

    const auto count = (end - begin) / sizeof(Address);
    for (std::size_t index = 0; index < count; ++index) {
        const auto bone = entries[index];
        if (!bone) continue;
        const auto start = get(bone + 0x40);
        const auto stop = get(bone + 0x44);
        char name[16]{};
        if (!start || stop <= start || stop - start >= sizeof(name) || !read(start, name, stop - start)) continue;
        const auto found = std::ranges::find(names, std::string_view(name, stop - start));
        if (found != names.end()) result[static_cast<std::size_t>(found - names.begin())] = bone;
    }
    return result;
}

void refresh_model(Address image, Address model) noexcept {
    reinterpret_cast<Method>(image + 0x96BD0)(model);
    reinterpret_cast<Method>(image + 0x93BF0)(model);
}

}

thread_local AimVisual* AimVisual::bound_{};

bool AimVisual::set(Address model, float weight) noexcept {
    if (!model || !std::isfinite(weight) || weight <= 0) {
        clear();
        return false;
    }
    if (!bind(model)) return false;
    pose_size_ = 0;
    weight_ = std::min(weight, 1.0f);
    return true;
}

bool AimVisual::bind(Address model) noexcept {
    if (model != model_) clear();
    if (!model_) {
        if (bound_ || get(model) != image_ + model_table
            || !read(image_ + model_table - sizeof(Address), table_.data(), sizeof(table_))
            || table_[visit_slot] != image_ + visit_method) return false;
        original_visit.store(table_[visit_slot], std::memory_order_release);
        table_[visit_slot] = reinterpret_cast<Address>(&visit);
        reinterpret_cast<Method>(image_ + 0x38310)(model);
        model_ = model;
        bound_ = this;
        store(model_, reinterpret_cast<Address>(table_.data() + 1));
    }
    return true;
}

bool AimVisual::pose(Address model, Address actor, Address controller, Address animation,
                     std::span<const Address> nodes, size_t pivot_index, const vmod_local_pose& target,
                     const vmod_scene_frame& original) noexcept {
    for (size_t index = 0; index < nodes.size(); ++index) {
        for (size_t axis = 0; axis < 3; ++axis) {
            const auto value = target.points[index][axis];
            if (!std::isfinite(value) || std::abs(value - original.points[index][axis]) > 400.f) {
                clear_pose();
                return false;
            }
        }
    }
    if (!bind(model)) return false;
    for (size_t index = 0; index < nodes.size(); ++index) {
        pose_[index].address = nodes[index];
        for (size_t axis = 0; axis < 3; ++axis) {
            pose_[index].position[axis] = target.points[index][axis];
        }
    }
    actor_ = actor;
    controller_ = controller;
    animation_ = animation;
    pose_size_ = nodes.size();
    pivot_index_ = pivot_index;
    if (pivot_index_ < pose_size_) std::ranges::copy(original.points[pivot_index_], captured_pivot_.begin());
    weight_ = 0;
    return true;
}

void AimVisual::clear_pose() noexcept {
    if (pose_size_) clear();
}

void AimVisual::clear() noexcept {
    const auto model = std::exchange(model_, 0);
    weight_ = 0;
    pose_size_ = 0;
    if (!model) return;
    if (get(model) == reinterpret_cast<Address>(table_.data() + 1)) {
        store(model, image_ + model_table);
    }
    if (bound_ == this) bound_ = nullptr;
    reinterpret_cast<Method>(image_ + 0x38300)(model);
}

void __fastcall AimVisual::visit(Address model, void*) noexcept {
    const auto owner = bound_;
    if (owner && owner->model_ == model && !owner->visiting_) {
        owner->draw(model);
    } else if (const auto native = original_visit.load(std::memory_order_acquire)) {
        reinterpret_cast<Method>(native)(model);
    }
}

void AimVisual::draw(Address model) noexcept {
    if (pose_size_) {
        draw_pose(model);
        return;
    }
    const auto original = reinterpret_cast<Method>(image_ + visit_method);
    const auto joints = bones(model);
    if (std::ranges::find(joints, Address{}) != joints.end()) {
        original(model);
        return;
    }
    const auto shoulder = get<Position>(joints[0]);
    const auto direction = get<double>(joints[2]) >= get<double>(joints[1]) ? 1. : -1.;
    std::array<Position, offsets.size()> saved{};
    for (std::size_t index = 0; index < offsets.size(); ++index) {
        const auto joint = joints[first_joint + index];
        saved[index] = get<Position>(joint);
        const auto [x, y] = offsets[index];
        const Position target{shoulder[0] + direction * x, shoulder[1] + y, shoulder[2]};
        Position pose{};
        for (std::size_t axis = 0; axis < pose.size(); ++axis) {
            pose[axis] = std::lerp(saved[index][axis], target[axis], static_cast<double>(weight_));
        }
        store(joint, pose);
    }
    visiting_ = true;
    refresh_model(image_, model);
    original(model);
    for (std::size_t index = 0; index < saved.size(); ++index) {
        store(joints[first_joint + index], saved[index]);
    }
    refresh_model(image_, model);
    visiting_ = false;
}

void AimVisual::draw_pose(Address model) noexcept {
    const auto original = reinterpret_cast<Method>(image_ + visit_method);
    const auto view = context(image_);
    if (view.pending || !is_track_scene(image_, view.scene) || get<uint8_t>(view.scene + 0x108)
        || get<uint8_t>(view.main_game + 0xF0) || local_player(image_, view) != actor_
        || get(actor_ + 8) != model || get(actor_ + 0x2C) != controller_
        || get(controller_ + 0x10) != animation_) {
        original(model);
        return;
    }
    std::array<Position, VMOD_SCENE_POINTS> saved{};
    const auto joints = std::span(pose_).first(pose_size_);
    for (size_t index = 0; index < joints.size(); ++index) {
        if (!read(joints[index].address, saved[index].data(), sizeof(Position))
            || !std::ranges::all_of(saved[index], [](double axis) { return std::abs(axis) <= 1e7; })) {
            original(model);
            return;
        }
    }
    Position translation{};
    if (pivot_index_ < joints.size()) {
        for (size_t axis = 0; axis < translation.size(); ++axis) {
            translation[axis] = saved[pivot_index_][axis] - captured_pivot_[axis];
        }
    }
    for (const auto& joint : joints) {
        auto position = joint.position;
        for (size_t axis = 0; axis < position.size(); ++axis) position[axis] += translation[axis];
        store(joint.address, position);
    }
    visiting_ = true;
    refresh_model(image_, model);
    original(model);
    for (size_t index = 0; index < joints.size(); ++index) store(joints[index].address, saved[index]);
    refresh_model(image_, model);
    visiting_ = false;
}

}