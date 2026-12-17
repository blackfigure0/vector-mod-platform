#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_wardrobe.hpp"
#include "ui/hunter/game_hunter_indicator.hpp"
#include "core/native_bindings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address graph_start = 0x108;
constexpr Address graph_end = 0xB98;
constexpr Address nodes_offset = 0x174;
constexpr Address pivot_offset = 0x1F0;
constexpr Address center_of_mass_offset = 0x204;
constexpr Address owner_offset = 0xB9C;
constexpr size_t node_limit = 128;
constexpr std::array<Address, 3> helpers{0x1FC, 0x200, 0x228};
constexpr std::array<Address, 2> sprite_batches{0xB90, 0xB94};
constexpr Address name_offset = 0x40;
constexpr Address contact_offset = 0x84;
constexpr Address current_position = 0;
constexpr Address previous_position = 0x18;

using Position = std::array<double, 3>;
using NodeMotion = std::array<Position, 2>;
template<class Value>
void store(Address address, const Value& value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

class WritableMemory final {
public:
    bool contains(Address address, size_t bytes) noexcept {
        for (const auto& region : regions_) {
            if (address >= region.start && address - region.start < region.size
                && bytes <= region.size - (address - region.start)) return true;
        }
        MEMORY_BASIC_INFORMATION page{};
        if (!address || !VirtualQuery(reinterpret_cast<void*>(address), &page, sizeof(page))
            || page.State != MEM_COMMIT || (page.Protect & PAGE_GUARD)) return false;
        const auto protection = page.Protect & 0xff;
        if (protection != PAGE_READWRITE && protection != PAGE_WRITECOPY
            && protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY) return false;
        const Region region{reinterpret_cast<Address>(page.BaseAddress), page.RegionSize};
        regions_[next_++ % regions_.size()] = region;
        return address >= region.start && address - region.start < region.size
            && bytes <= region.size - (address - region.start);
    }

private:
    struct Region { Address start; size_t size; };
    std::array<Region, 16> regions_{};
    size_t next_{};
};

bool writable(Address address, size_t bytes) noexcept {
    return WritableMemory{}.contains(address, bytes);
}

struct NativeRange {
    Address start;
    Address end;
    Address limit;
};
static_assert(sizeof(NativeRange) == 12);

using NativeMethod = void (__thiscall*)(Address);
using Constructor = Address (__thiscall*)(Address, Address, const NativeRange*, uint32_t, Address, uint32_t, double);

struct WardrobeBindings {
    NativeFunction<NativeMethod> retain{0x38310};
    NativeFunction<NativeMethod> release{0x38300};
    NativeFunction<void (__thiscall*)(Address, uint32_t)> remove_from_parent{0x372D0};
    NativeFunction<void (__thiscall*)(Address, Address, int)> add_batch{0x364F0};
    NativeFunction<int (__thiscall*)(Address)> current_frame{0x8AC40};
    NativeFunction<void (__thiscall*)(Address, Address, uint32_t, int)> apply_clip{0x8B050};
    NativeFunction<NativeMethod> refresh_geometry{0x96BD0};
    NativeFunction<NativeMethod> refresh_layers{0x93BF0};
    NativeFunction<void (__thiscall*)(Address, uint32_t)> set_visible{0x972F0};
    NativeFunction<Address (__cdecl*)(size_t)> allocate{0x1E92A0};
    NativeFunction<Constructor> construct{0x92E40};
    size_t model_size = 0xBA0;
    Address model_color = 0xB8C;
    Address parent = 0xAC;
    Address layer_visible = 0xD3;
    Address actor_animation = 0x2C;
    Address animation_actor = 8;
    Address animation_clip = 0x10;
};

constexpr WardrobeBindings wardrobe_bindings{};
struct ArchiveBindings {
    NativeFunction<void (__cdecl*)()> initialize{0x1D8E4C};
    NativeFunction<Address (__cdecl*)(size_t)> allocate{0x1D8122};
    NativeFunction<void (__cdecl*)(Address)> free{0x1D8132};
    NativeFunction<Address (__thiscall*)(Address)> construct{0x1D8142};
    NativeFunction<void (__thiscall*)(Address)> destroy{0x1D81AC};
    NativeFunction<int (__thiscall*)(Address, const void*, int, uint32_t)> open{0x1D8DC2};
    Address table = 0x2E61A8;
    Address initialized = 0x2E6229;
    Address count = 0x2E622C;
    size_t object_size = 0x47C;
    unsigned capacity = 32;
};

constexpr ArchiveBindings archive_bindings{};

struct Node {
    Address address{};
    std::array<char, 96> name{};
    size_t name_size{};
};

struct Graph {
    std::array<Node, node_limit> nodes{};
    size_t count{};
    std::array<Address, 2> batches{};
    Position pivot{};
};

void invalidate(Graph& graph) noexcept {
    graph.count = 0;
}

void swap_graphs(Graph& left, Graph& right) noexcept {
    std::swap_ranges(left.nodes.begin(), left.nodes.end(), right.nodes.begin());
    std::swap(left.count, right.count);
    std::swap(left.batches, right.batches);
    std::swap(left.pivot, right.pivot);
}

bool is_finite(const Position& position) noexcept {
    return std::ranges::all_of(position, [](double value) { return std::isfinite(value); });
}

bool read_graph(Address object, Graph& graph) noexcept {
    WritableMemory memory;
    if (!memory.contains(object + graph_start, graph_end - graph_start)) {
        return false;
    }
    const auto range = get<NativeRange>(object + nodes_offset);
    if (!range.start || range.end <= range.start || range.limit < range.end
        || (range.end - range.start) % sizeof(Address) != 0) {
        return false;
    }
    const auto count = (range.end - range.start) / sizeof(Address);
    if (count > node_limit) {
        return false;
    }
    std::array<Address, node_limit> addresses{};
    if (!read(range.start, addresses.data(), count * sizeof(Address))) {
        return false;
    }
    const bool cached = graph.count == count && std::equal(addresses.begin(), addresses.begin() + count,
        graph.nodes.begin(), [](Address address, const Node& node) { return address == node.address; });
    graph.count = 0;
    for (size_t index = 0; index < count; ++index) {
        auto& node = graph.nodes[index];
        node.address = addresses[index];
        if (!memory.contains(node.address, contact_offset + sizeof(Address))) return false;
        if (cached) continue;
        const auto name = get<NativeRange>(node.address + name_offset);
        if (!name.start || name.end <= name.start || name.limit < name.end
            || name.end - name.start > node.name.size()) {
            return false;
        }
        node.name_size = name.end - name.start;
        if (!read(name.start, node.name.data(), node.name_size)) {
            return false;
        }
    }
    graph.count = count;
    for (size_t index = 0; index < graph.batches.size(); ++index) {
        const auto batch = get(object + sprite_batches[index]);
        if (!batch || get(batch + wardrobe_bindings.parent) != object || !get(batch)) {
            return false;
        }
        graph.batches[index] = batch;
    }
    return graph.batches[0] != graph.batches[1]
        && read(get(object + pivot_offset), &graph.pivot, sizeof(graph.pivot)) && is_finite(graph.pivot);
}

std::array<Address, 8> binding_fields(Address actor, Address camera) noexcept {
    std::array<Address, 8> fields{};
    if (const auto effector = get(actor + 0x30)) {
        fields[0] = effector + 0x1C;
    }
    if (const auto collision = get(actor + 0x10)) {
        if (const auto skin = get(collision + 0x18)) {
            fields[1] = skin + 4;
            fields[2] = skin + 8;
        }
        if (const auto detector = get(collision + 0x1C)) {
            fields[3] = detector + 4;
        }
        if (const auto support = get(collision + 0x20)) {
            fields[4] = support + 0x1C;
            fields[5] = support + 0x20;
            fields[6] = support + 0x24;
        }
    }
    if (camera) {
        fields[7] = camera + 0x9C;
    }
    return fields;
}

struct MotionUpdate {
    Address node{};
    NodeMotion motion{};
    std::optional<Address> contact;
};

struct PointerUpdate {
    Address field{};
    Address pointer{};
};

struct SwapPlan {
    std::array<MotionUpdate, node_limit> motion{};
    size_t count{};
    std::array<PointerUpdate, 8> bindings{};
    PointerUpdate indicator_center{};
    std::array<Address, 2> source_batches{};
    std::array<Address, 2> donor_batches{};
    uint8_t visible{};
};

const Node* find_node(const Graph& outgoing, const Node& incoming) noexcept {
    const auto end = outgoing.nodes.begin() + outgoing.count;
    const auto node = std::find_if(outgoing.nodes.begin(), end, [&](const Node& old) {
        return old.name_size == incoming.name_size
            && std::memcmp(old.name.data(), incoming.name.data(), incoming.name_size) == 0;
    });
    return node == end ? nullptr : &*node;
}

using NodePairs = std::array<std::pair<Address, Address>, node_limit + helpers.size()>;

bool transfer_motion(const Graph& outgoing, const Graph& incoming, SwapPlan& plan,
                     NodePairs& pairs) noexcept {
    for (size_t index = 0; index < outgoing.count; ++index) {
        pairs[index].first = outgoing.nodes[index].address;
    }
    for (size_t index = 0; index < incoming.count; ++index) {
        const auto& node = incoming.nodes[index];
        auto& update = plan.motion[index];
        update.node = node.address;
        update.contact.reset();
        if (const auto* old = find_node(outgoing, node)) {
            pairs[old - outgoing.nodes.data()].second = node.address;
            Address contact{};
            std::memcpy(&contact, reinterpret_cast<const void*>(old->address + contact_offset), sizeof(contact));
            update.contact = contact;
            std::memcpy(&update.motion, reinterpret_cast<const void*>(old->address + current_position), sizeof(update.motion));
        } else {
            std::memcpy(&update.motion, reinterpret_cast<const void*>(node.address + current_position), sizeof(update.motion));
            for (auto& position : update.motion) {
                for (size_t axis = 0; axis < position.size(); ++axis) {
                    position[axis] += outgoing.pivot[axis] - incoming.pivot[axis];
                }
            }
        }
        if (!std::ranges::all_of(update.motion, is_finite)) {
            return false;
        }
    }
    plan.count = incoming.count;
    return true;
}

bool transfer_bindings(Address actor, Address camera, const NodePairs& pairs, SwapPlan& plan) noexcept {
    const auto fields = binding_fields(actor, camera);
    for (size_t index = 0; index < fields.size(); ++index) {
        const auto field = fields[index];
        if (!field) {
            continue;
        }
        Address current{};
        if (!read(field, &current, sizeof(current))) {
            return false;
        }
        for (const auto& [old, replacement] : pairs) {
            if (!old || (current != old && current != old + previous_position)) {
                continue;
            }
            if (!replacement || !writable(field, sizeof(Address))) {
                return false;
            }
            plan.bindings[index] = {field, replacement + (current - old)};
            break;
        }
    }
    return true;
}

struct SwapScratch {
    Graph outgoing;
    Graph incoming;
    SwapPlan plan;
    NodePairs pairs{};
};

bool prepare_swap(Address source, Address donor, Address actor, Address camera, Address indicator_center,
                  SwapScratch& scratch) noexcept {
    auto& [outgoing, incoming, plan, pairs] = scratch;
    pairs.fill({});
    plan.bindings.fill({});
    plan.indicator_center = {};
    const auto source_table = get(source);
    if (!source_table || !donor || source == donor || source_table != get(donor)
        || get(source + owner_offset) != actor || get(donor + owner_offset) != actor) {
        return false;
    }
    if (!read_graph(source, outgoing) || !read_graph(donor, incoming)) {
        return false;
    }
    if (indicator_center) {
        const auto center = get(donor + center_of_mass_offset);
        const auto end = incoming.nodes.begin() + incoming.count;
        const auto node = std::find_if(incoming.nodes.begin(), end, [center](const Node& item) {
            return item.address == center;
        });
        if (node == end || !writable(indicator_center, sizeof(Address))) {
            return false;
        }
        plan.indicator_center = {indicator_center, center};
    }
    plan.source_batches = outgoing.batches;
    plan.donor_batches = incoming.batches;
    const auto source_layer = get(source + graph_end);
    if (!read(source_layer + wardrobe_bindings.layer_visible, &plan.visible, sizeof(plan.visible))) {
        return false;
    }

    for (size_t index = 0; index < helpers.size(); ++index) {
        const auto old = read_value(source + helpers[index]);
        const auto replacement = read_value(donor + helpers[index]);
        if (!old || !replacement) return false;
        pairs[node_limit + index] = {*old, *replacement};
    }
    return transfer_motion(outgoing, incoming, plan, pairs) && transfer_bindings(actor, camera, pairs, plan);
}

void detach_batches(Address image, const std::array<Address, 2>& batches) {
    for (const auto batch : batches) {
        wardrobe_bindings.retain.at(image)(batch);
        wardrobe_bindings.remove_from_parent.at(image)(batch, 0);
    }
}

void attach_batches(Address image, Address object, const std::array<Address, 2>& batches) {
    for (const auto batch : batches) {
        wardrobe_bindings.add_batch.at(image)(object, batch, 2);
        wardrobe_bindings.release.at(image)(batch);
    }
}

void commit_swap(Address image, Address source, Address donor, Address actor, const SwapPlan& plan) {
    for (size_t index = 0; index < plan.count; ++index) {
        const auto& update = plan.motion[index];
        store(update.node + current_position, update.motion);
        if (update.contact) {
            store(update.node + contact_offset, *update.contact);
        }
    }
    detach_batches(image, plan.source_batches);
    detach_batches(image, plan.donor_batches);
    std::swap_ranges(reinterpret_cast<std::byte*>(source + graph_start),
                     reinterpret_cast<std::byte*>(source + graph_end),
                     reinterpret_cast<std::byte*>(donor + graph_start));
    for (const auto& binding : plan.bindings) {
        if (binding.field) {
            store(binding.field, binding.pointer);
        }
    }
    if (plan.indicator_center.field) {
        store(plan.indicator_center.field, plan.indicator_center.pointer);
    }
    attach_batches(image, source, plan.donor_batches);
    attach_batches(image, donor, plan.source_batches);
    if (const auto animation = get(actor + wardrobe_bindings.actor_animation); animation && get(animation + wardrobe_bindings.animation_actor) == actor) {
        if (const auto clip = get(animation + wardrobe_bindings.animation_clip)) {
            const auto frame = wardrobe_bindings.current_frame.at(image)(animation);
            wardrobe_bindings.apply_clip.at(image)(animation, clip, 0, frame);
        }
    }
    wardrobe_bindings.refresh_geometry.at(image)(source);
    wardrobe_bindings.refresh_layers.at(image)(source);
    wardrobe_bindings.set_visible.at(image)(source, plan.visible);
}

struct Recipe {
    std::array<NativeRange, 7> strings{};
    unsigned count = 0;

    void add(std::string_view file) noexcept {
        const auto start = reinterpret_cast<Address>(file.data());
        strings[count++] = {start, start + file.size(), start + file.size() + 1};
    }

    NativeRange range() const noexcept {
        const auto start = reinterpret_cast<Address>(strings.data());
        const auto end = start + count * sizeof(NativeRange);
        return {start, end, end};
    }
};

}

