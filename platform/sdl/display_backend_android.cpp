// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// svc.display's second screens on Android: the activity's presentations (platform/android, Displays.kt) under the
// display manager (display_outputs.h). The game's and the render thread's requests go to the activity from SDL's thread,
// the one thread of the game's that may call Java; nothing waits for them.

#include "galaxy/render/display_outputs.h"

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_system.h>

#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace galaxy::display {
namespace {

// How long the activity's thread waits for the renderer to let go of a surface Android takes back.
constexpr std::uint32_t kReleaseMs = 1000u;

class AndroidBackend final : public Backend {
public:
    std::vector<NebulaOutputScreen> screens(bool watch) override {
        const std::lock_guard<std::mutex> lock(lock_);
        watch_ = watch_ || watch;
        return screens_;
    }

    [[nodiscard]] bool has_windows() const noexcept override { return false; }

    void open(std::uint32_t output, std::uint64_t serial, const NebulaOutputDesc&, const NebulaOutputScreen& screen) override {
        {
            const std::lock_guard<std::mutex> lock(lock_);
            outputs_[output] = {serial, screen.id, nullptr};
        }
        call(ActivityCall{"displayOpen", "(IJJ)V", output, serial, screen.id});
    }

    // A second screen has neither title nor size of the mod's.
    void change(std::uint32_t, std::uint64_t, const NebulaOutputDesc&) override {}

    void destroy(std::uint32_t output, std::uint64_t serial) override {
        {
            const std::lock_guard<std::mutex> lock(lock_);
            if (outputs_[output].serial == serial) {
                drop(outputs_[output]);
            }
        }
        call(ActivityCall{"displayClose", "(IJ)V", output, serial, 0u});
    }

    // ---- The activity's thread ----
    void screens_are(std::vector<NebulaOutputScreen> now) {
        std::array<Output, kOutputs> open{};
        bool watch = false;
        {
            const std::lock_guard<std::mutex> lock(lock_);
            screens_ = now;
            open = outputs_;
            watch = watch_;
        }
        if (watch) {
            outputs().screens_changed(now);
        }
        for (std::uint32_t i = 0; i < kOutputs; ++i) {
            for (const NebulaOutputScreen& screen : now) {
                if (open[i].serial != 0u && screen.id == open[i].screen) {
                    outputs().moved(i, open[i].serial, screen);
                }
            }
        }
    }

    void surface(std::uint32_t output, std::uint64_t serial, ANativeWindow* window, std::uint64_t key) {
        NebulaOutputScreen on{};
        {
            const std::lock_guard<std::mutex> lock(lock_);
            Output& o = outputs_[output];
            const auto found = std::find_if(screens_.begin(), screens_.end(),
                                            [key](const NebulaOutputScreen& s) { return s.id == key; });
            if (o.serial != serial || found == screens_.end()) {
                ANativeWindow_release(window);
                return;
            }
            drop(o);
            o.window = window;
            on = *found;
        }
        const std::int32_t width = ANativeWindow_getWidth(window);
        const std::int32_t height = ANativeWindow_getHeight(window);
        outputs().surface_ready(output, serial,
                                Surface{window, static_cast<std::uint32_t>(std::max(width, 0)),
                                        static_cast<std::uint32_t>(std::max(height, 0))},
                                on);
    }

    void surface_gone(std::uint32_t output, std::uint64_t serial) {
        outputs().surface_lost(output, serial, kReleaseMs);
        const std::lock_guard<std::mutex> lock(lock_);
        if (outputs_[output].serial == serial) {
            drop(outputs_[output]);
        }
    }

private:
    struct Output {
        std::uint64_t serial = 0u;
        std::uint64_t screen = 0u;
        ANativeWindow* window = nullptr;  // this backend's reference; a Vulkan surface holds its own
    };
    struct ActivityCall {  // build_apk.ps1 checks each name against the built app
        const char* method;
        const char* signature;
        std::uint32_t output;
        std::uint64_t serial;
        std::uint64_t screen;
    };

    static void drop(Output& o) noexcept {
        if (o.window != nullptr) {
            ANativeWindow_release(o.window);
            o.window = nullptr;
        }
    }

    static void call(const ActivityCall& request) {
        auto owned = std::make_unique<ActivityCall>(request);
        const auto run = [](void* data) {
            const std::unique_ptr<ActivityCall> what(static_cast<ActivityCall*>(data));
            auto* const env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
            auto* const activity = static_cast<jobject>(SDL_GetAndroidActivity());
            if (env == nullptr || activity == nullptr) {
                return;
            }
            jclass type = env->GetObjectClass(activity);
            const jmethodID id = env->GetMethodID(type, what->method, what->signature);
            if (id == nullptr) {
                std::fprintf(stderr, "[android] the activity has no method %s%s: the call is lost\n", what->method,
                             what->signature);
            } else if (what->screen != 0u) {
                env->CallVoidMethod(activity, id, static_cast<jint>(what->output), static_cast<jlong>(what->serial),
                                    static_cast<jlong>(what->screen));
            } else {
                env->CallVoidMethod(activity, id, static_cast<jint>(what->output), static_cast<jlong>(what->serial));
            }
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
            }
            env->DeleteLocalRef(type);
            env->DeleteLocalRef(activity);
        };
        if (SDL_RunOnMainThread(run, owned.get(), false)) {
            (void)owned.release();
        }
    }

