#include "deepsuki/qqnt/net/resource_loader.hpp"
#include "deepsuki/qqnt/net/async_http.hpp"

#include <trantor/net/EventLoop.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace deepsuki::qqnt::net {
namespace {

constexpr std::size_t kMaxBytes = 100U * 1024U * 1024U;

int digit(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

struct FileResult {
    std::mutex mutex;
    std::optional<ResourceResult> value;
};

struct FileJob {
    std::string path;
    std::weak_ptr<FileResult> result;
};

class FileReadPool {
public:
    FileReadPool() {
        for (auto& worker : workers_) worker = std::jthread([this](std::stop_token stop) { run(stop); });
    }

    bool submit(FileJob job) {
        std::lock_guard lock(mutex_);
        if (jobs_.size() >= 8) return false;
        jobs_.push_back(std::move(job));
        ready_.notify_one();
        return true;
    }

private:
    static ResourceResult read(const std::string& path, std::stop_token stop, const std::weak_ptr<FileResult>& wanted) {
#ifndef _WIN32
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) return std::unexpected(std::string("resource file could not be opened"));
        struct FdGuard { int fd; ~FdGuard() { ::close(fd); } } guard{fd};
        struct stat info{};
        if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode))
            return std::unexpected(std::string("resource is not a regular file"));
        if (info.st_size < 0 || static_cast<std::uint64_t>(info.st_size) > kMaxBytes)
            return std::unexpected(std::string("resource exceeds 100 MiB"));
        std::vector<std::uint8_t> bytes;
        bytes.reserve(static_cast<std::size_t>(info.st_size));
        std::array<std::uint8_t, 65536> chunk{};
        while (!stop.stop_requested() && !wanted.expired()) {
            const auto count = ::read(fd, chunk.data(), chunk.size());
            if (count == 0) return bytes;
            if (count < 0) {
                if (errno == EINTR) continue;
                return std::unexpected(std::string("resource file could not be read"));
            }
            if (static_cast<std::size_t>(count) > kMaxBytes - bytes.size())
                return std::unexpected(std::string("resource exceeds 100 MiB"));
            bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + count);
        }
        return std::unexpected(std::string("resource read cancelled"));
#else
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec))
            return std::unexpected(std::string("resource is not a regular file"));
        const auto size = std::filesystem::file_size(path, ec);
        if (ec) return std::unexpected(std::string("resource file size is unavailable"));
        if (size > kMaxBytes) return std::unexpected(std::string("resource exceeds 100 MiB"));
        std::ifstream file(path, std::ios::binary);
        if (!file) return std::unexpected(std::string("resource file could not be opened"));
        std::vector<std::uint8_t> bytes;
        bytes.reserve(static_cast<std::size_t>(size));
        std::array<char, 65536> chunk{};
        while (file && !stop.stop_requested() && !wanted.expired()) {
            file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            const auto count = static_cast<std::size_t>(file.gcount());
            if (count > kMaxBytes - bytes.size())
                return std::unexpected(std::string("resource exceeds 100 MiB"));
            bytes.insert(bytes.end(), chunk.data(), chunk.data() + count);
        }
        if (stop.stop_requested() || wanted.expired()) return std::unexpected(std::string("resource read cancelled"));
        if (!file.eof()) return std::unexpected(std::string("resource file could not be read"));
        return bytes;
#endif
    }

    void run(std::stop_token stop) {
        while (!stop.stop_requested()) {
            FileJob job;
            {
                std::unique_lock lock(mutex_);
                if (!ready_.wait(lock, stop, [this] { return !jobs_.empty(); })) return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            if (!job.result.expired()) {
                auto value = read(job.path, stop, job.result);
                if (auto result = job.result.lock()) {
                    std::lock_guard lock(result->mutex);
                    result->value.emplace(std::move(value));
                }
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable_any ready_;
    std::deque<FileJob> jobs_;
    std::array<std::jthread, 2> workers_;
};

FileReadPool& fileReadPool() {
    static FileReadPool pool;
    return pool;
}

} // namespace

ResourceResult decodeResourceBase64(std::string_view input) {
    std::vector<std::uint8_t> out;
    std::uint32_t bits = 0;
    unsigned bitCount = 0, symbols = 0, padding = 0;
    for (unsigned char c : input) {
        if (c == '\r' || c == '\n') continue;
        if (c == '=') {
            if (++padding > 2) return std::unexpected(std::string("invalid base64 padding"));
            continue;
        }
        const int value = digit(c);
        if (value < 0 || padding) return std::unexpected(std::string("invalid base64 character"));
        ++symbols;
        bits = (bits << 6U) | static_cast<std::uint32_t>(value);
        bitCount += 6;
        if (bitCount >= 8) {
            bitCount -= 8;
            if (out.size() == kMaxBytes) return std::unexpected(std::string("resource exceeds 100 MiB"));
            out.push_back(static_cast<std::uint8_t>((bits >> bitCount) & 0xffU));
        }
    }
    const auto remainder = symbols % 4;
    if (remainder == 1 || (padding && (symbols + padding) % 4 != 0) ||
        (padding && padding != (4 - remainder) % 4) ||
        (bitCount && (bits & ((1U << bitCount) - 1U)) != 0))
        return std::unexpected(std::string("invalid base64 encoding"));
    return out;
}

void loadResource(trantor::EventLoop* loop, const std::string& ref,
                  std::function<void(ResourceResult)> callback) {
    if (ref.rfind("base64://", 0) == 0) {
        auto decoded = decodeResourceBase64(std::string_view(ref).substr(9));
        if (decoded && decoded->empty()) callback(std::unexpected(std::string("base64 resource is empty")));
        else callback(std::move(decoded));
        return;
    }
    if (ref.rfind("http://", 0) == 0 || ref.rfind("https://", 0) == 0) {
        asyncHttp(loop, "GET", ref, {}, {}, kMaxBytes, [callback = std::move(callback)](auto response) {
            if (!response) callback(std::unexpected(response.error()));
            else if (response->status < 200 || response->status >= 300)
                callback(std::unexpected("resource HTTP status " + std::to_string(response->status)));
            else callback(std::vector<std::uint8_t>(response->body.begin(), response->body.end()));
        });
        return;
    }
    if (!loop) { callback(std::unexpected(std::string("event loop is unavailable"))); return; }
    std::string path = ref;
    if (path.rfind("file://", 0) == 0) {
        path.erase(0, 7);
        if (path.size() >= 3 && path[0] == '/' && path[2] == ':') path.erase(0, 1);
    }
    auto result = std::make_shared<FileResult>();
    if (!fileReadPool().submit({std::move(path), result})) {
        callback(std::unexpected(std::string("resource read queue is full")));
        return;
    }
    auto poll = std::make_shared<std::function<void()>>();
    std::weak_ptr<std::function<void()>> weakPoll = poll;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    *poll = [loop, result, callback = std::move(callback), weakPoll, deadline]() mutable {
        std::optional<ResourceResult> value;
        {
            std::lock_guard lock(result->mutex);
            if (result->value) value.emplace(std::move(*result->value));
        }
        if (value) { callback(std::move(*value)); return; }
        if (std::chrono::steady_clock::now() >= deadline) {
            callback(std::unexpected(std::string("resource read timed out")));
            return;
        }
        if (auto next = weakPoll.lock()) loop->runAfter(0.01, [next] { (*next)(); });
    };
    loop->runAfter(0.01, [poll] { (*poll)(); });
}

} // namespace deepsuki::qqnt::net
