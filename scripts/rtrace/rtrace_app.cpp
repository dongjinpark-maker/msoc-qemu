/*
 * rtrace_app: one KeyMint signing operation through Android's keystore2, with the QEMU plugin
 * scripts/rtrace/rtrace.c recording around it (HINT #122, see there).
 *
 *   rtrace_app [runs] [first run number]      (as root; default 3 runs, numbered from 1)
 *
 * An EC P-256 signing key "rtrace_key" (domain APP, so the key of the calling uid) is made once
 * and kept. Each run: start recording, createOperation (KeyMint begin: the security VM's
 * KeyMint opens the key blob, which asks the TEE's hwcrypto for the key encryption key), update,
 * finish (the signature), stop recording. Marks between the calls (x0 = 3, x1 = 1 .. 4) let
 * analyze.py cut the record into the three calls. The program writes its own memory map to
 * /data/local/tmp/rtrace/app.maps for the symbols.
 */
#include <aidl/android/system/keystore2/IKeystoreService.h>
#include <aidl/android/system/keystore2/IKeystoreSecurityLevel.h>
#include <aidl/android/system/keystore2/IKeystoreOperation.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <fstream>
#include <string>
#include <vector>

using namespace aidl::android::system::keystore2;
using namespace aidl::android::hardware::security::keymint;

/* the plugin's command: x0 = command, x1 = argument, HINT #122 (a NOP on the CPU) */
static void __attribute__((noinline)) rtrace(long cmd, long arg) {
    register long x0 asm("x0") = cmd;
    register long x1 asm("x1") = arg;
    asm volatile("hint #122" : : "r"(x0), "r"(x1) : "memory");
}

static double now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

template <KeyParameterValue::Tag T, typename V>
static KeyParameter param(Tag tag, V v) {
    return KeyParameter{.tag = tag, .value = KeyParameterValue::make<T>(v)};
}

static bool ok(const ndk::ScopedAStatus& s, const char* what) {
    if (!s.isOk()) {
        fprintf(stderr, "%s: %s\n", what, s.getDescription().c_str());
        return false;
    }
    return true;
}

int main(int argc, char** argv) {
    int runs = argc > 1 ? atoi(argv[1]) : 3;
    int first = argc > 2 ? atoi(argv[2]) : 1;

    ABinderProcess_startThreadPool();
    auto service = IKeystoreService::fromBinder(ndk::SpAIBinder(
            AServiceManager_waitForService("android.system.keystore2.IKeystoreService/default")));
    if (!service) {
        fprintf(stderr, "no keystore2\n");
        return 1;
    }
    std::shared_ptr<IKeystoreSecurityLevel> tee;
    if (!ok(service->getSecurityLevel(SecurityLevel::TRUSTED_ENVIRONMENT, &tee), "getSecurityLevel"))
        return 1;

    KeyDescriptor key{.domain = Domain::APP, .nspace = 0, .alias = "rtrace_key"};
    KeyEntryResponse entry;
    if (!service->getKeyEntry(key, &entry).isOk()) {
        std::vector<KeyParameter> gen = {
                param<KeyParameterValue::keyPurpose>(Tag::PURPOSE, KeyPurpose::SIGN),
                param<KeyParameterValue::algorithm>(Tag::ALGORITHM, Algorithm::EC),
                param<KeyParameterValue::ecCurve>(Tag::EC_CURVE, EcCurve::P_256),
                param<KeyParameterValue::digest>(Tag::DIGEST, Digest::SHA_2_256),
                param<KeyParameterValue::boolValue>(Tag::NO_AUTH_REQUIRED, true),
        };
        KeyMetadata md;
        if (!ok(tee->generateKey(key, std::nullopt, gen, 0, {}, &md), "generateKey")) return 1;
        printf("key generated\n");
    }

    std::vector<KeyParameter> op = {
            param<KeyParameterValue::keyPurpose>(Tag::PURPOSE, KeyPurpose::SIGN),
            param<KeyParameterValue::digest>(Tag::DIGEST, Digest::SHA_2_256),
    };
    std::vector<uint8_t> msg(64, 'm');
    for (int r = first; r < first + runs; r++) {
        CreateOperationResponse resp;
        std::optional<std::vector<uint8_t>> out, sig;
        double t0, t1, t2, t3;

        rtrace(1, r);
        rtrace(3, 1);
        t0 = now_ms();
        bool good = ok(tee->createOperation(key, op, false, &resp), "createOperation");
        t1 = now_ms();
        rtrace(3, 2);
        good = good && ok(resp.iOperation->update(msg, &out), "update");
        t2 = now_ms();
        rtrace(3, 3);
        good = good && ok(resp.iOperation->finish(std::nullopt, std::nullopt, &sig), "finish");
        t3 = now_ms();
        rtrace(3, 4);
        rtrace(2, r);
        printf("run %d: createOperation %.1f ms, update %.1f ms, finish %.1f ms, signature %zu bytes%s\n",
               r, t1 - t0, t2 - t1, t3 - t2, sig ? sig->size() : 0, good ? "" : " FAILED");
        if (!good) return 1;
    }

    std::ifstream maps("/proc/self/maps");
    std::ofstream("/data/local/tmp/rtrace/app.maps") << maps.rdbuf();
    return 0;
}