bool mount_infected_outfit(Address image, const std::filesystem::path& archive) {
    static bool mounted = false;
    if (mounted) return true;
    constexpr char prefix[] = "DTRZ\x01\x00\x01\x00\x00"
                              "infected.xml\x00"
                              "\x00\x00\x00\x00\xff\xff\x01\x00\x01\x00";
    constexpr size_t directory_size = sizeof(prefix) - 1;
    constexpr size_t lzma_header_size = 13;
    constexpr auto archive_limit = 1024 * 1024;
    std::ifstream file(archive, std::ios::binary | std::ios::ate);
    const auto size = static_cast<std::streamoff>(file.tellg());
    using MemberIndex = std::array<uint32_t, 4>;
    constexpr auto payload_offset = directory_size + sizeof(MemberIndex);
    if (size <= static_cast<std::streamoff>(payload_offset + lzma_header_size) || size > archive_limit) return false;

    const auto release = [](char* bytes) { VirtualFree(bytes, 0, MEM_RELEASE); };
    std::unique_ptr<char, decltype(release)> bytes(static_cast<char*>(
        VirtualAlloc(nullptr, static_cast<size_t>(size), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)));
    if (!bytes || !file.seekg(0).read(bytes.get(), size)
        || std::memcmp(bytes.get(), prefix, directory_size) != 0) return false;

    MemberIndex index{};
    std::memcpy(index.data(), bytes.get() + directory_size, sizeof(index));
    const auto [offset, uncompressed, repeated, codec] = index;
    uint64_t decoded_size = 0;
    std::memcpy(&decoded_size, bytes.get() + payload_offset + 5, sizeof(decoded_size));
    if (offset != payload_offset || !uncompressed || uncompressed > archive_limit
        || uncompressed != repeated || codec != 0x200 || decoded_size != uncompressed) return false;

    const auto count = get<unsigned>(image + archive_bindings.count);
    if (count >= archive_bindings.capacity) return false;
    if (!get<uint8_t>(image + archive_bindings.initialized)) archive_bindings.initialize.at(image)();
    const auto storage = archive_bindings.allocate.at(image)(archive_bindings.object_size);
    if (!storage) return false;
    const auto object = archive_bindings.construct.at(image)(storage);
    if (archive_bindings.open.at(image)(object, bytes.get(), 1, static_cast<uint32_t>(size)) != 0) {
        archive_bindings.destroy.at(image)(object);
        archive_bindings.free.at(image)(storage);
        return false;
    }
    store(image + archive_bindings.table + count * sizeof(Address), object);
    store(image + archive_bindings.count, count + 1);
    static_cast<void>(bytes.release());
    mounted = true;
    return true;
}

