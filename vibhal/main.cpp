// Avium vibhal v6: AIDL v2 vibrator HAL for Meizu 18s (aw8697) on AviumUI GSI
// v5: first pulse written inline on the binder thread (no thread-spawn latency).
// v6: runtime knobs for the "tail": fast_complete (do not hold the framework
//     queue for the pulse duration) and dedupe_ms (drop duplicate ticks).
//     Also logs every perform() with a monotonic timestamp.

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
#include <time.h>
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
    int clickMs = 15;
    int doubleMs = 12;
    int doubleGapMs = 45;
    int tickMs = 6;
    int thudMs = 25;
    int popMs = 8;
    int heavyMs = 35;
    int textureMs = 5;
    int gain = 255;
    int vmax = -1;
    int mback = -1;
    int fastComplete = 0;
    int dedupeMs = 0;
    int logPerform = 1;
} g_cfg;

std::mutex g_ioMtx;
int g_fdEnable = -1;
int g_fdGain = -1;
int g_lastGain = -1;
std::atomic<int> g_lastEffect{-1};
std::atomic<long long> g_lastEffectMs{0};

long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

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
        else if (k == "fast_complete") g_cfg.fastComplete = val;
        else if (k == "dedupe_ms") g_cfg.dedupeMs = val;
        else if (k == "log_perform") g_cfg.logPerform = val;
        else LOGI("unknown config key %s", key);
    }
    fclose(f);
    LOGI("config: click=%d double=%d/%d tick=%d thud=%d pop=%d heavy=%d texture=%d gain=%d vmax=%d mback=%d fast_complete=%d dedupe_ms=%d log=%d",
         g_cfg.clickMs, g_cfg.doubleMs, g_cfg.doubleGapMs, g_cfg.tickMs, g_cfg.thudMs, g_cfg.popMs,
         g_cfg.heavyMs, g_cfg.textureMs, g_cfg.gain, g_cfg.vmax, g_cfg.mback,
         g_cfg.fastComplete, g_cfg.dedupeMs, g_cfg.logPerform);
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

int primitiveMs(int primitive) {
    switch (primitive) {
        case 0: return 0;
        case 1: return 8;
        case 2: return 14;
        case 3: return 24;
        case 4: return 50;
        case 5: return 80;
        case 6: return 30;
        case 7: return 5;
        case 8: return 8;
        default: return 8;
    }
}

bool shouldDrop(int effect, long long t0) {
    if (g_cfg.dedupeMs <= 0) return false;
    int prevEffect = g_lastEffect.load();
    long long prev = g_lastEffectMs.load();
    return prevEffect == effect && t0 - prev < g_cfg.dedupeMs;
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
        long long t0 = nowMs();
        if (g_cfg.logPerform) LOGI("on ms=%d t=%lld", timeoutMs, t0);
        pulse(timeoutMs, g_cfg.gain);
        if (callback) {
            if (g_cfg.fastComplete) {
                callback->onComplete();
            } else {
                std::thread([timeoutMs, callback]() {
                    usleep(timeoutMs * 1000);
                    callback->onComplete();
                }).detach();
            }
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus perform(Effect effect, EffectStrength strength,
                          const std::shared_ptr<IVibratorCallback>& callback,
                          int32_t* _out) override {
        int e = static_cast<int>(effect);
        long long t0 = nowMs();
        Profile p = profileFor(e);
        int total = p.ms * p.repeat + (p.repeat > 1 ? p.gapMs * (p.repeat - 1) : 0);
        *_out = total;
        if (g_cfg.logPerform) {
            LOGI("perform effect=%d strength=%d ms=%d t=%lld", e,
                 static_cast<int>(strength), total, t0);
        }
        if (shouldDrop(e, t0)) {
            if (callback) callback->onComplete();
            return ScopedAStatus::ok();
        }
        g_lastEffect = e;
        g_lastEffectMs = t0;
        int amp = g_cfg.gain * strengthScale(static_cast<int>(strength)) / 100;
        if (amp < 16) amp = 16;
        pulse(p.ms, amp);
        if (p.repeat <= 1) {
            if (callback) {
                if (g_cfg.fastComplete) {
                    callback->onComplete();
                } else {
                    std::thread([total, callback]() {
                        usleep(total * 1000);
                        callback->onComplete();
                    }).detach();
                }
            }
            return ScopedAStatus::ok();
        }
        Profile rest = p;
        std::thread([rest, amp, callback]() {
            usleep(rest.ms * 1000);
            for (int i = 1; i < rest.repeat; ++i) {
                if (rest.gapMs > 0) usleep(rest.gapMs * 1000);
                pulse(rest.ms, amp);
                usleep(rest.ms * 1000);
            }
            if (callback) callback->onComplete();
        }).detach();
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
        long long t0 = nowMs();
        if (g_cfg.logPerform) LOGI("compose steps=%zu t=%lld", steps.size(), t0);
        if (steps.empty()) {
            pulse(g_cfg.clickMs, baseGain);
            return ScopedAStatus::ok();
        }
        int firstMs = primitiveMs(static_cast<int>(steps.front().primitive));
        int firstAmp = static_cast<int>(baseGain * steps.front().scale);
        if (firstMs > 0) {
            if (firstAmp < 16) firstAmp = 16;
            if (firstAmp > 255) firstAmp = 255;
            pulse(firstMs, firstAmp);
        }
        std::thread([steps, baseGain, callback, firstMs]() {
            if (firstMs > 0) usleep(firstMs * 1000);
            for (size_t i = 1; i < steps.size(); ++i) {
                const auto& step = steps[i];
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

    std::thread([addService, vib, instance]() {
        while (true) {
            usleep(2000 * 1000);
            binder_status_t st = addService(vib->asBinder().get(), instance.c_str());
            if (st == STATUS_OK) LOGI("re-registered %s", instance.c_str());
        }
    }).detach();

    joinPool();
    return 0;
}
