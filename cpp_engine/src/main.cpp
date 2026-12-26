#include "thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

struct FileEntry {
    std::string path;
    std::string ext;
    std::uintmax_t size = 0;
    std::uint64_t hash = 0;
    bool duplicate = false;
    bool hash_ok = false;
};

struct HashResult {
    bool ok = false;
    std::uint64_t hash = 0;
};

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool is_supported_extension(const std::string& ext) {
    static const std::unordered_set<std::string> kSupported = {
        ".pdf", ".png", ".jpg", ".jpeg", ".webp"
    };
    return kSupported.find(ext) != kSupported.end();
}

// RFC 8259 JSON string escaping for safe Windows/Unicode filenames
std::string escape_json(const std::string& input) {
    std::ostringstream oss;
    for (unsigned char c : input) {
        switch (c) {
            case '\"': oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b";  break;
            case '\f': oss << "\\f";  break;
            case '\n': oss << "\\n";  break;
            case '\r': oss << "\\r";  break;
            case '\t': oss << "\\t";  break;
            default:
                if (c < 0x20) {
                    oss << "\\u"
                        << std::hex << std::setw(4) << std::setfill('0')
                        << static_cast<int>(c) << std::dec;
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    return oss.str();
}

HashResult compute_fnv1a_64(const std::string& utf8_path) {
    constexpr std::uint64_t kOffsetBasis = 14695981039346656037ULL;
    constexpr std::uint64_t kFnvPrime    = 1099511628211ULL;
    constexpr std::size_t   kBufferSize  = 64 * 1024; // 64 KB

    std::ifstream file(fs::u8path(utf8_path), std::ios::binary);
    if (!file.is_open()) {
        return {false, 0};
    }

    std::uint64_t hash = kOffsetBasis;
    std::array<char, kBufferSize> buffer{};

    while (file.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || file.gcount() > 0) {
        std::streamsize bytes_read = file.gcount();
        for (std::streamsize i = 0; i < bytes_read; ++i) {
            hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(buffer[static_cast<std::size_t>(i)]));
            hash *= kFnvPrime;
        }
    }

    if (file.bad()) {
        return {false, 0};
    }

    return {true, hash};
}

std::string to_hex_string(std::uint64_t value) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << value;
    return oss.str();
}

std::vector<FileEntry> scan_directory(const fs::path& root_dir, std::size_t& skipped_errors) {
    std::vector<FileEntry> results;
    std::error_code ec;

    if (!fs::exists(root_dir, ec) || !fs::is_directory(root_dir, ec)) {
        std::cerr << "Error: Invalid directory path: " << root_dir.string() << "\n";
        return results;
    }

    auto options = fs::directory_options::skip_permission_denied;
    fs::recursive_directory_iterator it(root_dir, options, ec);
    fs::recursive_directory_iterator end;

    while (it != end) {
        if (ec) {
            ++skipped_errors;
            ec.clear();
            it.increment(ec);
            continue;
        }

        if (it->is_regular_file(ec) && !ec) {
            std::string ext = to_lower(it->path().extension().string());
            if (is_supported_extension(ext)) {
                std::uintmax_t file_size = it->file_size(ec);
                if (!ec) {
                    FileEntry entry;
                    entry.path = it->path().generic_string();
                    entry.ext  = ext;
                    entry.size = file_size;
                    results.push_back(std::move(entry));
                }
            }
        }

        ec.clear();
        it.increment(ec);
    }

    return results;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: file_scanner <directory_path>\n";
        return 1;
    }

    fs::path target_dir = fs::u8path(argv[1]);
    std::size_t skipped_errors = 0;

    unsigned int thread_count = std::thread::hardware_concurrency();
    if (thread_count == 0) {
        thread_count = 4;
    }

    auto start = std::chrono::steady_clock::now();

    std::vector<FileEntry> files = scan_directory(target_dir, skipped_errors);

    // Phase 2: Concurrent hashing via ThreadPool
    ThreadPool pool(thread_count);
    std::vector<std::future<HashResult>> futures;
    futures.reserve(files.size());

    for (const auto& entry : files) {
        futures.push_back(pool.enqueue(compute_fnv1a_64, entry.path));
    }

    // Phase 3: Collect results & detect duplicates on the main thread
    std::unordered_set<std::uint64_t> seen_hashes;
    std::size_t hash_failures = 0;
    std::size_t duplicate_count = 0;

    for (std::size_t i = 0; i < files.size(); ++i) {
        HashResult res = futures[i].get();
        if (res.ok) {
            files[i].hash = res.hash;
            files[i].hash_ok = true;
            if (!seen_hashes.insert(res.hash).second) {
                files[i].duplicate = true;
                ++duplicate_count;
            }
        } else {
            ++hash_failures;
        }
    }

    auto end = std::chrono::steady_clock::now();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    // Emit clean JSON to stdout (errors always go to stderr)
    std::cout << "{\n";
    std::cout << "  \"root_dir\": \"" << escape_json(target_dir.generic_string()) << "\",\n";
    std::cout << "  \"worker_threads\": " << thread_count << ",\n";
    std::cout << "  \"matched_files\": " << files.size() << ",\n";
    std::cout << "  \"duplicates_found\": " << duplicate_count << ",\n";
    std::cout << "  \"hash_failures\": " << hash_failures << ",\n";
    std::cout << "  \"skipped_errors\": " << skipped_errors << ",\n";
    std::cout << "  \"elapsed_ms\": " << elapsed_ms << ",\n";
    std::cout << "  \"files\": [\n";

    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        std::cout << "    {"
                  << "\"path\": \"" << escape_json(f.path) << "\", "
                  << "\"ext\": \"" << escape_json(f.ext) << "\", "
                  << "\"size\": " << f.size << ", "
                  << "\"hash\": \"" << (f.hash_ok ? to_hex_string(f.hash) : "") << "\", "
                  << "\"duplicate\": " << (f.duplicate ? "true" : "false")
                  << "}"
                  << (i + 1 < files.size() ? "," : "")
                  << "\n";
    }

    std::cout << "  ]\n";
    std::cout << "}\n";

    return 0;
}