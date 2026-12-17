#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "core/game.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

using namespace vector_platform::game;

namespace {

unsigned reads{};
bool reject_bulk{};

class Memory final {
public:
    Memory() : data_(static_cast<std::byte*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))) {
        CHECK(data_);
    }
    ~Memory() { CHECK(VirtualFree(data_, 0, MEM_RELEASE)); }
    Address at(size_t offset) const { return reinterpret_cast<Address>(data_ + offset); }
    void put(size_t offset, const PoseMemory::Position& value) { std::memcpy(data_ + offset, value.data(), sizeof(value)); }
    static constexpr size_t bytes = 1024 * 1024;
private:
    std::byte* data_;
};

void grouped_reads_preserve_order_duplicates_and_current_values() {
    Memory memory;
    PoseMemory reader;
    memory.put(0x100, {1., 2., 3.});
    memory.put(0x200, {4., 5., 6.});
    memory.put(0x300, {7., 8., 9.});
    const std::array nodes{memory.at(0x300), memory.at(0x100), memory.at(0x200), memory.at(0x100)};
    reads = 0;
    CHECK(reader.read(nodes) && reads == 1);
    CHECK(reader.positions().size() == nodes.size());
    CHECK((reader.positions()[0] == PoseMemory::Position{7., 8., 9.}));
    CHECK((reader.positions()[1] == PoseMemory::Position{1., 2., 3.}));
    CHECK((reader.positions()[2] == PoseMemory::Position{4., 5., 6.}));
    CHECK(reader.positions()[3] == reader.positions()[1]);
    const std::array reordered{nodes[1], nodes[0], nodes[3], nodes[2]};
    CHECK(reader.read(reordered) && reader.positions()[0][0] == 1. && reader.positions()[1][0] == 7.);
    memory.put(0x100, {10., 11., 12.});
    CHECK(reader.read(nodes) && reader.positions()[1][0] == 10.);
    CHECK(reader.read({}) && reader.positions().empty());
}

void failed_bulk_reads_fall_back_and_invalid_points_fail() {
    Memory memory;
    PoseMemory reader;
    memory.put(0x100, {1., 2., 3.});
    memory.put(0x200, {4., 5., 6.});
    const std::array nodes{memory.at(0x100), memory.at(0x200)};
    reject_bulk = true;
    reads = 0;
    CHECK(reader.read(nodes) && reads == 3 && reader.positions()[1][0] == 4.);
    reject_bulk = false;
    DWORD previous{}, ignored{};
    CHECK(VirtualProtect(reinterpret_cast<void*>(memory.at(0x1000)), 4096, PAGE_NOACCESS, &previous));
    const std::array crossing{memory.at(0xFF8)};
    CHECK(!reader.read(crossing) && reader.positions().empty());
    CHECK(VirtualProtect(reinterpret_cast<void*>(memory.at(0x1000)), 4096, previous, &ignored));
    CHECK(reader.read(crossing));
    CHECK(VirtualProtect(reinterpret_cast<void*>(memory.at(0x1000)), 4096, PAGE_READWRITE | PAGE_GUARD, &previous));
    const std::array guarded{memory.at(0x1000)};
    CHECK(!reader.read(guarded));
    MEMORY_BASIC_INFORMATION info{};
    CHECK(VirtualQuery(reinterpret_cast<void*>(memory.at(0x1000)), &info, sizeof(info)));
    CHECK(info.Protect & PAGE_GUARD);
    CHECK(VirtualProtect(reinterpret_cast<void*>(memory.at(0x1000)), 4096, previous, &ignored));
    const std::array invalid{Address{}, std::numeric_limits<Address>::max() - 4};
    CHECK(!reader.read(invalid));
    std::array<Address, vector_platform::pose_capacity + 1> excessive{};
    excessive.fill(memory.at(0x100));
    CHECK(!reader.read(excessive));
}

void measure() {
    Memory memory;
    PoseMemory reader;
    constexpr unsigned iterations = 10000;
    std::array<Address, vector_platform::pose_capacity> nodes{};
    std::array<PoseMemory::Position, vector_platform::pose_capacity> direct{};
    for (const size_t stride : {size_t{64}, size_t{256}, size_t{4096}}) {
        for (size_t index = 0; index < nodes.size(); ++index) {
            nodes[index] = memory.at(index * stride);
            memory.put(index * stride, {double(index), double(index + 1), double(index + 2)});
        }
        std::reverse(nodes.begin(), nodes.end());
        for (const bool batched : {false, true}) {
            reads = 0;
            const auto begin = std::chrono::steady_clock::now();
            for (unsigned iteration = 0; iteration < iterations; ++iteration) {
                if (batched) {
                    CHECK(reader.read(nodes));
                } else {
                    for (size_t index = 0; index < nodes.size(); ++index)
                        CHECK(read(nodes[index], direct[index].data(), sizeof(direct[index])));
                }
            }
            const auto duration = std::chrono::steady_clock::now() - begin;
            if (batched) CHECK(std::ranges::equal(reader.positions(), direct));
            std::printf("pose_%zu_%s %.3f ns %u reads_per_pose\n", stride, batched ? "batch" : "direct",
                std::chrono::duration<double, std::nano>(duration).count() / iterations, reads / iterations);
        }
    }
}

}

namespace vector_platform::game {

bool read(Address address, void* output, size_t bytes) noexcept {
    ++reads;
    if (reject_bulk && bytes > sizeof(PoseMemory::Position)) return false;
    SIZE_T received{};
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), output, bytes, &received)
        && received == bytes;
}

}

int main(int argc, char** argv) {
    grouped_reads_preserve_order_duplicates_and_current_values();
    failed_bulk_reads_fall_back_and_invalid_points_fail();
    if (argc == 2 && std::string_view(argv[1]) == "--measure") measure();
}