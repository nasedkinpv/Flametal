#pragma once
// A WebGPU surface for an SDL3 window (WebGpuSurface.cpp): Wayland or X11 on Linux, a HWND on
// Windows, a CAMetalLayer on macOS, the canvas in a browser.
#include <webgpu/webgpu.h>

#include <string>

namespace native_host {

WGPUSurface createSurface(WGPUInstance instance, void* sdlWindow, std::string& error);

}  // namespace native_host