Address construct_player_model(Address image, Address actor, Address parent, uint32_t color,
                               const vmod_player_model& model) {
    constexpr std::array<std::string_view, 5> bodies{"1.xml", "hunter.xml", "helper.xml", "revolution_girl.xml",
                                                       "infected.xml"};
    constexpr std::array layers{
        std::pair{VMOD_MODEL_CAP, "GEAR_CAP.xml"},
        std::pair{VMOD_MODEL_SHIRT, "shirt.xml"},
        std::pair{VMOD_MODEL_SHORTS, "GEAR_SHORTS.xml"},
        std::pair{VMOD_MODEL_SCARF, "GEAR_SCARF.xml"},
        std::pair{VMOD_MODEL_TAIL, "tail.xml"},
        std::pair{VMOD_MODEL_LAYER_2, "2.xml"},
    };
    Recipe recipe;
    recipe.add("0.xml");
    recipe.add(bodies[model.body]);
    for (const auto& [bit, file] : layers) {
        if (model.layers & bit) {
            recipe.add(file);
        }
    }
    const auto storage = wardrobe_bindings.allocate.at(image)(wardrobe_bindings.model_size);
    if (!storage) {
        return 0;
    }
    const auto range = recipe.range();
    return wardrobe_bindings.construct.at(image)(storage, actor, &range, color, parent, 0, 0.0);
}

