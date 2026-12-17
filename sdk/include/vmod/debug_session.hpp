#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#if __has_include(<vmod/debug_json.hpp>)
#include <vmod/debug_json.hpp>
#else
#include <json.hpp>
#endif

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <stdexcept>
#include <mutex>
#include <thread>
#include <deque>
#include <map>
#include <set>
#include <condition_variable>
#include <memory>
#include <algorithm>
#include <cctype>

namespace vmod {

class DebugSession final {
public:
    using Json = nlohmann::ordered_json;

    explicit DebugSession(std::string component) : component_(std::move(component)) {
        root_ = environment(L"VECTOR_DEBUG_SESSION");
        if (root_.empty()) return;
        const auto value = environment(L"VECTOR_DEBUG_SLOT").wstring();
        if (value.size() != 1 || value[0] < L'1' || value[0] > L'8')
            throw std::runtime_error("Invalid personal debug client slot");
        slot_ = static_cast<unsigned>(value[0] - L'0');
        std::filesystem::create_directories(root_ / "state");
        std::filesystem::create_directories(root_ / "logs");
        log_ = root_ / "logs" / ("client-" + std::to_string(slot_) + "-" + component_ + ".jsonl");
        failure_log_ = log_.wstring() + L".failure.jsonl";
        failure_captured_ = std::filesystem::exists(failure_log_);
        worker_ = std::jthread([this](std::stop_token stop) { work(stop); });
        emit("started", {{"pid", GetCurrentProcessId()}});
    }

    ~DebugSession() {
        if (worker_.joinable()) {
            worker_.request_stop();
            changed_.notify_one();
            worker_.join();
        }
    }

    bool enabled() const noexcept { return slot_ != 0; }
    unsigned slot() const noexcept { return slot_; }
    const std::filesystem::path& root() const noexcept { return root_; }
    static uint64_t now() noexcept { return GetTickCount64(); }

    static std::filesystem::path environment(const wchar_t* name) {
        const auto size = GetEnvironmentVariableW(name, nullptr, 0);
        if (!size) return {};
        std::wstring result(size, L'\0');
        if (GetEnvironmentVariableW(name, result.data(), size) != size - 1)
            throw std::runtime_error("Personal debug environment changed during startup");
        result.resize(size - 1);
        return result;
    }

    Json read(std::string_view name, uint64_t max_age = 2000) {
        std::lock_guard lock(mutex_);
        check_error();
        requested_.insert(std::string(name));
        const auto found = cache_.find(std::string(name));
        if (found == cache_.end()) return Json::object();
        const auto stamp = found->second.value("stamp", uint64_t{});
        if (max_age && (stamp > now() || now() - stamp > max_age)) return Json::object();
        return found->second;
    }

    void write(std::string_view name, Json value) {
        value["stamp"] = now();
        value["slot"] = slot_;
        value["pid"] = GetCurrentProcessId();
        std::lock_guard lock(mutex_);
        check_error();
        if (pending_.size() >= 32 && !pending_.contains(std::string(name)))
            throw std::runtime_error("Personal debug state queue overflow");
        pending_[std::string(name)] = std::move(value);
        changed_.notify_one();
    }

    void publish(Json value) {
        write("state/client-" + std::to_string(slot_) + "-" + component_ + ".json", std::move(value));
    }

