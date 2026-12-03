#include <dlfcn.h>
#include <unistd.h>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr const char* kDefaultWrapperPath = "./app/wrapper.node";
constexpr const char* kQua = "V1_LNX_NQ_3.2.35_54395_GW_B";

struct ChannelEvent {
    uint64_t id{0};
    std::string cmd;
    std::vector<uint8_t> data;
};

struct PendingChannelCtx {
    std::string cmd;
    void* ctx{nullptr};
};

std::mutex g_chan_mu;
std::condition_variable g_chan_cv;
uint64_t g_next_req_id = 1;
std::vector<ChannelEvent> g_queue;
std::unordered_map<uint64_t, PendingChannelCtx> g_pending;

bool is_safe_token(const std::string& s, size_t max_len) {
    if (s.empty() || s.size() > max_len) return false;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == ':') {
            continue;
        }
        return false;
    }
    return true;
}

bool decode_hex(const std::string& hex, std::vector<uint8_t>& out) {
    out.clear();
    if (hex == "-") return true;
    if (hex.size() % 2 != 0) return false;
    out.reserve(hex.size() / 2);
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = nib(hex[i]);
        int lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

std::string encode_hex(const uint8_t* p, size_t n) {
    static const char kHex[] = "0123456789abcdef";
    std::string s;
    s.resize(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s[i * 2] = kHex[(p[i] >> 4) & 0xF];
        s[i * 2 + 1] = kHex[p[i] & 0xF];
    }
    return s;
}

void on_qsec_channel_request(const char* cmd, const uint8_t* data, uint32_t len, void* qsec_ctx) {
    std::string cmd_str = cmd ? cmd : "";
    if (!is_safe_token(cmd_str, 192)) {
        std::fprintf(stderr, "[qsign_worker] dropped unsafe channel cmd len=%zu\n", cmd_str.size());
        return;
    }
    std::vector<uint8_t> bytes;
    if (data && len > 0) {
        bytes.assign(data, data + len);
    }
    uint64_t id = 0;
    {
        std::lock_guard<std::mutex> lk(g_chan_mu);
        id = g_next_req_id++;
        g_pending[id] = PendingChannelCtx{cmd_str, qsec_ctx};
        g_queue.push_back(ChannelEvent{id, cmd_str, std::move(bytes)});
        if (g_queue.size() > 64) {
            uint64_t dropped = g_queue.front().id;
            g_pending.erase(dropped);
            g_queue.erase(g_queue.begin());
        }
    }
    g_chan_cv.notify_all();
    std::fprintf(stderr, "[qsign_worker] channel_req id=%llu cmd=%s len=%u has_ctx=%d\n",
                 static_cast<unsigned long long>(id),
                 cmd_str.c_str(), len, qsec_ctx != nullptr ? 1 : 0);
}

void make_libcpp_string(uint8_t out[24], const std::string& value) {
    std::memset(out, 0, 24);
    const size_t n = value.size();
    if (n < 23) {
        out[0] = static_cast<uint8_t>(n * 2);
        if (n > 0) std::memcpy(out + 1, value.data(), n);
    } else {
        const size_t capacity = (n + 16) & ~size_t(15);
        *reinterpret_cast<uint64_t*>(out) = capacity | 1;
        *reinterpret_cast<uint64_t*>(out + 8) = n;
        *reinterpret_cast<const char**>(out + 16) = value.c_str();
    }
}

void write_requests_json(FILE* ipc_out, const std::vector<ChannelEvent>& reqs) {
    std::fputc('[', ipc_out);
    for (size_t i = 0; i < reqs.size(); ++i) {
        if (i > 0) std::fputc(',', ipc_out);
        std::string hex = encode_hex(reqs[i].data.data(), reqs[i].data.size());
        std::fprintf(ipc_out, "{\"id\":%llu,\"cmd\":\"%s\",\"data\":\"%s\"}",
                     static_cast<unsigned long long>(reqs[i].id),
                     reqs[i].cmd.c_str(),
                     hex.c_str());
    }
    std::fputc(']', ipc_out);
}

std::vector<ChannelEvent> drain_requests(int wait_ms) {
    if (wait_ms > 250) wait_ms = 250;
    if (wait_ms < 0) wait_ms = 0;
    std::unique_lock<std::mutex> lk(g_chan_mu);
    if (g_queue.empty() && wait_ms > 0) {
        g_chan_cv.wait_for(lk, std::chrono::milliseconds(wait_ms), [] { return !g_queue.empty(); });
    }
    std::vector<ChannelEvent> drained;
    drained.swap(g_queue);
    return drained;
}

}  // namespace

