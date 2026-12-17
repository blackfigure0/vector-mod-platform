#include "diagnostics/frame_metrics.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

using namespace vector_platform;

int main() {
    FrameMeasurements<3> queue;
    FrameMeasurement value;
    CHECK(!queue.pop(value));
    CHECK(queue.push(FrameMeasurement{.begin = 1}));
    CHECK(queue.push(FrameMeasurement{.begin = 2}));
    CHECK(!queue.push(FrameMeasurement{.begin = 3}));
    CHECK(queue.pop(value) && value.begin == 1);
    CHECK(queue.push(FrameMeasurement{.begin = 3}));
    CHECK(queue.pop(value) && value.begin == 2);
    CHECK(queue.pop(value) && value.begin == 3);
    CHECK(!queue.pop(value));
    std::jthread producer([&] {
        for (uint64_t index = 1; index <= 10000; ++index)
            while (!queue.push(FrameMeasurement{.begin = index, .end = index + 10})) std::this_thread::yield();
    });
    for (uint64_t index = 1; index <= 10000; ++index) {
        while (!queue.pop(value)) std::this_thread::yield();
        CHECK(value.begin == index && value.end == index + 10);
    }
    producer.join();
    const auto path = std::filesystem::temp_directory_path() / ("vector-frame-metrics-" + std::to_string(GetCurrentProcessId())) / "frames.csv";
    {
        FrameMetrics metrics;
        CHECK(!metrics.enabled());
        metrics.begin();
        metrics.add(FrameWork::local_pose, 100, 58);
        metrics.start(path);
        CHECK(metrics.enabled());
        metrics.begin();
        metrics.context(7, 2, 58);
        metrics.add(FrameWork::local_pose, 100, 58);
        metrics.add(FrameWork::local_pose, 150, 58);
        metrics.begin();
        metrics.context(8, 3, 0);
        metrics.begin();
    }
    std::ifstream input(path);
    std::string header, first, second, extra;
    CHECK(std::getline(input, header) && std::getline(input, first) && std::getline(input, second));
    CHECK(!std::getline(input, extra));
    auto fields = [](const std::string& line) {
        std::vector<std::string> values;
        std::istringstream stream(line);
        for (std::string value; std::getline(stream, value, ',');) values.push_back(value);
        return values;
    };
    const auto a = fields(first), b = fields(second);
    CHECK(a.size() == 39 && b.size() == a.size());
    CHECK(a[5] == "7" && a[6] == "2" && a[7] == "58" && a[8] == "0");
    CHECK(a[19] == "2" && a[20] == "116");
    CHECK(std::stod(a[18]) > 0);
    CHECK(b[5] == "8" && b[6] == "3" && b[7] == "0" && b[19] == "0");
    CHECK(std::stoull(a[1]) == std::stoull(b[0]));
    input.close();
    CHECK(std::filesystem::remove(path));
    CHECK(std::filesystem::remove(path.parent_path()));
}