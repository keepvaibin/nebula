#pragma once

#include <stdexcept>

namespace galaxy::render::gpu {

// A video memory allocation the device refused for want of memory (E_OUTOFMEMORY; VK_ERROR_OUT_OF_DEVICE_MEMORY or
// VK_ERROR_OUT_OF_HOST_MEMORY). A caller that can do with less catches it and makes a smaller one or goes without (the
// texture store leaves top levels out, TextureStore::make_own); uncaught, its text starts "out of memory", which the crash
// report names as such (crash_report.cpp out_of_memory).
class OutOfVideoMemory : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

}  // namespace galaxy::render::gpu
