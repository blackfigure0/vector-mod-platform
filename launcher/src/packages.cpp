#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

#include "packages.hpp"

#include <miniz.h>
#include <vmod/catalog.hpp>

#include <array>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <system_error>

namespace vmod {
namespace {
namespace fs = std::filesystem;
constexpr size_t max_members = 1024;

class Staging final {
public:
    explicit Staging(const fs::path& directory) {
        std::array<UCHAR, 16> bytes{};
        if (BCryptGenRandom(nullptr, bytes.data(), bytes.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
            throw std::runtime_error("Cannot create a package staging directory");
        }
        constexpr char hex[] = "0123456789abcdef";
        std::string name = ".vmod-";
        for (const auto byte : bytes) {
            name.push_back(hex[byte >> 4]);
            name.push_back(hex[byte & 15]);
        }
        path = directory / name;
        if (!fs::create_directory(path)) {
            throw std::runtime_error("Package staging directory already exists");
        }
    }
    ~Staging() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Staging(const Staging&) = delete;
    Staging& operator=(const Staging&) = delete;

    fs::path path;
};

std::string archive_key(std::string_view name) {
    std::string key{name};
    for (auto& character : key) {
        if (character >= 'A' && character <= 'Z') {
            character += 'a' - 'A';
        }
    }
    return key;
}

class Names final {
public:
    void add(const std::string& name) {
        relative_path(name);
        const auto key = archive_key(name);
        if (files_.size() >= max_members || !files_.insert(key).second || directories_.contains(key)) {
            throw std::runtime_error("Duplicate, conflicting or excessive package paths");
        }
        for (size_t index = key.find('/'); index != key.npos; index = key.find('/', index + 1)) {
            const auto parent = key.substr(0, index);
            if (files_.contains(parent)) {
                throw std::runtime_error("Package file masks a directory");
            }
            directories_.insert(parent);
        }
    }

private:
    std::set<std::string> files_;
    std::set<std::string> directories_;
};

struct Member {
    unsigned index;
    size_t size;
};

class Reader final {
public:
    explicit Reader(const fs::path& file) : buffer_(read_file(file, max_package + 1024 * 1024)) {
        if (!mz_zip_reader_init_mem(&archive_, buffer_.data(), buffer_.size(), 0)) {
            throw std::runtime_error("Invalid .vmod ZIP archive");
        }
    }
    ~Reader() { mz_zip_reader_end(&archive_); }

    std::map<std::string, Member> members() {
        Names names;
        std::map<std::string, Member> members;
        size_t total = 0;
        const auto count = mz_zip_reader_get_num_files(&archive_);
        if (count > max_members) {
            throw std::runtime_error("Package exceeds maximum member count");
        }
        for (mz_uint index = 0; index < count; ++index) {
            mz_zip_archive_file_stat stat{};
            std::array<char, 241> filename{};
            const auto length = mz_zip_reader_get_filename(&archive_, index, filename.data(), filename.size());
            if (!length || length > filename.size() || std::string_view(filename.data()).size() + 1 != length
                || !mz_zip_reader_file_stat(&archive_, index, &stat) || stat.m_is_directory
                || stat.m_is_encrypted || !stat.m_is_supported || stat.m_uncomp_size > max_package - total) {
                throw std::runtime_error("Invalid or oversized package member");
            }
            const auto type = (stat.m_external_attr >> 16) & 0170000;
            if (type != 0 && type != 0100000) {
                throw std::runtime_error("Package members must be regular files");
            }
            total += static_cast<size_t>(stat.m_uncomp_size);
            names.add(filename.data());
            members.emplace(filename.data(), Member{index, static_cast<size_t>(stat.m_uncomp_size)});
        }
        return members;
    }

    std::vector<uint8_t> extract(Member member) {
        std::vector<uint8_t> data(member.size);
        uint8_t dummy = 0;
        if (!mz_zip_reader_extract_to_mem(&archive_, member.index, data.empty() ? &dummy : data.data(), data.size(), 0)) {
            throw std::runtime_error("Package data failed decompression or CRC validation");
        }
        return data;
    }
private:
    std::vector<uint8_t> buffer_;
    mz_zip_archive archive_{};
};

void write(const fs::path& destination, const void* buffer, size_t size) {
    fs::create_directories(destination.parent_path());
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    if (size) {
        output.write(static_cast<const char*>(buffer), static_cast<std::streamsize>(size));
    }
    output.close();
    if (!output) {
        throw std::runtime_error("Cannot write package contents");
    }
}

class Writer final {
public:
    Writer() {
        if (!mz_zip_writer_init_heap(&archive_, 0, 0)) {
            throw std::runtime_error("Cannot initialize package");
        }
    }

