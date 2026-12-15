// Stand-in for the client side of the HIDL interface android.hardware.gatekeeper@1.0; see types.h.
#pragma once

#include <string>

#include <android/hardware/gatekeeper/1.0/types.h>
#include <utils/RefBase.h>
#include <utils/StrongPointer.h>

namespace android::hardware::gatekeeper::V1_0 {

struct IGatekeeper : public virtual ::android::RefBase {
    struct Return {
        bool isOk() const { return false; }
    };
    // No HIDL Gatekeeper on this device (it has the AIDL one).
    static ::android::sp<IGatekeeper> getService(const std::string& /* name */ = "default") {
        return nullptr;
    }
    template <typename... Args>
    Return enroll(Args&&...) { return {}; }
    template <typename... Args>
    Return verify(Args&&...) { return {}; }
};

}  // namespace android::hardware::gatekeeper::V1_0
