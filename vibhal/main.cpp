// Avium vibhal v4.2: AIDL v2 vibrator HAL for Meizu 18s (aw8697) on AviumUI GSI
// v4.2: watchdog re-asserts the service name (the QC HAL can steal it),
//       async callbacks + composite primitives, one write per pulse.

#include <aidl/android/hardware/vibrator/BnVibrator.h>
#include <android/binder_ibinder.h>
#include <android/binder_status.h>
#include <android/log.h>
#include <dlfcn.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using aidl::android::hardware::vibrator::BnVibrator;
using aidl::android::hardware::vibrator::Braking;
using aidl::android::hardware::vibrator::CompositeEffect;
using aidl::android::hardware::vibrator::CompositePrimitive;
using aidl::android::hardware::vibrator::Effect;
using aidl::android::hardware::vibrator::EffectStrength;
using aidl::android::hardware::vibrator::IVibrator;
using aidl::android::hardware::vibrator::IVibratorCallback;
using aidl::android::hardware::vibrator::PrimitivePwle;
using ndk::ScopedAStatus;

#define LOG_TAG "avium_vibhal"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace {

constexpr const char* kDir = "/sys/class/timed_output/vibrator";
constexpr const char* kCfgPath = "/data/adb/vibhal/config";

struct Cfg {
    int clickMs = 25;
    int doubleMs = 18;
    int doubleGapMs = 60;
    int tickMs = 12;
    int thudMs = 40;
    int popMs = 10;
    int heavyMs = 50;
    int textureMs = 8;
    int gain = 255;
    int vmax = -1;
    int mback = -1;
} g_cfg;

std::mutex g_ioMtx;
int g_fdEnable = -1;
int g_fdGain = -1;
int g_lastGain = -1;

void loadConfig() {
    FILE* f = fopen(kCfgPath, "re");
    if (f == nullptr) {
        LOGI("no config at %s, using defaults", kCfgPath);
        return;
    }
    char line[128];
    while (fgets(line, sizeof(line), f) != nullptr) {
        char key[48];
        int val = 0;
        if (sscanf(line, "%47[A-Za-z0-9_]=%d", key, &val) != 2) continue;
        std::string k(key);
        if (k == "click_ms") g_cfg.clickMs = val;
        else if (k == "double_ms") g_cfg.doubleMs = val;
        else if (k == "double_gap_ms") g_cfg.doubleGapMs = val;
        else if (k == "tick_ms") g_cfg.tickMs = val;
        else if (k == "thud_ms") g_cfg.thudMs = val;
        else if (k == "pop_ms") g_cfg.popMs = val;
        else if (k == "heavy_ms") g_cfg.heavyMs = val;
        else if (k == "texture_ms") g_cfg.textureMs = val;
        else if (k == "gain") g_cfg.gain = val;
        else if (k == "vmax") g_cfg.vmax = val;
        else if (k == "mback") g_cfg.mback = val;
        else LOGI("unknown config key %s", key);
    }
    fclose(f);
    LOGI("config: click=%d double=%d/%d tick=%d thud=%d pop=%d heavy=%d texture=%d gain=%d vmax=%d mback=%d",
         g_cfg.clickMs, g_cfg.doubleMs, g_cfg.doubleGapMs, g_cfg.tickMs, g_cfg.thudMs, g_cfg.popMs,
         g_cfg.heavyMs, g_cfg.textureMs, g_cfg.gain, g_cfg.vmax, g_cfg.mback);
}

int openNode(const char* name) {
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", kDir, name);
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) LOGI("open %s failed: %s", path, strerror(errno));
    return fd;
}

void writeNode(int& fd, const char* name, const char* value) {
    std::lock_guard<std::mutex> lk(g_ioMtx);
    if (fd < 0) fd = openNode(name);
    if (fd < 0) return;
    if (write(fd, value, strlen(value)) < 0) {
        LOGI("write %s=%s failed: %s", name, value, strerror(errno));
    }
}

void setGain(int amp) {
    if (amp < 0) amp = 0;
    if (amp > 255) amp = 255;
    if (amp == g_lastGain) return;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", amp);
    writeNode(g_fdGain, "gain", buf);
    g_lastGain = amp;
}

void pulse(int ms, int amp) {
    if (ms <= 0) return;
    if (ms > 3000) ms = 3000;
    setGain(amp);
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", ms);
    writeNode(g_fdEnable, "enable", buf);
}

struct Profile {
    int ms;
    int repeat;
    int gapMs;
};

