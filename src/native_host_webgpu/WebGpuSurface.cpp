#include "WebGpuSurface.h"

#include <SDL3/SDL.h>
#if defined(__APPLE__)
#include <SDL3/SDL_metal.h>
#endif

#include <cstdint>
#include <cstring>

namespace native_host {

WGPUSurface createSurface(WGPUInstance instance, void* sdlWindow, [[maybe_unused]] std::string& error) {
    SDL_Window* window = static_cast<SDL_Window*>(sdlWindow);
    WGPUSurfaceDescriptor d = WGPU_SURFACE_DESCRIPTOR_INIT;
#if defined(__EMSCRIPTEN__)
    (void)window;
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = WGPUStringView{"#canvas", WGPU_STRLEN};
    d.nextInChain = &canvas.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#elif defined(__APPLE__)
    SDL_MetalView view = SDL_Metal_CreateView(window);
    WGPUSurfaceSourceMetalLayer layer = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
    layer.layer = view ? SDL_Metal_GetLayer(view) : nullptr;
    if (!layer.layer) { error = std::string("no Metal layer: ") + SDL_GetError(); return nullptr; }
    d.nextInChain = &layer.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#elif defined(_WIN32)
    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    WGPUSurfaceSourceWindowsHWND hwnd = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    hwnd.hwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    hwnd.hinstance = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
    d.nextInChain = &hwnd.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#else
    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    if (std::strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
        WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
        wayland.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        wayland.surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        if (!wayland.display || !wayland.surface) { error = "no Wayland surface"; return nullptr; }
        d.nextInChain = &wayland.chain;
        return wgpuInstanceCreateSurface(instance, &d);
    }
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    xlib.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    xlib.window = std::uint64_t(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    if (!xlib.display || xlib.window == 0) { error = "no X11 window"; return nullptr; }
    d.nextInChain = &xlib.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#endif
}

}  // namespace native_host
