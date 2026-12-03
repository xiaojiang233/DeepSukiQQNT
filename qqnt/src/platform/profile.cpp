#include "deepsuki/qqnt/platform/profile.hpp"

namespace deepsuki::qqnt::platform {

ClientProfile ClientProfile::windows() {
    return ClientProfile{};
}

ClientProfile ClientProfile::windowsLatest() {
    ClientProfile p;
    p.appId = 1600001604;
    p.subAppId = 537391474;
    p.version = "9.9.37-54395";
    p.wtloginAppClientVersion = 54395;
    p.qua = "V1_WIN_NQ_9.9.37_54395_GW_B";
    p.miscBitmap = 32764;
    return p;
}

ClientProfile ClientProfile::linux() {
    ClientProfile p;
    p.appId = 1600001615;
    p.subAppId = 537345891;
    p.version = "3.2.26-46494";
    p.wtloginAppClientVersion = 46494;
    p.osName = "Linux";
    p.kernel = "Linux";
    p.vendorOs = "linux";
    p.qua = "V1_LNX_NQ_3.2.26_46494_GW_B";
    p.ntSsoVersion = 19;
    p.miscBitmap = 32764;
    p.mainSigMap = 169742560;
    return p;
}

ClientProfile ClientProfile::linuxLatest() {
    ClientProfile p = linux();
    p.subAppId = 537391511;
    p.version = "3.2.35-54395";
    p.wtloginAppClientVersion = 54395;
    p.qua = "V1_LNX_NQ_3.2.35_54395_GW_B";
    return p;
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
