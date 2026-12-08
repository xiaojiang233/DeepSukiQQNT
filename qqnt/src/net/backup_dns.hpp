#pragma once

#include <expected>
#include <functional>
#include <string>
#include <vector>
#include <trantor/net/InetAddress.h>

namespace trantor { class EventLoop; }

namespace deepsuki::qqnt::net {

using DnsResult = std::expected<std::vector<trantor::InetAddress>, std::string>;

// Numeric c-ares server list; this query never resolves a DNS server hostname.
void resolveWithBackupDns(trantor::EventLoop* loop, std::string host, std::string servers,
                          std::function<void(DnsResult)> callback);

} // namespace deepsuki::qqnt::net
