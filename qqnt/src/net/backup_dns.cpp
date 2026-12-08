#include "backup_dns.hpp"

#ifdef _WIN32
#include <winsock2.h>
#else
#include <poll.h>
#endif
#include <ares.h>
#include <trantor/net/EventLoop.h>

#include <map>
#include <memory>
#include <utility>

namespace deepsuki::qqnt::net {
namespace {

#ifdef _WIN32
using PollFd = WSAPOLLFD;
#else
using PollFd = pollfd;
#endif

// Initialize before worker threads start; Trantor may also use c-ares.
const struct CaresLibrary {
    int status = ares_library_init(ARES_LIB_INIT_ALL);
    ~CaresLibrary() { if (status == ARES_SUCCESS) ares_library_cleanup(); }
} kCares;

class Lookup : public std::enable_shared_from_this<Lookup> {
public:
    Lookup(trantor::EventLoop* loop, std::function<void(DnsResult)> callback)
        : loop_(loop), callback_(std::move(callback)) {}
    ~Lookup() { if (channel_) ares_destroy(channel_); }

    void start(const std::string& host, const std::string& servers) {
        if (kCares.status != ARES_SUCCESS) {
            finish(std::unexpected("could not initialize DNS library"));
            return;
        }

        ares_options options{};
        options.flags = ARES_FLAG_NOSEARCH;
        options.timeout = 700;
        options.tries = 1;  // One pass through the server list; c-ares handles TCP on truncation.
        char dnsOnly[] = "b";
        options.lookups = dnsOnly;
        options.sock_state_cb = [](void* self, ares_socket_t fd, int readable, int writable) {
            auto& sockets = static_cast<Lookup*>(self)->sockets_;
            const short events = static_cast<short>((readable ? POLLIN : 0) | (writable ? POLLOUT : 0));
            if (events) sockets[fd] = events;
            else sockets.erase(fd);
        };
        options.sock_state_cb_data = this;
        int status = ares_init_options(&channel_, &options,
            ARES_OPT_FLAGS | ARES_OPT_TIMEOUTMS | ARES_OPT_TRIES | ARES_OPT_LOOKUPS |
            ARES_OPT_SOCK_STATE_CB | ARES_OPT_NOROTATE);
        if (status == ARES_SUCCESS) status = ares_set_servers_ports_csv(channel_, servers.c_str());
        if (status != ARES_SUCCESS) {
            finish(std::unexpected(ares_strerror(status)));
            return;
        }

        ares_addrinfo_hints hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_flags = ARES_AI_NOSORT;
        ares_getaddrinfo(channel_, host.c_str(), nullptr, &hints,
            [](void* self, int status, int, ares_addrinfo* info) {
                std::unique_ptr<ares_addrinfo, decltype(&ares_freeaddrinfo)> result(info, ares_freeaddrinfo);
                auto& lookup = *static_cast<Lookup*>(self);
                if (status == ARES_EDESTRUCTION || status == ARES_ECANCELLED) return;
                if (status != ARES_SUCCESS) {
                    lookup.finish(std::unexpected(ares_strerror(status)));
                    return;
                }
                std::vector<trantor::InetAddress> addresses;
                for (auto* node = info ? info->nodes : nullptr; node; node = node->ai_next) {
                    if (node->ai_family == AF_INET && node->ai_addrlen >= sizeof(sockaddr_in)) {
                        addresses.emplace_back(*reinterpret_cast<const sockaddr_in*>(node->ai_addr));
                    } else if (node->ai_family == AF_INET6 && node->ai_addrlen >= sizeof(sockaddr_in6)) {
                        addresses.emplace_back(*reinterpret_cast<const sockaddr_in6*>(node->ai_addr));
                    }
                }
                lookup.finish(std::move(addresses));
            }, this);
        if (!done_) tickLater();
    }

private:
    void finish(DnsResult result) {
        if (done_) return;
        done_ = true;
        // Never run user callbacks or destroy the channel inside a c-ares callback.
        loop_->queueInLoop([callback = std::move(callback_), result = std::move(result)]() mutable {
            callback(std::move(result));
        });
    }

    void tickLater() {
        loop_->runAfter(0.02, [self = shared_from_this()] { self->tick(); });
    }

    void tick() {
        // Nonblocking readiness check. The poll snapshot can become stale during a c-ares callback.
        std::vector<PollFd> fds;
        for (const auto& [fd, events] : sockets_) fds.push_back({fd, events, 0});
        if (!fds.empty()) {
#ifdef _WIN32
            const int ready = WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), 0);
#else
            const int ready = poll(fds.data(), static_cast<nfds_t>(fds.size()), 0);
#endif
            if (ready > 0) {
                for (const auto& fd : fds) {
                    if (done_) break;
                    if (!fd.revents || !sockets_.contains(fd.fd)) continue;
                    const bool error = (fd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0;
                    ares_process_fd(channel_, (error || (fd.revents & POLLIN)) ? fd.fd : ARES_SOCKET_BAD,
                                    (error || (fd.revents & POLLOUT)) ? fd.fd : ARES_SOCKET_BAD);
                }
            }
        }
        if (done_) return;
        ares_process_fd(channel_, ARES_SOCKET_BAD, ARES_SOCKET_BAD);
        if (!done_) tickLater();
    }

    trantor::EventLoop* loop_;
    std::function<void(DnsResult)> callback_;
    ares_channel channel_ = nullptr;
    std::map<ares_socket_t, short> sockets_;
    bool done_ = false;
};

} // namespace

void resolveWithBackupDns(trantor::EventLoop* loop, std::string host, std::string servers,
                          std::function<void(DnsResult)> callback) {
    std::make_shared<Lookup>(loop, std::move(callback))->start(host, servers);
}

} // namespace deepsuki::qqnt::net
