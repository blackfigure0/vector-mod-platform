#include <vmod/runtime.hpp>
#include <vmod/sdk.hpp>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <thread>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

namespace {

const vmod_api* api{};
uint64_t calls{};

vmod_status VMOD_CALL start(const vmod_api* table) {
    api = table;
    return VMOD_OK;
}

void VMOD_CALL count(void*, const vmod_event*) { ++calls; }
void VMOD_CALL unused(void*) {}
void VMOD_CALL fail(void*, const vmod_event*) { throw std::runtime_error("dispatch failure"); }

struct Changes {
    vmod_token self{}, removed{}, added{};
};

void VMOD_CALL change(void* userdata, const vmod_event* event) {
    auto& changes = *static_cast<Changes*>(userdata);
    CHECK(api->remove(api->context, changes.self) == VMOD_OK);
    CHECK(api->remove(api->context, changes.removed) == VMOD_OK);
    CHECK(api->subscribe(api->context, event->kind, count, nullptr, &changes.added) == VMOD_OK);
}

struct Replacement {
    vmod_token next{};
    bool replaced{};
};

void VMOD_CALL replace_next(void* userdata, const vmod_event* event) {
    auto& replacement = *static_cast<Replacement*>(userdata);
    if (replacement.replaced) return;
    CHECK(api->remove(api->context, replacement.next) == VMOD_OK);
    CHECK(api->subscribe(api->context, event->kind, count, nullptr, &replacement.next) == VMOD_OK);
    replacement.replaced = true;
}

void replacements_in_later_slots_wait_for_the_next_event() {
    vmod::Runtime runtime({}, VMOD_CAP_ACTIONS | VMOD_CAP_SCENE);
    CHECK(runtime.start({"replacement", {}, {}}, start, nullptr) == VMOD_OK);
    vmod_token token{};
    for (unsigned index = 0; index < 63; ++index)
        CHECK(api->register_action(api->context, vmod::view(std::to_string(index)), 0, unused, nullptr, &token) == VMOD_OK);
    Replacement replacement;
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, replace_next, &replacement, &token) == VMOD_OK);
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &replacement.next) == VMOD_OK);
    const auto before = calls;
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1});
    CHECK(calls == before);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 2});
    CHECK(calls == before + 1);
}

void registrations_follow_mutation_and_owner_lifetime() {
    vmod::Runtime runtime({}, VMOD_CAP_SCENE | VMOD_CAP_SCENE_BEFORE_DRAW);
    CHECK(runtime.start({"first", {}, {}}, start, nullptr) == VMOD_OK);
    Changes changes;
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, change, &changes, &changes.self) == VMOD_OK);
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &changes.removed) == VMOD_OK);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1});
    CHECK(calls == 0 && runtime.has_subscribers(VMOD_EVENT_FRAME));
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 2});
    CHECK(calls == 1);
    CHECK(api->remove(api->context, changes.added) == VMOD_OK);
    CHECK(api->remove(api->context, changes.added) == VMOD_NOT_FOUND);
    CHECK(!runtime.has_subscribers(VMOD_EVENT_FRAME));

    std::array<vmod_token, 256> tokens{};
    for (auto& token : tokens) CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &token) == VMOD_OK);
    vmod_token extra{};
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &extra) == VMOD_LIMIT);
    for (size_t index = 0; index < tokens.size(); index += 2) CHECK(api->remove(api->context, tokens[index]) == VMOD_OK);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 3});
    CHECK(calls == 129);
    CHECK(runtime.start({"second", {}, {}}, start, nullptr) == VMOD_OK);
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &extra) == VMOD_OK);
    CHECK(runtime.stop("first") == VMOD_OK && runtime.has_subscribers(VMOD_EVENT_FRAME));
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 4});
    CHECK(calls == 130);
    CHECK(runtime.stop("second") == VMOD_OK && !runtime.has_subscribers(VMOD_EVENT_FRAME));
    CHECK(!runtime.has_subscribers(0) && !runtime.has_subscribers(0xffffffffu));
    CHECK(runtime.start({"throwing", {}, {}}, start, nullptr) == VMOD_OK);
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, fail, nullptr, &extra) == VMOD_OK);
    for (unsigned index = 0; index < 63; ++index)
        CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &extra) == VMOD_OK);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 5});
    CHECK(calls == 130 && !runtime.has_subscribers(VMOD_EVENT_FRAME));
    CHECK(runtime.start({"shutdown", {}, {}}, start, nullptr) == VMOD_OK);
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &extra) == VMOD_OK);
    bool other_thread_found = true;
    std::thread other([&] { other_thread_found = runtime.has_subscribers(VMOD_EVENT_FRAME); });
    other.join();
    CHECK(!other_thread_found);
    CHECK(runtime.shutdown() && !runtime.has_subscribers(VMOD_EVENT_FRAME));
}

void measure() {
    constexpr unsigned iterations = 1000000;
    for (const unsigned subscribers : {0u, 1u, 8u, 256u}) {
        vmod::Runtime runtime({}, VMOD_CAP_SCENE | VMOD_CAP_SCENE_BEFORE_DRAW);
        CHECK(runtime.start({"measure", {}, {}}, start, nullptr) == VMOD_OK);
        vmod_token token{};
        for (unsigned index = 0; index < subscribers; ++index)
            CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &token) == VMOD_OK);
        const auto before = calls;
        const auto begin = std::chrono::steady_clock::now();
        for (unsigned index = 0; index < iterations; ++index)
            runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, index + 1});
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        CHECK(calls - before == uint64_t{iterations} * subscribers);
        std::printf("publish_%u %.3f ns\n", subscribers,
            std::chrono::duration<double, std::nano>(elapsed).count() / iterations);
        const auto query_begin = std::chrono::steady_clock::now();
        unsigned found{};
        for (unsigned index = 0; index < iterations; ++index)
            found += runtime.has_subscribers(VMOD_EVENT_SCENE_BEFORE_DRAW);
        CHECK(found == 0);
        std::printf("absent_query_%u %.3f ns\n", subscribers,
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - query_begin).count() / iterations);
    }
    vmod::Runtime runtime({}, VMOD_CAP_ACTIONS | VMOD_CAP_SCENE);
    CHECK(runtime.start({"sparse", {}, {}}, start, nullptr) == VMOD_OK);
    vmod_token token{};
    for (unsigned index = 0; index < 255; ++index)
        CHECK(api->register_action(api->context, vmod::view(std::to_string(index)), 0, unused, nullptr, &token) == VMOD_OK);
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, count, nullptr, &token) == VMOD_OK);
    const auto before = calls;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned index = 0; index < iterations; ++index)
        runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, index + 1});
    CHECK(calls - before == iterations);
    std::printf("publish_sparse %.3f ns\n",
        std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count() / iterations);

    bool (*volatile check)(const vmod_api*, uint64_t) noexcept = vmod::supports;
    unsigned accepted{};
    const auto support_begin = std::chrono::steady_clock::now();
    for (unsigned index = 0; index < iterations; ++index)
        accepted += check(api, index % 2 ? VMOD_CAP_SCENE : VMOD_CAP_INPUT_BINDINGS);
    CHECK(accepted == iterations);
    std::printf("sdk_support_full %.3f ns\n",
        std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - support_begin).count() / iterations);
}

}

int main(int argc, char** argv) {
    registrations_follow_mutation_and_owner_lifetime();
    replacements_in_later_slots_wait_for_the_next_event();
    if (argc == 2 && std::string_view(argv[1]) == "--measure") measure();
}