    ~Writer() { mz_zip_writer_end(&archive_); }

    void add(const std::string& name, const fs::path& file) {
        names_.add(name);
        const auto contents = read_file(file, max_package - bytes_);
        bytes_ += contents.size();
        if (!mz_zip_writer_add_mem(&archive_, name.c_str(), contents.data(), contents.size(), MZ_DEFAULT_LEVEL)) {
            throw std::runtime_error("Cannot add package member");
        }
    }

    void finish(const fs::path& destination) {
        void* data = nullptr;
        size_t size = 0;
        if (!mz_zip_writer_finalize_heap_archive(&archive_, &data, &size)) {
            throw std::runtime_error("Cannot close package");
        }
        const std::unique_ptr<void, decltype(&mz_free)> owner(data, mz_free);
        write(destination, data, size);
    }

private:
    mz_zip_archive archive_{};
    Names names_;
    size_t bytes_ = 0;
};

bool is_resource(const Manifest& manifest, const std::string& file) {
    return !manifest.resources.empty() && file.starts_with(manifest.resources.generic_string() + "/");
}

}

fs::path install_package(const fs::path& archive, const fs::path& mods) {
    Reader reader(archive);
    const auto members = reader.members();
    if (!members.contains("mod.json") || members.at("mod.json").size > max_manifest) {
        throw std::runtime_error("Missing or oversized mod.json");
    }
    const auto document = reader.extract(members.at("mod.json"));
    const auto manifest = parse_manifest(parse_json(
        std::string_view(reinterpret_cast<const char*>(document.data()), document.size())));
    const auto dll = manifest.entry.generic_string();
    if (!members.contains(dll) || members.at(dll).size > max_dll) {
        throw std::runtime_error("Missing or oversized mod DLL");
    }
    for (const auto& [file, ignored] : members) {
        if (file != "mod.json" && file != dll && !is_resource(manifest, file)) {
            throw std::runtime_error("Unexpected package member: " + file);
        }
    }
    const auto destination = mods / manifest.id;
    if (fs::exists(destination)) {
        throw std::runtime_error("Mod already installed: " + manifest.id);
    }
    fs::create_directories(mods);
    Staging staging(mods);
    for (const auto& [file, member] : members) {
        const auto contents = reader.extract(member);
        write(staging.path / relative_path(file), contents.data(), contents.size());
    }
    if (!manifest.resources.empty()) {
        fs::create_directories(staging.path / manifest.resources);
    }
    require_x86_dll(staging.path / manifest.entry);
    if (!MoveFileExW(staging.path.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Install mod");
    }
    return destination;
}

void pack_project(const fs::path& source, const fs::path& dll, const fs::path& output) {
    const auto project = fs::canonical(source);
    const auto destination = fs::absolute(output);
    const auto manifest = parse_manifest(read_json(project / "mod.json"));
    require_x86_dll(dll);
    Writer writer;
    writer.add("mod.json", project / "mod.json");
    writer.add(manifest.entry.generic_string(), dll);
    const auto root = project / manifest.resources;
    if (!manifest.resources.empty() && fs::exists(root)) {
        if (fs::canonical(root) != root || !fs::is_directory(root)) {
            throw std::runtime_error("Invalid project resource directory");
        }
        for (const auto& entry : fs::recursive_directory_iterator(root)) {
            if (fs::canonical(entry.path()) != entry.path()) {
                throw std::runtime_error("Package resources cannot traverse a link");
            }
            if (entry.is_regular_file()) {
                writer.add(entry.path().lexically_relative(project).generic_string(), entry.path());
            }
        }
    }
    fs::create_directories(destination.parent_path());
    Staging staging(destination.parent_path());
    const auto package = staging.path / "package.vmod";
    writer.finish(package);
    if (!MoveFileExW(package.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Write .vmod");
    }
}

}