namespace {

Address create_model(Address image, Address source, Address actor, const vmod_player_model& model) {
    const auto parent = read_value(source + wardrobe_bindings.parent);
    const auto color = read_value<uint32_t>(source + wardrobe_bindings.model_color);
    if (!parent || !color) return 0;
    const auto object = construct_player_model(image, actor, *parent, *color, model);
    if (object) {
        wardrobe_bindings.remove_from_parent.at(image)(object, 0);
    }
    return object;
}

void release_model(Address image, Address object) noexcept {
    if (object) {
        wardrobe_bindings.release.at(image)(object);
    }
}

bool same_model(const std::optional<vmod_player_model>& left, const std::optional<vmod_player_model>& right) noexcept {
    return left.has_value() == right.has_value()
        && (!left || (left->body == right->body && left->layers == right->layers));
}

}

struct Wardrobe::Storage {
    SwapScratch swap;
    Address prepared_infected{};
    uint32_t prepared_color{};
};

Wardrobe::Wardrobe(Address image) noexcept : image_(image) {}
Wardrobe::~Wardrobe() = default;

vmod_status Wardrobe::prepare_infected() noexcept {
    const auto view = context(image_);
    const auto actor = local_player(image_, view);
    if (view.pending || !actor) return VMOD_NOT_FOUND;
    const Player player{view.root, view.scene, view.manager, actor, get(actor + 8)};
    if (!player.object) return VMOD_NOT_FOUND;
    if (player_ != player) {
        clear();
        player_ = player;
    }
    if (!storage_) storage_.reset(new (std::nothrow) Storage{});
    if (!storage_) return VMOD_LIMIT;
    const auto color = read_value<uint32_t>(player.object + wardrobe_bindings.model_color);
    if (!color) return VMOD_NOT_FOUND;
    if (storage_->prepared_infected && storage_->prepared_color != *color) {
        release_model(image_, std::exchange(storage_->prepared_infected, 0));
        invalidate(storage_->swap.incoming);
    }
    if (storage_->prepared_infected || (active_ && active_->body == VMOD_MODEL_INFECTED)) return VMOD_OK;
    try {
        storage_->prepared_infected = create_model(image_, player.object, actor, {VMOD_MODEL_INFECTED, 0});
        storage_->prepared_color = *color;
        if (!storage_->prepared_infected) return VMOD_START_FAILED;
        if (read_graph(player.object, storage_->swap.outgoing)
            && read_graph(storage_->prepared_infected, storage_->swap.incoming)) return VMOD_OK;
    } catch (...) {
        OutputDebugStringA("Vector Platform: could not prepare the infected model\n");
    }
    release_model(image_, std::exchange(storage_->prepared_infected, 0));
    return VMOD_START_FAILED;
}