Profile profileFor(int effect) {
    switch (effect) {
        case 0: return {g_cfg.clickMs, 1, 0};
        case 1: return {g_cfg.doubleMs, 2, g_cfg.doubleGapMs};
        case 2: return {g_cfg.tickMs, 1, 0};
        case 3: return {g_cfg.thudMs, 1, 0};
        case 4: return {g_cfg.popMs, 1, 0};
        case 5: return {g_cfg.heavyMs, 1, 0};
        case 6: return {g_cfg.textureMs, 1, 0};
        default: return {g_cfg.clickMs, 1, 0};
    }
}

int strengthScale(int strength) {
    switch (strength) {
        case 0: return 70;
        case 1: return 85;
        case 2: return 100;
        default: return 100;
    }
}

// CompositePrimitive: 0 NOOP, 1 CLICK, 2 THUD, 3 SPIN, 4 QUICK_RISE,
//                     5 SLOW_RISE, 6 QUICK_FALL, 7 LIGHT_TICK, 8 LOW_TICK
int primitiveMs(int primitive) {
    switch (primitive) {
        case 0: return 0;
        case 1: return 12;
        case 2: return 20;
        case 3: return 30;
        case 4: return 60;
        case 5: return 90;
        case 6: return 40;
        case 7: return 8;
        case 8: return 12;
        default: return 12;
    }
}

void playProfileBlocking(Profile p, int amp) {
    for (int i = 0; i < p.repeat; ++i) {
        pulse(p.ms, amp);
        usleep(p.ms * 1000);
        if (i + 1 < p.repeat && p.gapMs > 0) usleep(p.gapMs * 1000);
    }
}

class Vib : public BnVibrator {
  public:
    ScopedAStatus getCapabilities(int32_t* _out) override {
        *_out = IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_PERFORM_CALLBACK |
               IVibrator::CAP_AMPLITUDE_CONTROL;
        return ScopedAStatus::ok();
    }

    ScopedAStatus off() override {
        writeNode(g_fdEnable, "enable", "0");
        return ScopedAStatus::ok();
    }

