// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// connectivity.h: the system's own word on whether there is a way to the internet.
#include "galaxy/connectivity.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <Network/Network.h>
#include <dispatch/dispatch.h>

#include <atomic>
#elif defined(__ANDROID__)
#include <SDL3/SDL_system.h>
#include <jni.h>
#else
#include <fstream>
#include <iterator>
#include <string>
#endif

namespace galaxy {

#if defined(_WIN32)

bool system_online() noexcept {
    // GetNetworkConnectivityHint came with Windows 10 version 2004: an older system does not say.
    using Hint = NETIO_STATUS(NETIOAPI_API_*)(NL_NETWORK_CONNECTIVITY_HINT*);
    static const Hint hint = [] {
        const HMODULE library = LoadLibraryExW(L"iphlpapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return library != nullptr ? reinterpret_cast<Hint>(reinterpret_cast<void*>(GetProcAddress(library, "GetNetworkConnectivityHint"))) : nullptr;
    }();
    NL_NETWORK_CONNECTIVITY_HINT now{};
    if (hint == nullptr || hint(&now) != NO_ERROR) return true;
    return now.ConnectivityLevel != NetworkConnectivityLevelHintNone && now.ConnectivityLevel != NetworkConnectivityLevelHintLocalAccess;
}

#elif defined(__APPLE__)

bool system_online() noexcept {
    // One monitor for the program's life: the system tells it each change on a queue of its own.
    static std::atomic<bool> online{true};
    static const dispatch_semaphore_t answered = [] {
        const dispatch_semaphore_t first = dispatch_semaphore_create(0);
        const nw_path_monitor_t monitor = nw_path_monitor_create();
        if (monitor == nullptr) {
            dispatch_semaphore_signal(first);
            return first;
        }
        nw_path_monitor_set_queue(monitor, dispatch_queue_create("nebula.connectivity", DISPATCH_QUEUE_SERIAL));
        nw_path_monitor_set_update_handler(monitor, ^(nw_path_t path) {
          online.store(nw_path_get_status(path) != nw_path_status_unsatisfied, std::memory_order_relaxed);
          dispatch_semaphore_signal(first);
        });
        nw_path_monitor_start(monitor);
        return first;
    }();
    // The first call waits for the first answer; every later one finds it given.
    static const bool waited = dispatch_semaphore_wait(answered, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)) == 0;
    (void)waited;
    return online.load(std::memory_order_relaxed);
}

#elif defined(__ANDROID__)

bool system_online() noexcept {
    auto* const env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (env == nullptr || env->PushLocalFrame(16) != 0) return true;
    // Each step is checked: an answer the system does not give, or a refusal, is unknown.
    const auto refused = [env] {
        if (!env->ExceptionCheck()) return false;
        env->ExceptionClear();
        return true;
    };
    const auto method = [&](jobject object, const char* name, const char* signature) -> jmethodID {
        jclass type = object != nullptr ? env->GetObjectClass(object) : nullptr;
        const jmethodID id = type != nullptr ? env->GetMethodID(type, name, signature) : nullptr;
        return refused() ? nullptr : id;
    };
    const bool online = [&] {
        auto* const activity = static_cast<jobject>(SDL_GetAndroidActivity());
        const jmethodID service = method(activity, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
        jstring name = service != nullptr ? env->NewStringUTF("connectivity") : nullptr;
        if (refused() || name == nullptr) return true;
        jobject manager = env->CallObjectMethod(activity, service, name);
        if (refused() || manager == nullptr) return true;
        const jmethodID active = method(manager, "getActiveNetwork", "()Landroid/net/Network;");
        const jmethodID describe = method(manager, "getNetworkCapabilities", "(Landroid/net/Network;)Landroid/net/NetworkCapabilities;");
        if (active == nullptr || describe == nullptr) return true;
        jobject network = env->CallObjectMethod(manager, active);
        if (refused()) return true;
        if (network == nullptr) return false;
        jobject capabilities = env->CallObjectMethod(manager, describe, network);
        if (refused()) return true;
        if (capabilities == nullptr) return false;
        const jmethodID has = method(capabilities, "hasCapability", "(I)Z");
        if (has == nullptr) return true;
        constexpr jint kValidated = 16;  // NetworkCapabilities.NET_CAPABILITY_VALIDATED
        const bool validated = env->CallBooleanMethod(capabilities, has, kValidated) == JNI_TRUE;
        return refused() || validated;
    }();
    env->PopLocalFrame(nullptr);
    return online;
}

#else

bool system_online() noexcept {
    try {
        bool read = false;
        const struct {
            const char* file;
            bool six;
        } tables[] = {{"/proc/net/route", false}, {"/proc/net/ipv6_route", true}};
        for (const auto& table : tables) {
            std::ifstream in(table.file, std::ios::binary);
            if (!in) continue;
            const std::string text{std::istreambuf_iterator<char>(in), {}};
            read = read || !table.six;  // a system without IPv6 has no second table
            if (connectivity::has_default_route(text, table.six)) return true;
        }
        return !read;
    } catch (...) {
        return true;
    }
}

#endif

}  // namespace galaxy
