// Stand-in for the types of the HIDL interface android.hardware.gatekeeper@1.0 (what hidl-gen
// makes of hardware/interfaces/gatekeeper/1.0/types.hal), for scripts/vts_build.sh, which does
// not build hidl-gen and libhidl. The KeyMint VTS (AuthTest.cpp) uses this interface only on
// devices without the AIDL Gatekeeper (before Android U); IGatekeeper::getService() of the
// stand-in finds no instance, so that path is never taken. The values are those of types.hal.
#pragma once

#include <cstdint>
#include <vector>

namespace android::hardware::gatekeeper::V1_0 {

enum class GatekeeperStatusCode : int32_t {
    STATUS_REENROLL = 1,
    STATUS_OK = 0,
    ERROR_GENERAL_FAILURE = -1,
    ERROR_RETRY_TIMEOUT = -2,
    ERROR_NOT_IMPLEMENTED = -3,
};

struct GatekeeperResponse {
    GatekeeperStatusCode code;
    uint32_t timeout;
    std::vector<uint8_t> data;
};

}  // namespace android::hardware::gatekeeper::V1_0
