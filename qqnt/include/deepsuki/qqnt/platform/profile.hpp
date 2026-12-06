#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::platform {

enum class Tlv128Name { OsName, DeviceName, Empty };

// Device and protocol metadata used during session negotiation.
struct ClientProfile {
    std::int32_t appId{1600001604};
    std::int32_t subAppId{537291048};
    std::string version{"9.9.19-35184"};
    std::uint32_t wtloginAppClientVersion{35184};
    std::string deviceName{"DeepSuki-QQNT"};
    std::string packageName{"com.tencent.qq"};
    std::string packageVersion{"2.0.0"};
    std::string apkSignature{"com.tencent.qq"}; // Binary-safe protocol value.
    std::string osName{"Windows"};
    std::string networkName{"Unknown"};
    std::string wtloginSdkVersion{"nt.wtlogin.0.0.1"};
    std::uint32_t ssoVersion{5};
    std::uint32_t miscBitmap{0x00b7fffc};
    std::uint32_t subSigMap{0};
    std::uint32_t mainSigMap{0x0a1e10e0};
    std::string kernel{"Windows_NT"};
    std::string vendorOs{"win32"};
    std::string qua{};
    std::uint32_t ntSsoVersion{23};
    // Empty = use the built-in QQ wtlogin server public key.
    std::vector<std::uint8_t> wtloginServerPublicKey{};
    Tlv128Name tlv128Name{Tlv128Name::OsName};
    bool usesRegisterProxyOnlineFields{false};
    bool usesSsoHeartbeat{true};

    static ClientProfile windows();
    static ClientProfile windowsLatest();
    static ClientProfile linux();
    static ClientProfile linuxLatest();
    static ClientProfile macos();
};

inline constexpr std::string_view kMsfHost = "msfwifi.3g.qq.com";
inline constexpr std::uint16_t kMsfPort = 8080;
inline constexpr std::string_view kDefaultQSignUrl = "http://127.0.0.1:18080/sign";
inline constexpr std::string_view kDefaultTraceParentPrefix = "01";

} // namespace deepsuki::qqnt::platform