    std::mutex lock_;
    std::vector<NebulaOutputScreen> screens_;
    std::array<Output, kOutputs> outputs_{};
    bool watch_ = false;
};

AndroidBackend& android_backend() {
    static AndroidBackend backend;
    return backend;
}

}  // namespace

Backend* system_backend() {
    return &android_backend();
}

}  // namespace galaxy::display

extern "C" JNIEXPORT void JNICALL Java_dev_nebula_galaxy_DisplayNative_nativeScreens(JNIEnv* env, jclass, jlongArray keys,
                                                                                  jintArray whole, jfloatArray real,
                                                                                  jobjectArray names) {
    const jsize count = env->GetArrayLength(keys);
    std::vector<NebulaOutputScreen> now(static_cast<std::size_t>(count));
    for (jsize i = 0; i < count; ++i) {
        jlong key = 0;
        std::array<jint, 5> w{};
        std::array<jfloat, 6> r{};
        env->GetLongArrayRegion(keys, i, 1, &key);
        env->GetIntArrayRegion(whole, i * 5, 5, w.data());
        env->GetFloatArrayRegion(real, i * 6, 6, r.data());
        NebulaOutputScreen& screen = now[static_cast<std::size_t>(i)];
        screen.id = static_cast<std::uint64_t>(key);
        screen.width = static_cast<std::uint32_t>(std::max(w[0], 0));
        screen.height = static_cast<std::uint32_t>(std::max(w[1], 0));
        screen.orientation = static_cast<std::uint32_t>(w[2]);
        screen.primary = static_cast<std::uint32_t>(w[3]);
        screen.touch = static_cast<std::uint32_t>(w[4]);
        screen.hz = r[0];
        screen.dpi_scale = r[1];
        std::copy(r.begin() + 2, r.end(), std::begin(screen.safe));
        auto* const name = static_cast<jstring>(env->GetObjectArrayElement(names, i));
        if (name != nullptr) {
            if (const char* const text = env->GetStringUTFChars(name, nullptr); text != nullptr) {
                std::snprintf(screen.name, sizeof(screen.name), "%s", text);
                env->ReleaseStringUTFChars(name, text);
            }
            env->DeleteLocalRef(name);
        }
    }
    galaxy::display::android_backend().screens_are(std::move(now));
}

extern "C" JNIEXPORT void JNICALL Java_dev_nebula_galaxy_DisplayNative_nativeSurface(JNIEnv* env, jclass, jint output,
                                                                                  jlong serial, jobject surface, jlong key) {
    if (ANativeWindow* const window = ANativeWindow_fromSurface(env, surface); window != nullptr) {
        galaxy::display::android_backend().surface(static_cast<std::uint32_t>(output), static_cast<std::uint64_t>(serial),
                                                   window, static_cast<std::uint64_t>(key));
    }
}

extern "C" JNIEXPORT void JNICALL Java_dev_nebula_galaxy_DisplayNative_nativeSurfaceLost(JNIEnv*, jclass, jint output,
                                                                                      jlong serial) {
    galaxy::display::android_backend().surface_gone(static_cast<std::uint32_t>(output), static_cast<std::uint64_t>(serial));
}

extern "C" JNIEXPORT void JNICALL Java_dev_nebula_galaxy_DisplayNative_nativeResized(JNIEnv*, jclass, jint output, jlong serial,
                                                                                  jint width, jint height) {
    galaxy::display::outputs().resized(static_cast<std::uint32_t>(output), static_cast<std::uint64_t>(serial),
                                       static_cast<std::uint32_t>(std::max(width, 0)),
                                       static_cast<std::uint32_t>(std::max(height, 0)));
}

extern "C" JNIEXPORT void JNICALL Java_dev_nebula_galaxy_DisplayNative_nativeFailed(JNIEnv*, jclass, jint output, jlong serial) {
    galaxy::display::outputs().failed(static_cast<std::uint32_t>(output), static_cast<std::uint64_t>(serial));
}

extern "C" JNIEXPORT void JNICALL Java_dev_nebula_galaxy_DisplayNative_nativePointer(
    JNIEnv*, jclass, jint output, jlong serial, jint kind, jint finger, jfloat x, jfloat y, jfloat pressure, jint buttons,
    jint flags, jint value, jfloat wheel_x, jfloat wheel_y) {
    NebulaOutputEvent event{};
    event.kind = static_cast<std::uint32_t>(kind);
    event.finger = static_cast<std::uint32_t>(finger);
    event.x = x;
    event.y = y;
    event.pressure = pressure;
    event.buttons = static_cast<std::uint32_t>(buttons);
    event.flags = static_cast<std::uint32_t>(flags);
    event.value = static_cast<std::uint64_t>(value);
    event.wheel_x = wheel_x;
    event.wheel_y = wheel_y;
    galaxy::display::outputs().pointer(static_cast<std::uint32_t>(output), static_cast<std::uint64_t>(serial), event);
}