    ScopedAStatus on(int32_t timeoutMs,
                     const std::shared_ptr<IVibratorCallback>& callback) override {
        pulse(timeoutMs, g_cfg.gain);
        if (callback) {
            std::thread([timeoutMs, callback]() {
                usleep(timeoutMs * 1000);
                callback->onComplete();
            }).detach();
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus perform(Effect effect, EffectStrength strength,
                          const std::shared_ptr<IVibratorCallback>& callback,
                          int32_t* _out) override {
        int e = static_cast<int>(effect);
        Profile p = profileFor(e);
        int total = p.ms * p.repeat + (p.repeat > 1 ? p.gapMs * (p.repeat - 1) : 0);
        *_out = total;
        int amp = g_cfg.gain * strengthScale(static_cast<int>(strength)) / 100;
        if (amp < 16) amp = 16;
        if (callback) {
            std::thread([p, amp, callback]() {
                playProfileBlocking(p, amp);
                callback->onComplete();
            }).detach();
        } else {
            std::thread([p, amp]() { playProfileBlocking(p, amp); }).detach();
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus getSupportedEffects(std::vector<Effect>* _out) override {
        _out->clear();
        for (int i = 0; i <= 6; ++i) _out->push_back(static_cast<Effect>(i));
        return ScopedAStatus::ok();
    }

    ScopedAStatus setAmplitude(float amplitude) override {
        int amp = static_cast<int>(amplitude * 255.0f);
        if (amp < 0) amp = 0;
        if (amp > 255) amp = 255;
        g_cfg.gain = amp;
        return ScopedAStatus::ok();
    }

    ScopedAStatus setExternalControl(bool enabled) override {
        (void)enabled;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getCompositionDelayMax(int32_t* _out) override {
        *_out = 1000;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getCompositionSizeMax(int32_t* _out) override {
        *_out = 16;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getSupportedPrimitives(std::vector<CompositePrimitive>* _out) override {
        _out->clear();
        for (int i = 1; i <= 8; ++i) _out->push_back(static_cast<CompositePrimitive>(i));
        return ScopedAStatus::ok();
    }

    ScopedAStatus getPrimitiveDuration(CompositePrimitive primitive, int32_t* _out) override {
        *_out = primitiveMs(static_cast<int>(primitive));
        return ScopedAStatus::ok();
    }

    ScopedAStatus compose(const std::vector<CompositeEffect>& composite,
                          const std::shared_ptr<IVibratorCallback>& callback) override {
        std::vector<CompositeEffect> steps = composite;
        int baseGain = g_cfg.gain;
        if (steps.empty()) {
            pulse(g_cfg.clickMs, baseGain);
            if (callback) {
                std::thread([callback]() {
                    usleep(g_cfg.clickMs * 1000);
                    callback->onComplete();
                }).detach();
            }
            return ScopedAStatus::ok();
        }
        std::thread([steps, baseGain, callback]() {
            for (const auto& step : steps) {
                int ms = primitiveMs(static_cast<int>(step.primitive));
                int amp = static_cast<int>(baseGain * step.scale);
                if (amp < 16) amp = 16;
                if (amp > 255) amp = 255;
                if (step.delayMs > 0) usleep(step.delayMs * 1000);
                if (ms > 0) {
                    pulse(ms, amp);
                    usleep(ms * 1000);
                }
            }
            if (callback) callback->onComplete();
        }).detach();
        return ScopedAStatus::ok();
    }

    ScopedAStatus getSupportedAlwaysOnEffects(std::vector<Effect>* _out) override {
        _out->clear();
        return ScopedAStatus::ok();
    }

    ScopedAStatus alwaysOnEnable(int32_t id, Effect effect, EffectStrength strength) override {
        (void)id;
        (void)effect;
        (void)strength;
        return ScopedAStatus::ok();
    }

    ScopedAStatus alwaysOnDisable(int32_t id) override {
        (void)id;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getResonantFrequency(float* _out) override {
        *_out = 1701.0f;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getQFactor(float* _out) override {
        *_out = 0.0f;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getFrequencyResolution(float* _out) override {
        *_out = 0.0f;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getFrequencyMinimum(float* _out) override {
        *_out = 0.0f;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getBandwidthAmplitudeMap(std::vector<float>* _out) override {
        _out->clear();
        return ScopedAStatus::ok();
    }

    ScopedAStatus getPwlePrimitiveDurationMax(int32_t* _out) override {
        *_out = 0;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getPwleCompositionSizeMax(int32_t* _out) override {
        *_out = 0;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getSupportedBraking(std::vector<Braking>* _out) override {
        _out->clear();
        return ScopedAStatus::ok();
    }

    ScopedAStatus composePwle(const std::vector<PrimitivePwle>& composite,
                              const std::shared_ptr<IVibratorCallback>& callback) override {
        (void)composite;
        pulse(g_cfg.clickMs, g_cfg.gain);
        if (callback) {
            std::thread([callback]() {
                usleep(g_cfg.clickMs * 1000);
                callback->onComplete();
            }).detach();
        }
        return ScopedAStatus::ok();
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && strcmp(argv[1], "--pulse") == 0) {
        loadConfig();
        pulse(atoi(argv[2]), g_cfg.gain);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--amp") == 0) {
        loadConfig();
        pulse(150, atoi(argv[2]));
        return 0;
    }

    loadConfig();

    if (g_cfg.vmax >= 0) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", g_cfg.vmax);
        int fd = -1;
        writeNode(fd, "vmax", buf);
        if (fd >= 0) close(fd);
    }
    if (g_cfg.mback >= 0) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", g_cfg.mback);
        int fd = -1;
        writeNode(fd, "set_mback", buf);
        if (fd >= 0) close(fd);
    }
    setGain(g_cfg.gain);

    using SetMaxFn = void (*)(uint32_t);
    using BoolFn = bool (*)();
    using AddServiceFn = binder_status_t (*)(AIBinder*, const char*);

    void* h = dlopen("libbinder_ndk.so", RTLD_NOW);
    if (h == nullptr) {
        LOGI("dlopen libbinder_ndk.so failed: %s", dlerror());
        return 1;
    }
    auto setMax = reinterpret_cast<SetMaxFn>(dlsym(h, "ABinderProcess_setThreadPoolMaxThreadCount"));
    auto startPool = reinterpret_cast<BoolFn>(dlsym(h, "ABinderProcess_startThreadPool"));
    auto joinPool = reinterpret_cast<BoolFn>(dlsym(h, "ABinderProcess_joinThreadPool"));
    auto addService = reinterpret_cast<AddServiceFn>(dlsym(h, "AServiceManager_addService"));
    if (setMax == nullptr || startPool == nullptr || joinPool == nullptr || addService == nullptr) {
        LOGI("dlsym platform symbols failed");
        return 1;
    }

    setMax(8);
    startPool();

    auto vib = ndk::SharedRefBase::make<Vib>();
    std::string instance = std::string(BnVibrator::descriptor) + "/default";
    binder_status_t status = addService(vib->asBinder().get(), instance.c_str());
    if (status != STATUS_OK) {
        LOGI("addService(%s) failed: %d", instance.c_str(), static_cast<int>(status));
        return 1;
    }
    LOGI("registered %s", instance.c_str());

    // The Qualcomm HAL restarts and can take the name over; keep re-asserting it.
    std::thread([addService, vib, instance]() {
        while (true) {
            usleep(1500 * 1000);
            binder_status_t st = addService(vib->asBinder().get(), instance.c_str());
            if (st == STATUS_OK) LOGI("re-registered %s", instance.c_str());
        }
    }).detach();

    joinPool();
    return 0;
}