static const char* resolve_wrapper_path() {
    const char* env_path = std::getenv("DEEPSUKI_WRAPPER_PATH");
    if (env_path && env_path[0] != '\0') return env_path;
    return kDefaultWrapperPath;
}

int main(int argc, char** argv) {
    bool check_only = (argc > 1 && std::strcmp(argv[1], "--check") == 0);
    int ipc_fd = dup(STDOUT_FILENO);
    if (ipc_fd < 0) return 1;
    if (dup2(STDERR_FILENO, STDOUT_FILENO) < 0) return 1;
    FILE* ipc_out = fdopen(ipc_fd, "w");
    if (!ipc_out) return 1;
    setvbuf(ipc_out, nullptr, _IOLBF, 0);

    const char* wrapper_path = resolve_wrapper_path();
    void* h = dlopen(wrapper_path, RTLD_LAZY | RTLD_GLOBAL);
    if (!h) {
        std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"dlopen failed\"}\n");
        return 1;
    }
    void* anchor = dlsym(h, "http_server_init");
    Dl_info info{};
    if (!anchor || !dladdr(anchor, &info)) {
        std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"base lookup failed\"}\n");
        return 1;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(info.dli_fbase);

    using CtorFn = void (*)(void*);
    using InitSecFn = bool (*)(void*, void*, void*);
    using SignCbFn = bool (*)(void*, void*, void*, void*, int);
    using RegisterChanFn = void (*)(void*);
    using StartChanFn = void (*)(int, const char*);
    using CompleteChanFn = void (*)(const char*, const uint8_t*, uint32_t, int, void*);
    using DeleteFn = void (*)(void*);

    auto fn_ctor = reinterpret_cast<CtorFn>(base + 0x351fb20);
    auto fn_init_sec = reinterpret_cast<InitSecFn>(base + 0x3522650);
    auto fn_sign = reinterpret_cast<SignCbFn>(base + 0x3523110);
    auto fn_reg_chan = reinterpret_cast<RegisterChanFn>(base + 0x684c14b);
    auto fn_start_chan = reinterpret_cast<StartChanFn>(base + 0x6859ac5);
    auto fn_complete_chan = reinterpret_cast<CompleteChanFn>(base + 0x68561ed);
    auto fn_delete = reinterpret_cast<DeleteFn>(dlsym(h, "_ZdlPv"));

    uint8_t* obj = new uint8_t[0x4000];
    std::memset(obj, 0, 0x4000);
    fn_ctor(obj);
    if (check_only) {
        std::fprintf(ipc_out, "{\"ok\":true,\"wrapper\":\"%s\"}\n", wrapper_path);
        delete[] obj;
        return 0;
    }

    bool initialized = false;
    bool channel_registered = false;
    std::string cur_uin = "0";

    std::fprintf(stderr, "[qsign_worker] ready\n");

    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        std::istringstream iss(line);
        std::string op;
        iss >> op;

        if (op == "QUIT") {
            std::fprintf(ipc_out, "{\"ok\":true}\n");
            break;
        } else if (op == "INIT") {
            std::string uin, machine_id, qimei, data_dir;
            int wait_ms = 25;
            if (!(iss >> uin >> machine_id >> qimei >> data_dir)) {
                std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"bad INIT args\"}\n");
                continue;
            }
            if (!(iss >> wait_ms)) wait_ms = 25;
            if (machine_id == "-") machine_id.clear();
            if (qimei == "-") qimei.clear();

            if (!channel_registered) {
                fn_reg_chan(reinterpret_cast<void*>(&on_qsec_channel_request));
                fn_start_chan(1, kQua);
                channel_registered = true;
            }

            std::string empty_s;
            std::string qua_s = kQua;
            uint8_t secArgs[5 * 24];
            uint8_t dirArg[24];
            make_libcpp_string(secArgs + 0 * 24, empty_s);
            make_libcpp_string(secArgs + 1 * 24, qimei);
            make_libcpp_string(secArgs + 2 * 24, qua_s);
            make_libcpp_string(secArgs + 3 * 24, uin);
            make_libcpp_string(secArgs + 4 * 24, machine_id);
            make_libcpp_string(dirArg, data_dir);

            bool ok = fn_init_sec(obj, secArgs, dirArg);
            if (ok && uin != cur_uin && uin != "0") {
                fn_start_chan(1, uin.c_str());
            }
            if (ok) {
                initialized = true;
                cur_uin = uin;
            }
            auto reqs = drain_requests(ok ? wait_ms : 0);
            std::fprintf(ipc_out, "{\"ok\":%s,\"requests\":", ok ? "true" : "false");
            write_requests_json(ipc_out, reqs);
            std::fprintf(ipc_out, "}\n");
        } else if (op == "SIGN") {
            std::string cmd, hex_src;
            uint32_t seq = 0;
            if (!(iss >> cmd >> seq >> hex_src) || !is_safe_token(cmd, 192)) {
                std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"bad SIGN args\"}\n");
                continue;
            }
            if (!initialized) {
                std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"worker not initialized\"}\n");
                continue;
            }
            std::vector<uint8_t> body;
            if (!decode_hex(hex_src, body)) {
                std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"invalid hex src\"}\n");
                continue;
            }
            uint8_t cmdstr[24];
            make_libcpp_string(cmdstr, cmd);
            struct Span {
                const uint8_t* b;
                const uint8_t* e;
            } span{body.data(), body.data() + body.size()};
            uint8_t out[0x300];
            std::memset(out, 0, sizeof(out));

            bool ok = fn_sign(obj, cmdstr, &span, out, static_cast<int>(seq));
            std::string parts[3];
            for (int i = 0; i < 3; ++i) {
                uint8_t* s = out + i * 0x18;
                const uint8_t* p = nullptr;
                uint64_t sz = 0;
                if (s[0] & 1) {
                    p = *reinterpret_cast<const uint8_t**>(s + 0x10);
                    sz = *reinterpret_cast<const uint64_t*>(s + 8);
                } else {
                    p = s + 1;
                    sz = s[0] >> 1;
                }
                if (p && sz > 0) parts[i] = encode_hex(p, static_cast<size_t>(sz));
                if ((s[0] & 1) && p && fn_delete) {
                    fn_delete(const_cast<uint8_t*>(p));
                }
                std::memset(s, 0, 0x18);
            }
            auto reqs = drain_requests(0);
            std::fprintf(stderr,
                         "[qsign_worker] sign cmd=%s seq=%u ok=%d sign=%zu token=%zu extra=%zu reqs=%zu\n",
                         cmd.c_str(), seq, ok ? 1 : 0,
                         parts[2].size() / 2, parts[0].size() / 2, parts[1].size() / 2, reqs.size());
            std::fprintf(ipc_out,
                         "{\"ok\":%s,\"sign\":\"%s\",\"token\":\"%s\",\"extra\":\"%s\",\"requests\":",
                         ok ? "true" : "false",
                         parts[2].c_str(), parts[0].c_str(), parts[1].c_str());
            write_requests_json(ipc_out, reqs);
            std::fprintf(ipc_out, "}\n");
        } else if (op == "COMPLETE") {
            uint64_t req_id = 0;
            int ok_flag = 0;
            std::string label, hex_resp;
            int wait_ms = 20;
            if (!(iss >> req_id >> ok_flag >> label >> hex_resp)) {
                std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"bad COMPLETE args\"}\n");
                continue;
            }
            if (!(iss >> wait_ms)) wait_ms = 20;
            std::vector<uint8_t> resp;
            if (!decode_hex(hex_resp, resp)) {
                std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"invalid hex resp\"}\n");
                continue;
            }
            PendingChannelCtx ctx_entry;
            bool found = false;
            {
                std::lock_guard<std::mutex> lk(g_chan_mu);
                auto it = g_pending.find(req_id);
                if (it != g_pending.end()) {
                    ctx_entry = std::move(it->second);
                    g_pending.erase(it);
                    found = true;
                }
            }
            if (!found) {
                std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"unknown req_id\"}\n");
                continue;
            }
            const std::string& cb_label = ok_flag ? ctx_entry.cmd : label;
            fn_complete_chan(cb_label.c_str(), resp.data(),
                             static_cast<uint32_t>(resp.size()),
                             ok_flag ? 1 : 0, ctx_entry.ctx);
            auto reqs = drain_requests(wait_ms);
            std::fprintf(stderr,
                         "[qsign_worker] complete id=%llu cmd=%s ok=%d resp_len=%zu next_reqs=%zu\n",
                         static_cast<unsigned long long>(req_id),
                         ctx_entry.cmd.c_str(), ok_flag ? 1 : 0, resp.size(), reqs.size());
            std::fprintf(ipc_out, "{\"ok\":true,\"requests\":");
            write_requests_json(ipc_out, reqs);
            std::fprintf(ipc_out, "}\n");
        } else if (op == "POLL") {
            int wait_ms = 0;
            if (!(iss >> wait_ms)) wait_ms = 0;
            auto reqs = drain_requests(wait_ms);
            std::fprintf(ipc_out, "{\"ok\":true,\"requests\":");
            write_requests_json(ipc_out, reqs);
            std::fprintf(ipc_out, "}\n");
        } else {
            std::fprintf(ipc_out, "{\"ok\":false,\"error\":\"unknown op\"}\n");
        }
    }

    return 0;
}