    void emit(std::string_view event, Json data = Json::object()) {
        if (!enabled()) return;
        redact(data);
        const auto utc = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        Json record{{"utc_ms", utc}, {"stamp", now()}, {"slot", slot_}, {"pid", GetCurrentProcessId()},
                    {"component", component_}, {"event", event}, {"data", std::move(data)}};
        std::lock_guard lock(mutex_);
        check_error();
        if (events_.size() >= 512) throw std::runtime_error("Personal debug event queue overflow");
        events_.push_back(std::move(record));
        changed_.notify_one();
    }

private:
    Json read_file(std::string_view name) const {
        const auto path = root_ / std::string(name);
        const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_SHARING_VIOLATION)
                return Json::object();
            throw std::runtime_error("Cannot read personal debug state: " + std::to_string(error));
        }
        const std::unique_ptr<void, decltype(&CloseHandle)> input(file, CloseHandle);
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size)) throw std::runtime_error("Cannot measure personal debug state");
        if (size.QuadPart <= 0 || size.QuadPart > 512 * 1024) return Json::object();
        std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
        DWORD received{};
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &received, nullptr))
            throw std::runtime_error("Cannot read personal debug state bytes");
        bytes.resize(received);
        auto value = Json::parse(bytes, nullptr, false);
        return value.is_object() ? value : Json::object();
    }

    void write_file(std::string_view name, const Json& value) const {
        const auto path = root_ / std::string(name);
        const auto pending = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        {
            std::ofstream output(pending, std::ios::binary | std::ios::trunc);
            if (!output || !(output << value.dump())) throw std::runtime_error("Cannot write personal debug state");
            output.flush();
            if (!output) throw std::runtime_error("Cannot flush personal debug state");
        }
        for (unsigned attempt = 0;; ++attempt) {
            if (MoveFileExW(pending.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
            const auto error = GetLastError();
            if ((error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED) && attempt < 20) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            DeleteFileW(pending.c_str());
            throw std::runtime_error("Cannot publish personal debug state " + std::string(name) + ": " + std::to_string(error));
        }
    }

    void append(const Json& record) {
        preserve_failure(record);
        std::error_code error;
        if (std::filesystem::file_size(log_, error) > 8 * 1024 * 1024 && !error) {
            const auto previous = log_.wstring() + L".previous";
            if (!MoveFileExW(log_.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING))
                throw std::runtime_error("Cannot rotate personal debug log");
        }
        std::ofstream output(log_, std::ios::app);
        if (!output || !(output << record.dump() << '\n')) throw std::runtime_error("Cannot append personal debug log");
        output.flush();
        if (!output) throw std::runtime_error("Cannot flush personal debug log");
    }

    void preserve_failure(const Json& record) {
        if (!failure_captured_) {
            auto text = record.value("event", std::string{});
            const auto& data = record.at("data");
            if (data.is_object() && data.contains("text") && data.at("text").is_string()) text += " " + data.at("text").get<std::string>();
            std::ranges::transform(text, text.begin(), [](unsigned char code) { return static_cast<char>(std::tolower(code)); });
            const bool failed = text.find("fail") != text.npos || text.find("error") != text.npos
                || text.find("blocked") != text.npos || text.find("exception") != text.npos || text.find("timeout") != text.npos
                || text.find("unable") != text.npos || text.find("could not") != text.npos;
            if (failed) {
                if (std::filesystem::exists(log_)) std::filesystem::copy_file(log_, failure_log_);
                failure_captured_ = true;
                failure_context_left_ = 128;
            }
        }
        if (!failure_context_left_) return;
        std::ofstream output(failure_log_, std::ios::app);
        if (!output || !(output << record.dump() << '\n')) throw std::runtime_error("Cannot retain the first debug failure");
        output.flush();
        if (!output) throw std::runtime_error("Cannot flush the first debug failure");
        --failure_context_left_;
    }

    void check_error() const {
        if (!error_.empty()) throw std::runtime_error(error_);
    }

    void work(std::stop_token stop) noexcept {
        try {
            do {
                std::map<std::string, Json> pending;
                std::deque<Json> events;
                std::set<std::string> requested;
                {
                    std::unique_lock lock(mutex_);
                    changed_.wait_for(lock, std::chrono::milliseconds(25));
                    pending.swap(pending_);
                    events.swap(events_);
                    requested = requested_;
                }
                for (const auto& [name, value] : pending) write_file(name, value);
                for (const auto& event : events) append(event);
                for (const auto& name : requested) {
                    auto value = read_file(name);
                    std::lock_guard lock(mutex_);
                    cache_[name] = std::move(value);
                }
                if (stop.stop_requested()) {
                    std::lock_guard lock(mutex_);
                    if (pending_.empty() && events_.empty()) break;
                }
            } while (true);
        } catch (const std::exception& error) {
            std::lock_guard lock(mutex_);
            error_ = std::string("Personal debug I/O failed: ") + error.what();
        }
    }

    static void redact(Json& value) {
        if (value.is_array()) for (auto& item : value) redact(item);
        if (!value.is_object()) return;
        for (auto& [key, item] : value.items()) {
            if (key == "invite" || key == "ticket" || key == "invite_code" || key == "lobby_code"
                || key == "password" || key == "private_key") item = "<redacted>";
            else redact(item);
        }
    }

    std::filesystem::path root_, log_, failure_log_;
    bool failure_captured_{};
    unsigned failure_context_left_{};
    std::string component_;
    unsigned slot_{};
    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, Json> pending_, cache_;
    std::set<std::string> requested_;
    std::deque<Json> events_;
    std::string error_;
    std::jthread worker_;
};

}