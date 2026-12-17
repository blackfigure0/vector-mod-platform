#include <vmod/debug_session.hpp>
#include <iostream>

using namespace std::chrono_literals;

template<class Predicate>
void await(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("Debug session did not make progress");
        std::this_thread::sleep_for(5ms);
    }
}

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("vector-debug-session-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    try {
        SetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", root.c_str());
        SetEnvironmentVariableW(L"VECTOR_DEBUG_SLOT", L"1");
        {
            vmod::DebugSession writer("writer"), reader("reader");
            for (unsigned revision = 1; revision <= 100; ++revision) {
                writer.publish({{"revision", revision}});
                await([&] { return reader.read("state/client-1-writer.json").value("revision", 0u) == revision; });
            }
            const auto path = root / "state/client-1-writer.json";
            const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                          FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot hold the external reader");
            {
                const std::unique_ptr<void, decltype(&CloseHandle)> held(file, CloseHandle);
                writer.publish({{"revision", 101}});
                std::this_thread::sleep_for(60ms);
            }
            await([&] {
                writer.read("state/client-1-writer.json");
                return reader.read("state/client-1-writer.json").value("revision", 0u) == 101;
            });
            writer.emit("redaction", {{"ticket", "secret"}, {"nested", {{{"invite_code", "private"}}}}});
            writer.emit("navigation_blocked", {{"reason", "test failure retention"}});
            writer.emit("recovered");
            std::this_thread::sleep_for(40ms);
            await([&] { return reader.read("state/client-1-writer.json", 1).empty(); });
            writer.emit("shutdown_tail");
        }
        std::ifstream input(root / "logs/client-1-writer.jsonl");
        const std::string events{std::istreambuf_iterator<char>(input), {}};
        if (events.find("shutdown_tail") == std::string::npos || events.find("secret") != std::string::npos || events.find("private") != std::string::npos
            || events.find("<redacted>") == std::string::npos) throw std::runtime_error("Debug log exposed private fields");
        input.close();
        std::ifstream retained(root / "logs/client-1-writer.jsonl.failure.jsonl");
        const std::string failure{std::istreambuf_iterator<char>(retained), {}};
        if (failure.find("navigation_blocked") == std::string::npos || failure.find("recovered") == std::string::npos
            || failure.find("secret") != std::string::npos || failure.find("private") != std::string::npos)
            throw std::runtime_error("The first failure context was lost or exposed private data");
        retained.close();
        std::filesystem::remove_all(root);
        SetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", nullptr);
        SetEnvironmentVariableW(L"VECTOR_DEBUG_SLOT", nullptr);
        std::cout << "Concurrent debug publication, external reader recovery, expiry and secret redaction: PASS\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}