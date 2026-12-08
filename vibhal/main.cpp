// Avium vibhal: AIDL v2 vibrator HAL for Meizu 18s (aw8697) on AviumUI GSI
// Talks directly to /sys/class/timed_output/vibrator (duration/enable/gain).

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
using aidl::android::hardware::vibrator::IVibratorCallback;
using aidl::android::hardware::vibrator::PrimitivePwle;
using ndk::ScopedAStatus;

#define LOG_TAG "avium_vibhal"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace {

constexpr const char* kDir = "/sys/class/timed_output/vibrator";

std::mutex g_mtx;
std::atomic<int> g_amp{255};
std::atomic<bool> g_cancel{false};

void writeNode(const char* node, const char* value) {
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", kDir, node);
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        LOGI("open %s failed: %s", path, strerror(errno));
        return;
    }
    ssize_t n = write(fd, value, strlen(value));
    if (n < 0) LOGI("write %s=%s failed: %s", path, value, strerror(errno));
    close(fd);
}

// gain accepts decimal 0..255 (driver default 0x80 = 128)
void applyAmplitudeLocked() {
    int amp = g_amp.load(std::memory_order_relaxed);
    if (amp < 0) amp = 0;
    if (amp > 255) amp = 255;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", amp);
    writeNode("gain", buf);
}

void buzzBlocking(int durationMs) {
    if (durationMs <= 0) return;
    if (durationMs > 2000) durationMs = 2000;
    std::lock_guard<std::mutex> lk(g_mtx);
    g_cancel.store(false, std::memory_order_relaxed);
    char buf[16];
    applyAmplitudeLocked();
    snprintf(buf, sizeof(buf), "%d", durationMs);
    writeNode("duration", buf);
    writeNode("enable", "1");
    int slept = 0;
    while (slept < durationMs && !g_cancel.load(std::memory_order_relaxed)) {
        usleep(2000);
        slept += 2;
    }
    writeNode("enable", "0");
}

void stopVibration() {
    g_cancel.store(true, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(g_mtx);
    writeNode("enable", "0");
}

struct Profile {
    int ms;
    int repeat;
    int gapMs;
};

Profile profileFor(int effect) {
    switch (effect) {
        case 0: return {20, 1, 0};   // CLICK
        case 1: return {15, 2, 55};  // DOUBLE_CLICK
        case 2: return {10, 1, 0};   // TICK
        case 3: return {35, 1, 0};   // THUD
        case 4: return {8, 1, 0};    // POP
        case 5: return {45, 1, 0};   // HEAVY_CLICK
        case 6: return {6, 1, 0};    // TEXTURE_TICK
        default: return {20, 1, 0};
    }
}

int strengthScale(int strength) {
    switch (strength) {
        case 0: return 60;   // LIGHT
        case 1: return 80;   // MEDIUM
        case 2: return 100;  // STRONG
        default: return 100;
    }
}

void playProfile(int effect, int strength) {
    Profile p = profileFor(effect);
    int saved = g_amp.load(std::memory_order_relaxed);
    int scaled = saved * strengthScale(strength) / 100;
    if (scaled < 16) scaled = 16;
    g_amp.store(scaled, std::memory_order_relaxed);
    for (int i = 0; i < p.repeat; ++i) {
        if (g_cancel.load(std::memory_order_relaxed)) break;
        buzzBlocking(p.ms);
        if (i + 1 < p.repeat && p.gapMs > 0) usleep(p.gapMs * 1000);
    }
    g_amp.store(saved, std::memory_order_relaxed);
    g_cancel.store(false, std::memory_order_relaxed);
}

class Vib : public BnVibrator {
  public:
    ScopedAStatus getCapabilities(int32_t* _out) override {
        // no callback capability: perform() blocks until the effect finishes
        *_out = 0;
        return ScopedAStatus::ok();
    }

    ScopedAStatus off() override {
        stopVibration();
        return ScopedAStatus::ok();
    }

    ScopedAStatus on(int32_t timeoutMs,
                     const std::shared_ptr<IVibratorCallback>& callback) override {
        (void)callback;
        int ms = timeoutMs;
        std::thread([ms]() { buzzBlocking(ms); }).detach();
        return ScopedAStatus::ok();
    }

    ScopedAStatus perform(Effect effect, EffectStrength strength,
                          const std::shared_ptr<IVibratorCallback>& callback,
                          int32_t* _out) override {
        (void)callback;
        int e = static_cast<int>(effect);
        Profile p = profileFor(e);
        *_out = p.ms * p.repeat + p.gapMs * (p.repeat > 1 ? p.repeat - 1 : 0);
        playProfile(e, static_cast<int>(strength));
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
        g_amp.store(amp, std::memory_order_relaxed);
        return ScopedAStatus::ok();
    }

    ScopedAStatus setExternalControl(bool enabled) override {
        (void)enabled;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getCompositionDelayMax(int32_t* _out) override {
        *_out = 0;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getCompositionSizeMax(int32_t* _out) override {
        *_out = 0;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getSupportedPrimitives(std::vector<CompositePrimitive>* _out) override {
        _out->clear();
        return ScopedAStatus::ok();
    }

    ScopedAStatus getPrimitiveDuration(CompositePrimitive primitive, int32_t* _out) override {
        (void)primitive;
        *_out = 20;
        return ScopedAStatus::ok();
    }

    ScopedAStatus compose(const std::vector<CompositeEffect>& composite,
                          const std::shared_ptr<IVibratorCallback>& callback) override {
        (void)callback;
        int total = 0;
        for (const auto& step : composite) {
            (void)step;
            total += 20;
        }
        if (total <= 0) total = 20;
        buzzBlocking(total);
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
        (void)callback;
        buzzBlocking(20);
        return ScopedAStatus::ok();
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && strcmp(argv[1], "--pulse") == 0) {
        buzzBlocking(atoi(argv[2]));
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--amp") == 0) {
        g_amp.store(atoi(argv[2]), std::memory_order_relaxed);
        buzzBlocking(150);
        return 0;
    }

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
    joinPool();
    return 0;
}
