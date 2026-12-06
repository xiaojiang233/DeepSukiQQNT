#include "deepsuki/qqnt/platform/profile.hpp"

namespace deepsuki::qqnt::platform {

ClientProfile ClientProfile::windows() {
    return ClientProfile{};
}

ClientProfile ClientProfile::windowsLatest() {
    ClientProfile p;
    p.appId = 1600001604;
    p.subAppId = 537404806;
    p.version = "9.9.38-55173";
    p.wtloginAppClientVersion = 13172;
    p.qua = "V1_WIN_NQ_9.9.38_55173_GW_B";
    p.miscBitmap = 0x00b7fffc;
    p.ntSsoVersion = 23;
    p.tlv128Name = Tlv128Name::Empty;
    p.usesRegisterProxyOnlineFields = true;
    return p;
}

ClientProfile ClientProfile::linux() {
    ClientProfile p;
    p.appId = 1600001615;
    p.subAppId = 537404842;
    p.version = "3.2.36-55173";
    p.wtloginAppClientVersion = 13172;
    p.osName = "Linux";
    p.kernel = "Linux";
    p.vendorOs = "linux";
    p.qua = "V1_LNX_NQ_3.2.36_55173_GW_B";
    p.ntSsoVersion = 19;
    p.miscBitmap = 0x00b7fffc;
    p.mainSigMap = 0x0a1e10e0;
    p.tlv128Name = Tlv128Name::DeviceName;
    p.usesRegisterProxyOnlineFields = true;
    p.usesSsoHeartbeat = false;
    return p;
}

ClientProfile ClientProfile::linuxLatest() {
    return linux();
}

ClientProfile ClientProfile::macos() {
    ClientProfile p;
    p.appId = 1600001602;
    p.subAppId = 537200848;
    p.version = "6.9.23-20139";
    p.wtloginAppClientVersion = 13172;
    p.osName = "Mac";
    p.kernel = "Darwin";
    p.vendorOs = "mac";
    p.ntSsoVersion = 23;
    return p;
}

} // namespace deepsuki::qqnt::platform