vmod_status Wardrobe::request(const vmod_player_model* model) noexcept {
    if (model && !storage_) {
        storage_.reset(new (std::nothrow) Storage{});
        if (!storage_) {
            return VMOD_LIMIT;
        }
    }
    const auto next = model ? std::optional{*model} : std::nullopt;
    if (!same_model(requested_, next)) {
        requested_ = next;
        retry_at_ = {};
    }
    return VMOD_OK;
}

vmod_status Wardrobe::ready() const noexcept {
    const auto view = context(image_);
    const auto actor = local_player(image_, view);
    if (!actor) return VMOD_NOT_FOUND;
    if (!requested_ && !retained_original_model_) return VMOD_OK;
    const Player player{view.root, view.scene, view.manager, actor, get(actor + 8)};
    return player == player_ && same_model(active_, requested_) ? VMOD_OK : VMOD_LIMIT;
}

void Wardrobe::defer(const char* diagnostic) noexcept {
    if (retry_at_ == std::chrono::steady_clock::time_point{}) OutputDebugStringA(diagnostic);
    retry_at_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
}

void Wardrobe::frame(bool playing) noexcept {
    if (!requested_ && !retained_original_model_ && (!storage_ || !storage_->prepared_infected)) {
        return;
    }
    try {
        update(playing);
    } catch (...) {
        defer("Vector Platform: native wardrobe operation failed\n");
    }
}

void Wardrobe::update(bool playing) {
    const auto view = context(image_);
    if (player_.object && (view.root != player_.root || view.scene != player_.scene || view.manager != player_.manager)) {
        clear();
    }
    if (view.pending || (requested_ && !playing)) {
        return;
    }

    const auto actor = local_player(image_, view);
    const Player player{view.root, view.scene, view.manager, actor, actor ? get(actor + 8) : 0};
    if (player != player_) {
        clear();
        player_ = player;
    }
    if (!player.object || same_model(active_, requested_) || std::chrono::steady_clock::now() < retry_at_) {
        return;
    }

    const auto camera = get(view.scene + 0x11C);
    const auto indicator_center = hunter_indicator_center_binding(image_, view.scene, actor);
    if (storage_->prepared_infected
        && read_value<uint32_t>(player.object + wardrobe_bindings.model_color) != storage_->prepared_color) {
        release_model(image_, std::exchange(storage_->prepared_infected, 0));
        invalidate(storage_->swap.incoming);
    }
    const bool prepared = requested_ && requested_->body == VMOD_MODEL_INFECTED && requested_->layers == 0
        && storage_->prepared_infected;
    const auto donor = prepared ? std::exchange(storage_->prepared_infected, 0)
        : requested_ ? create_model(image_, player.object, actor, *requested_) : retained_original_model_;
    auto& scratch = storage_->swap;
    if (!donor || !prepare_swap(player.object, donor, actor, camera, indicator_center, scratch)) {
        if (requested_) {
            release_model(image_, donor);
        }
        defer("Vector Platform: wardrobe graph failed validation\n");
        return;
    }
    commit_swap(image_, player.object, donor, actor, scratch.plan);
    swap_graphs(scratch.outgoing, scratch.incoming);
    if (!requested_) {
        retained_original_model_ = 0;
        release_model(image_, donor);
    } else if (!retained_original_model_) {
        retained_original_model_ = donor;
    } else {
        release_model(image_, donor);
    }
    if (!requested_ || retained_original_model_ != donor) invalidate(scratch.incoming);
    active_ = requested_;
    retry_at_ = {};
}

void Wardrobe::clear() noexcept {
    if (storage_) {
        release_model(image_, std::exchange(storage_->prepared_infected, 0));
        invalidate(storage_->swap.outgoing);
        invalidate(storage_->swap.incoming);
    }
    release_model(image_, std::exchange(retained_original_model_, 0));
    player_ = {};
    active_.reset();
    retry_at_ = {};
}

bool Wardrobe::stop() noexcept {
    request(nullptr);
    retry_at_ = {};
    frame(false);
    if (retained_original_model_) {
        return false;
    }
    clear();
    storage_.reset();
    return true;
}

}