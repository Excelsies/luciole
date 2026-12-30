// Runs two real windows and a subsurface against a small compositor in this process, with Mesa's software driver, so
// that frames take the path they take in the application: EGL window surfaces, buffer ages, damage and frame callbacks.
// The compositor keeps, of every buffer, only the pixels the client said it damaged. The same steps run once drawing
// only what changed and once drawing every frame whole; what the compositor shows after each step must be equal.

#include "fractional-scale-v1-server-protocol.h"
#include "render/core/texture_manager.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "render/scene/text_node.h"
#include "test_check.h"
#include "viewporter-server-protocol.h"
#include "wayland/subsurface.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"
#include "xdg-shell-server-protocol.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <print>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <thread>
#include <utility>
#include <vector>
#include <wayland-client.h>
#include <wayland-egl.h>
#include <wayland-server.h>

namespace {
  using namespace std::chrono_literals;

  // Makes the next swap fail without presenting anything.
  bool g_failNextSwap = false;
  int g_failedSwaps = 0;
  // Applies each new size of a window only after the frame that follows it, as a driver does that is one frame late.
  bool g_lateSizes = false;
  std::function<void()> g_lateSize;
  // What the driver tells of the graphics context.
  GLenum g_resetStatus = GL_NO_ERROR;
  // Makes every buffer appear to be of another size than the one asked for.
  bool g_wrongSizes = false;

  bool takeSwapFailure() {
    if (!std::exchange(g_failNextSwap, false)) {
      return false;
    }
    ++g_failedSwaps;
    return true;
  }

  template <typename F> F nextSymbol(const char* name) { return reinterpret_cast<F>(dlsym(RTLD_NEXT, name)); }

  void applyLateSize() {
    if (const auto apply = std::exchange(g_lateSize, nullptr)) {
      apply();
    }
  }

  using SwapWithDamage = EGLBoolean (*)(EGLDisplay, EGLSurface, const EGLint*, EGLint);
  SwapWithDamage g_swapWithDamage = nullptr;
  int g_partSwaps = 0;

  EGLBoolean swapWithDamage(EGLDisplay display, EGLSurface surface, const EGLint* rects, EGLint count) {
    if (takeSwapFailure()) {
      return EGL_FALSE;
    }
    ++g_partSwaps;
    const auto swapped = g_swapWithDamage(display, surface, rects, count);
    applyLateSize();
    return swapped;
  }

  GLenum GL_APIENTRY resetStatus() { return g_resetStatus; }
} // namespace

// These take the place of libEGL's for the whole program.
extern "C" EGLBoolean eglQuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint* value) {
  static const auto real = nextSymbol<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, EGLint*)>("eglQuerySurface");
  const auto answer = real(dpy, surface, attribute, value);
  if (g_wrongSizes && attribute == EGL_WIDTH) {
    ++*value;
  }
  return answer;
}

extern "C" EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
  static const auto real = nextSymbol<EGLBoolean (*)(EGLDisplay, EGLSurface)>("eglSwapBuffers");
  if (takeSwapFailure()) {
    return EGL_FALSE;
  }
  const auto swapped = real(dpy, surface);
  applyLateSize();
  return swapped;
}

extern "C" void wl_egl_window_resize(wl_egl_window* egl_window, int width, int height, int dx, int dy) {
  static const auto real = nextSymbol<void (*)(wl_egl_window*, int, int, int, int)>("wl_egl_window_resize");
  if (g_lateSizes) {
    g_lateSize = [=] { real(egl_window, width, height, dx, dy); };
  } else {
    real(egl_window, width, height, dx, dy);
  }
}

extern "C" __eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* procname) {
  static const auto real = nextSymbol<__eglMustCastToProperFunctionPointerType (*)(const char*)>("eglGetProcAddress");
  const auto found = real(procname);
  if (std::string_view(procname).starts_with("glGetGraphicsResetStatus")) {
    return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(resetStatus);
  }
  if (found != nullptr && std::string_view(procname).starts_with("eglSwapBuffersWithDamage")) {
    g_swapWithDamage = reinterpret_cast<SwapWithDamage>(found);
    return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(swapWithDamage);
  }
  return found;
}

namespace {
  struct Size {
    int width = 0;
    int height = 0;
    bool operator==(const Size&) const = default;
  };

  // The part of a buffer that is shown, from its top left; no size for all of it.
  struct Crop {
    double width = -1.0;
    double height = -1.0;
    bool operator==(const Crop&) const = default;
  };

  // What the compositor shows of one surface.
  struct Shown {
    Size buffer;
    Size logical;
    Crop crop;
    std::vector<std::uint32_t> pixels;
  };

  // Runs in a thread of its own, as EGL waits for its answers; every access from the test holds its lock.
  class Compositor {
  public:
    struct Window {
      Compositor* compositor = nullptr;
      wl_resource* surface = nullptr;
      wl_resource* xdgSurface = nullptr;
      wl_resource* toplevel = nullptr;
      wl_resource* fractionalScale = nullptr;

      wl_resource* pendingBuffer = nullptr;
      bool attached = false;
      std::vector<std::array<std::int64_t, 4>> pendingDamage;
      std::vector<wl_resource*> pendingCallbacks;
      Size pendingDestination;
      std::optional<Crop> pendingCrop;

      std::vector<wl_resource*> callbacks;
      std::vector<wl_resource*> held; // buffers not given back yet
      Shown shown;
      bool configured = false;
      // A hidden window gets no frame callbacks.
      bool hidden = false;
      int commits = 0;
      int presents = 0;
      std::vector<Size> presentedSizes; // since the last configure event
      std::int64_t lastDamage = 0;
    };

    Compositor() {
      TEST_CHECK(m_display != nullptr);
      wl_display_init_shm(m_display);
      global<&wl_compositor_interface>(4, bindCompositor);
      global<&wl_subcompositor_interface>(1, bindSubcompositor);
      global<&xdg_wm_base_interface>(5, bindWmBase);
      global<&wp_viewporter_interface>(1, bindViewporter);
      global<&wp_fractional_scale_manager_v1_interface>(1, bindFractionalScale);
      std::array<int, 2> sockets{};
      TEST_CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets.data()) == 0);
      TEST_CHECK(wl_client_create(m_display, sockets[0]) != nullptr);
      TEST_CHECK(setenv("WAYLAND_SOCKET", std::to_string(sockets[1]).c_str(), 1) == 0);
      m_thread = std::thread([this] { run(); });
    }
    ~Compositor() {
      m_stop = true;
      m_thread.join();
      wl_display_destroy_clients(m_display);
      wl_display_destroy(m_display);
    }
    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;

    // Calls `use` with the window of a surface id. Nothing else happens in the compositor meanwhile.
    template <typename F> auto with(std::uint32_t id, const F& use) {
      const std::scoped_lock lock(m_mutex);
      const auto found = std::ranges::find_if(m_windows, [id](const auto& window) {
        return wl_resource_get_id(window->surface) == id;
      });
      TEST_CHECK(found != m_windows.end());
      return use(**found);
    }
    // True when no visible surface waits for a frame callback.
    bool idle() {
      const std::scoped_lock lock(m_mutex);
      return std::ranges::all_of(m_windows, [](const auto& window) {
        return window->hidden || window->callbacks.empty();
      });
    }
    // How many shown buffers the compositor keeps before it gives one back.
    void keepBuffers(std::size_t count) {
      const std::scoped_lock lock(m_mutex);
      m_keep = count;
    }

    static void configure(Window& window, Size size, std::initializer_list<std::uint32_t> states) {
      window.presentedSizes.clear();
      wl_array values;
      wl_array_init(&values);
      for (const auto state : states) {
        *static_cast<std::uint32_t*>(wl_array_add(&values, sizeof state)) = state;
      }
      xdg_toplevel_send_configure(window.toplevel, size.width, size.height, &values);
      wl_array_release(&values);
      xdg_surface_send_configure(window.xdgSurface, wl_display_next_serial(window.compositor->m_display));
    }

  private:
    template <const wl_interface* Interface> void global(int version, wl_global_bind_func_t bind) {
      TEST_CHECK(wl_global_create(m_display, Interface, version, this, bind) != nullptr);
    }

    void run() {
      auto* loop = wl_display_get_event_loop(m_display);
      while (!m_stop) {
        {
          const std::scoped_lock lock(m_mutex);
          wl_event_loop_dispatch(loop, 0);
          for (const auto& window : m_windows) {
            if (!window->hidden) {
              for (auto* callback : std::exchange(window->callbacks, {})) {
                wl_callback_send_done(callback, ++m_time);
                wl_resource_destroy(callback);
              }
            }
          }
          wl_display_flush_clients(m_display);
        }
        pollfd fd{.fd = wl_event_loop_get_fd(loop), .events = POLLIN, .revents = 0};
        poll(&fd, 1, 1);
      }
    }

    static Window& windowOf(wl_resource* resource) {
      return *static_cast<Window*>(wl_resource_get_user_data(resource));
    }
    static void destroyResource(wl_client* /*client*/, wl_resource* resource) { wl_resource_destroy(resource); }
    static wl_resource* bound(
        wl_client* client, void* data, const wl_interface* interface, std::uint32_t version, std::uint32_t id,
        const void* implementation
    ) {
      auto* resource = wl_resource_create(client, interface, static_cast<int>(version), id);
      wl_resource_set_implementation(resource, implementation, data, nullptr);
      return resource;
    }

    static void bindCompositor(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) {
      static const struct wl_region_interface region{
          .destroy = destroyResource,
          .add = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {},
          .subtract = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {},
      };
      // Assigned one by one, as the number of requests depends on the installed version of the library.
      static const struct wl_compositor_interface compositor = [] {
        struct wl_compositor_interface calls{};
        calls.create_surface = createSurface;
        calls.create_region = [](wl_client* c, wl_resource* resource, std::uint32_t newId) {
          bound(c, nullptr, &wl_region_interface, resourceVersion(resource), newId, &region);
        };
        return calls;
      }();
      bound(client, data, &wl_compositor_interface, version, id, &compositor);
    }
    static std::uint32_t resourceVersion(wl_resource* resource) {
      return static_cast<std::uint32_t>(wl_resource_get_version(resource));
    }

    static void createSurface(wl_client* client, wl_resource* resource, std::uint32_t id) {
      // Assigned one by one, as the number of requests depends on the installed version of the library.
      static const struct wl_surface_interface surface = [] {
        struct wl_surface_interface calls{};
        calls.destroy = destroyResource;
        calls.attach = [](wl_client*, wl_resource* r, wl_resource* buffer, std::int32_t, std::int32_t) {
          windowOf(r).pendingBuffer = buffer;
          windowOf(r).attached = true;
        };
        calls.damage = [](wl_client*, wl_resource* r, std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h) {
          // In surface coordinates: only whole-surface damage comes this way.
          TEST_CHECK(x <= 0 && y <= 0 && w >= 1 << 20 && h >= 1 << 20);
          windowOf(r).pendingDamage.push_back({x, y, w, h});
        };
        calls.frame = [](wl_client* c, wl_resource* r, std::uint32_t callback) {
          windowOf(r).pendingCallbacks.push_back(wl_resource_create(c, &wl_callback_interface, 1, callback));
        };
        calls.set_opaque_region = [](wl_client*, wl_resource*, wl_resource*) {};
        calls.set_input_region = [](wl_client*, wl_resource*, wl_resource*) {};
        calls.commit = [](wl_client*, wl_resource* r) { windowOf(r).compositor->commit(windowOf(r)); };
        calls.set_buffer_transform = [](wl_client*, wl_resource*, std::int32_t) {};
        calls.set_buffer_scale = [](wl_client*, wl_resource*, std::int32_t) {};
        calls.damage_buffer = [](wl_client*, wl_resource* r, std::int32_t x, std::int32_t y, std::int32_t w,
                                 std::int32_t h) { windowOf(r).pendingDamage.push_back({x, y, w, h}); };
        return calls;
      }();
      auto& self = *static_cast<Compositor*>(wl_resource_get_user_data(resource));
      auto& window = *self.m_windows.emplace_back(std::make_unique<Window>());
      window.compositor = &self;
      window.surface = wl_resource_create(client, &wl_surface_interface, wl_resource_get_version(resource), id);
      wl_resource_set_implementation(window.surface, &surface, &window, [](wl_resource* r) {
        auto& windows = windowOf(r).compositor->m_windows;
        std::erase_if(windows, [r](const auto& each) { return each->surface == r; });
      });
    }

    void commit(Window& window) {
      ++window.commits;
      std::ranges::move(std::exchange(window.pendingCallbacks, {}), std::back_inserter(window.callbacks));
      if (window.pendingDestination != Size{}) {
        window.shown.logical = window.pendingDestination;
      }
      if (std::exchange(window.attached, false) && window.pendingBuffer != nullptr) {
        present(window, std::exchange(window.pendingBuffer, nullptr));
      } else if (window.toplevel != nullptr && !std::exchange(window.configured, true)) {
        configure(window, {}, {});
      }
      window.pendingDamage.clear();
      // Any commit applies the crop, to the buffer it brings or to the one from before. One that reaches past the
      // buffer is a protocol error that ends the client.
      window.shown.crop = std::exchange(window.pendingCrop, std::nullopt).value_or(window.shown.crop);
      if (window.shown.buffer != Size{}) {
        TEST_CHECK(window.shown.crop.width <= window.shown.buffer.width);
        TEST_CHECK(window.shown.crop.height <= window.shown.buffer.height);
      }
    }

    void present(Window& window, wl_resource* resource) {
      auto* buffer = wl_shm_buffer_get(resource);
      TEST_CHECK(buffer != nullptr);
      const Size size{wl_shm_buffer_get_width(buffer), wl_shm_buffer_get_height(buffer)};
      const auto width = static_cast<std::size_t>(size.width);
      if (window.shown.buffer != size) {
        window.shown.buffer = size;
        // No frame draws this color, so pixels a frame of a new size leaves out are noticed.
        window.shown.pixels.assign(width * static_cast<std::size_t>(size.height), 0xFFFF00FF);
      }
      wl_shm_buffer_begin_access(buffer);
      const auto* data = static_cast<const std::byte*>(wl_shm_buffer_get_data(buffer));
      const auto stride = static_cast<std::size_t>(wl_shm_buffer_get_stride(buffer));
      window.lastDamage = 0;
      for (const auto& [x, y, w, h] : window.pendingDamage) {
        const auto left = std::clamp<std::int64_t>(x, 0, size.width);
        const auto top = std::clamp<std::int64_t>(y, 0, size.height);
        const auto right = std::clamp<std::int64_t>(x + w, left, size.width);
        const auto bottom = std::clamp<std::int64_t>(y + h, top, size.height);
        window.lastDamage += (right - left) * (bottom - top);
        for (auto row = static_cast<std::size_t>(top); row < static_cast<std::size_t>(bottom); ++row) {
          std::memcpy(
              window.shown.pixels.data() + row * width + left, data + row * stride + static_cast<std::size_t>(left) * 4,
              static_cast<std::size_t>(right - left) * 4
          );
        }
      }
      wl_shm_buffer_end_access(buffer);
      window.held.push_back(resource);
      while (window.held.size() > m_keep) {
        wl_buffer_send_release(window.held.front());
        window.held.erase(window.held.begin());
      }
      ++window.presents;
      window.presentedSizes.push_back(size);
    }

    static void bindSubcompositor(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) {
      static const struct wl_subsurface_interface subsurface{
          .destroy = destroyResource,
          .set_position = [](wl_client*, wl_resource*, std::int32_t, std::int32_t) {},
          .place_above = [](wl_client*, wl_resource*, wl_resource*) {},
          .place_below = [](wl_client*, wl_resource*, wl_resource*) {},
          .set_sync = [](wl_client*, wl_resource*) {},
          .set_desync = [](wl_client*, wl_resource*) {},
      };
      static const struct wl_subcompositor_interface subcompositor{
          .destroy = destroyResource,
          .get_subsurface = [](wl_client* c, wl_resource*, std::uint32_t newId, wl_resource*, wl_resource*) {
            bound(c, nullptr, &wl_subsurface_interface, 1, newId, &subsurface);
          },
      };
      bound(client, data, &wl_subcompositor_interface, version, id, &subcompositor);
    }

    static void bindWmBase(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) {
      static const struct xdg_toplevel_interface toplevel{
          .destroy = destroyResource,
          .set_parent = [](wl_client*, wl_resource*, wl_resource*) {},
          .set_title = [](wl_client*, wl_resource*, const char*) {},
          .set_app_id = [](wl_client*, wl_resource*, const char*) {},
          .show_window_menu = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t, std::int32_t, std::int32_t) {},
          .move = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t) {},
          .resize = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t, std::uint32_t) {},
          .set_max_size = [](wl_client*, wl_resource*, std::int32_t, std::int32_t) {},
          .set_min_size = [](wl_client*, wl_resource*, std::int32_t, std::int32_t) {},
          .set_maximized = [](wl_client*, wl_resource*) {},
          .unset_maximized = [](wl_client*, wl_resource*) {},
          .set_fullscreen = [](wl_client*, wl_resource*, wl_resource*) {},
          .unset_fullscreen = [](wl_client*, wl_resource*) {},
          .set_minimized = [](wl_client*, wl_resource*) {},
      };
      static const struct xdg_surface_interface xdgSurface{
          .destroy = destroyResource,
          .get_toplevel =
              [](wl_client* c, wl_resource* r, std::uint32_t newId) {
                auto& window = windowOf(r);
                window.toplevel = bound(c, &window, &xdg_toplevel_interface, resourceVersion(r), newId, &toplevel);
              },
          .get_popup = [](wl_client*, wl_resource*, std::uint32_t, wl_resource*, wl_resource*) { std::abort(); },
          .set_window_geometry = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t,
                                    std::int32_t) {},
          .ack_configure = [](wl_client*, wl_resource*, std::uint32_t) {},
      };
      static const struct xdg_wm_base_interface wmBase{
          .destroy = destroyResource,
          .create_positioner = [](wl_client*, wl_resource*, std::uint32_t) { std::abort(); },
          .get_xdg_surface =
              [](wl_client* c, wl_resource* r, std::uint32_t newId, wl_resource* surface) {
                auto& window = windowOf(surface);
                window.xdgSurface = bound(c, &window, &xdg_surface_interface, resourceVersion(r), newId, &xdgSurface);
              },
          .pong = [](wl_client*, wl_resource*, std::uint32_t) {},
      };
      bound(client, data, &xdg_wm_base_interface, version, id, &wmBase);
    }

    static void bindViewporter(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) {
      static const struct wp_viewport_interface viewport{
          .destroy = destroyResource,
          .set_source =
              [](wl_client*, wl_resource* r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t width, wl_fixed_t height) {
                const Crop crop{wl_fixed_to_double(width), wl_fixed_to_double(height)};
                TEST_CHECK(crop == Crop{} || (x == 0 && y == 0 && crop.width > 0 && crop.height > 0));
                windowOf(r).pendingCrop = crop;
              },
          .set_destination = [](wl_client*, wl_resource* r, std::int32_t width,
                                std::int32_t height) { windowOf(r).pendingDestination = {width, height}; },
      };
      static const struct wp_viewporter_interface viewporter{
          .destroy = destroyResource,
          .get_viewport = [](wl_client* c, wl_resource*, std::uint32_t newId, wl_resource* surface) {
            bound(c, &windowOf(surface), &wp_viewport_interface, 1, newId, &viewport);
          },
      };
      bound(client, data, &wp_viewporter_interface, version, id, &viewporter);
    }

    static void bindFractionalScale(wl_client* client, void* data, std::uint32_t version, std::uint32_t id) {
      static const struct wp_fractional_scale_v1_interface scale{.destroy = destroyResource};
      static const struct wp_fractional_scale_manager_v1_interface manager{
          .destroy = destroyResource,
          .get_fractional_scale = [](wl_client* c, wl_resource*, std::uint32_t newId, wl_resource* surface) {
            auto& window = windowOf(surface);
            window.fractionalScale = bound(c, &window, &wp_fractional_scale_v1_interface, 1, newId, &scale);
          },
      };
      bound(client, data, &wp_fractional_scale_manager_v1_interface, version, id, &manager);
    }

    wl_display* m_display = wl_display_create();
    std::mutex m_mutex;
    std::atomic_bool m_stop = false;
    std::vector<std::unique_ptr<Window>> m_windows;
    std::size_t m_keep = 1;
    std::uint32_t m_time = 0;
    std::thread m_thread;
  };

  // A list whose rows can be lit one by one, on a background that follows the window's size.
  class List {
  public:
    explicit List(std::string_view name) {
      m_root.setPaintContained(true);
      auto background = std::make_unique<RectNode>();
      m_background = background.get();
      m_background->setStyle(filled(rgba(0.12F, 0.13F, 0.16F, 1.0F)));
      m_root.addChild(std::move(background));
      for (int i = 0; i < 12; ++i) {
        auto row = std::make_unique<RectNode>();
        row->setPosition(8.0F, static_cast<float>(i) * 22.0F + 6.0F);
        row->setSize(150.0F, 19.0F);
        m_rows.push_back(row.get());
        light(i, 0.0F);
        auto text = std::make_unique<TextNode>();
        text->setText(std::format("{} {}", name, i));
        text->setFontSize(11.0F);
        text->setColor(rgba(0.9F, 0.9F, 0.9F, 1.0F));
        text->setPosition(5.0F, 14.0F);
        row->addChild(std::move(text));
        m_root.addChild(std::move(row));
      }
    }

    Node& root() { return m_root; }
    void resize(std::uint32_t width, std::uint32_t height) {
      m_root.setSize(static_cast<float>(width), static_cast<float>(height));
      m_background->setSize(static_cast<float>(width), static_cast<float>(height));
    }
    void light(int row, float amount) {
      auto style = filled(rgba(0.2F + amount * 0.6F, 0.3F, 0.4F, 1.0F));
      style.radius = 5.0F;
      m_rows[static_cast<std::size_t>(row)]->setStyle(style);
    }

  private:
    static RoundedRectStyle filled(Color color) {
      RoundedRectStyle style;
      style.fill = color;
      style.fillMode = FillMode::Solid;
      style.softness = 1.0F;
      return style;
    }

    Node m_root;
    RectNode* m_background = nullptr;
    std::vector<RectNode*> m_rows;
  };

  class Child final : public Subsurface {
  public:
    using Subsurface::onConfigure;
    using Subsurface::Subsurface;
  };

  // One run of the steps.
  class Run {
  public:
    explicit Run(bool fullRedraw) {
      TEST_CHECK(m_connection.connect());
      m_shared.initialize(m_connection.display());
      m_renderer.initialize(m_shared);
      m_renderer.setFullRedraw(fullRedraw);
      m_partial = !fullRedraw;
    }
    ~Run() {
      m_child.reset();
      m_windows[0].reset();
      m_windows[1].reset();
      m_renderer.cleanup();
      m_shared.cleanup();
    }
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;

    // What each surface shows after each step, with the step's name.
    std::vector<std::pair<std::string, Shown>> shown;
    // Frames in a buffer of another size than the one asked for.
    int oldSizes = 0;

    void steps() {
      open(0);
      open(1);
      check("opened");

      for (const std::size_t keep : {1U, 2U, 0U}) {
        m_compositor.keepBuffers(keep);
        for (int i = 0; i < 6; ++i) {
          hover(static_cast<std::size_t>(i / 2 % 2), i);
          check(std::format("hover {} with {} buffers kept", i, keep));
        }
      }
      smallDamage();
      unchanged();

      // Each kind of resize of the first window, with the second drawn in between and frames that change nothing.
      const auto resized = [&](std::string_view what, Size size, std::initializer_list<std::uint32_t> states) {
        for (int i = 0; i < 3; ++i) {
          hover(1, i);
          settle();
          surface(0).requestRedraw();
          settle();
        }
        m_compositor.with(id(0), [&](Compositor::Window& window) { Compositor::configure(window, size, states); });
        m_logical[0] = size;
        const int before = presents(0);
        check(what);
        TEST_CHECK(presents(0) == before + 1);
        hover(0, 5);
        check(std::format("hover after {}", what));
      };
      resized("fullscreen", {640, 400}, {XDG_TOPLEVEL_STATE_FULLSCREEN, XDG_TOPLEVEL_STATE_ACTIVATED});
      resized("back", {300, 280}, {XDG_TOPLEVEL_STATE_ACTIVATED});
      resized("maximized", {640, 380}, {XDG_TOPLEVEL_STATE_MAXIMIZED, XDG_TOPLEVEL_STATE_ACTIVATED});
      resized("smaller", {260, 300}, {});

      for (const std::uint32_t scale : {150U, 180U, 210U, 240U, 120U}) {
        hover(1, 2);
        settle();
        surface(0).requestRedraw();
        settle();
        m_compositor.with(id(0), [&](Compositor::Window& window) {
          window.presentedSizes.clear();
          wp_fractional_scale_v1_send_preferred_scale(window.fractionalScale, scale);
        });
        m_scale[0] = scale;
        check(std::format("scale {}", scale));
        hover(0, 3);
        check(std::format("hover at scale {}", scale));
      }

      // Work that needs the graphics context for a window, not a frame of it.
      hover(1, 4);
      settle();
      TEST_CHECK(m_renderer.makeCurrent(surface(0).renderTarget()));
      upload();
      resized("a resize after an upload", {310, 290}, {});

      heldBuffer();
      failedSwap();
      failedSwapOfLargerSize();
      wrongSizes();
      lateSizes();
      otherContext();
      hidden();
      child();

      // A window that closes and opens again starts from nothing. It was the last one drawn, so it closes while its
      // surface is bound, which must not stay behind in the context.
      hover(0, 0);
      settle();
      TEST_CHECK(eglGetCurrentSurface(EGL_DRAW) != EGL_NO_SURFACE);
      const EGLContext context = eglGetCurrentContext();
      m_windows[0].reset();
      TEST_CHECK(eglGetCurrentSurface(EGL_DRAW) == EGL_NO_SURFACE);
      TEST_CHECK(eglGetCurrentSurface(EGL_READ) == EGL_NO_SURFACE);
      TEST_CHECK(context != EGL_NO_CONTEXT && eglGetCurrentContext() == context);
      open(0);
      check("opened again");
      hover(0, 1);
      check("hover after opening again");

      reset();
    }

  private:
    ToplevelSurface& surface(std::size_t which) { return *m_windows[which]; }
    std::uint32_t id(std::size_t which) {
      return wl_proxy_get_id(reinterpret_cast<wl_proxy*>(surface(which).wlSurface()));
    }

    int presents(std::size_t which) {
      return m_compositor.with(id(which), [](Compositor::Window& window) { return window.presents; });
    }

    void open(std::size_t which) {
      auto& window = m_windows[which];
      window = std::make_unique<ToplevelSurface>(m_connection);
      auto& list = m_lists[which];
      window->setRenderContext(&m_renderer);
      window->setSceneRoot(&list.root());
      window->setConfigureCallback([&list](std::uint32_t width, std::uint32_t height) { list.resize(width, height); });
      TEST_CHECK(window->initialize(nullptr, {.width = 300, .height = 280, .title = "redraw", .appId = "redraw"}));
      m_logical[which] = {300, 280};
      m_scale[which] = 120;
      settle();
    }
    void hover(std::size_t which, int row) {
      auto& lit = m_lit[which];
      m_lists[which].light(lit, 0.0F);
      lit = row;
      m_lists[which].light(lit, 1.0F);
      surface(which).requestRedraw();
    }
    void upload() {
      const std::array<std::uint8_t, 16> pixels{};
      auto& textures = m_renderer.backend().textureManager();
      auto texture = textures.loadFromPixels(pixels.data(), 2, 2, TextureDataFormat::Rgba);
      TEST_CHECK(texture.valid());
      textures.unload(texture);
    }

    // Runs the client until neither side has anything left to do.
    void settle() {
      auto* display = m_connection.display();
      const auto deadline = std::chrono::steady_clock::now() + 20s;
      for (int quiet = 0; quiet < 3;) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        TEST_CHECK(wl_display_roundtrip(display) >= 0);
        const bool work = Surface::hasPendingFrameWork() || Surface::hasPendingRenders();
        Surface::drainPendingFrameWork();
        Surface::drainPendingRenders();
        TEST_CHECK(wl_display_flush(display) >= 0);
        quiet = work || !m_compositor.idle() ? 0 : quiet + 1;
      }
    }

    static Size scaled(Size logical, std::uint32_t scale) {
      const auto one = [scale](int length) { return (length * static_cast<int>(scale) + 119) / 120; };
      return {one(logical.width), one(logical.height)};
    }

    void check(std::string_view step) {
      settle();
      for (std::size_t i = 0; i < m_windows.size(); ++i) {
        if (m_windows[i] == nullptr) {
          continue;
        }
        const Size expected = scaled(m_logical[i], m_scale[i]);
        const auto now = m_compositor.with(id(i), [&](Compositor::Window& window) {
          for (const auto& size : std::exchange(window.presentedSizes, {})) {
            oldSizes += size == expected ? 0 : 1;
          }
          return window.shown;
        });
        const auto exact = [&](int length) { return static_cast<double>(length) * m_scale[i] / 120.0; };
        TEST_CHECK((now.crop == Crop{exact(m_logical[i].width), exact(m_logical[i].height)}));
        if (now.buffer != expected || now.logical != m_logical[i]) {
          std::println(
              stderr, "{}: window {} shows a buffer of {}x{} where {}x{} was asked for", step, i, now.buffer.width,
              now.buffer.height, expected.width, expected.height
          );
          std::exit(EXIT_FAILURE);
        }
        shown.emplace_back(std::format("{}, window {}", step, i), now);
      }
    }

    // The compositor is told of the changed pixels, not of the window.
    void smallDamage() {
      hover(0, 7);
      check("before a small change");
      hover(0, 8);
      check("a small change");
      const auto damage = m_compositor.with(id(0), [](Compositor::Window& window) { return window.lastDamage; });
      TEST_CHECK(damage > 0);
      if (m_partial) {
        TEST_CHECK(damage < 300 * 280 / 4);
      }
    }

    // A frame without a change presents nothing, yet the compositor answers it, so the window goes on.
    void unchanged() {
      const auto count = [&] {
        return m_compositor.with(id(0), [](Compositor::Window& window) {
          return std::pair(window.commits, window.presents);
        });
      };
      for (int i = 0; i < 3; ++i) {
        const auto before = count();
        surface(0).requestRedraw();
        settle();
        const auto after = count();
        TEST_CHECK(after.first == before.first + 1);
        TEST_CHECK(after.second == before.second + (m_partial ? 0 : 1));
      }
      hover(0, 2);
      check("a change after frames without one");
    }

    // Whatever binds a window's surface without a frame makes it keep a buffer through a resize. The frame shown in it
    // does not count as the window's content.
    void heldBuffer() {
      const int allowed = oldSizes;
      for (int i = 0; i < 3; ++i) {
        hover(1, 5 + i);
        settle();
        TEST_CHECK(m_renderer.backend().makeCurrent(surface(0).renderTarget()));
        m_logical[0] = i % 2 == 0 ? Size{420, 330} : Size{330, 270};
        m_compositor.with(id(0), [&](Compositor::Window& window) { Compositor::configure(window, m_logical[0], {}); });
        const int before = oldSizes;
        const int presentsBefore = presents(0);
        check(std::format("resized with a buffer held {}", i));
        TEST_CHECK(oldSizes == before + 1);
        TEST_CHECK(presents(0) == presentsBefore + 2);
        hover(0, i);
        check(std::format("hover after a buffer was held {}", i));
      }
      oldSizes = allowed;
    }

    // Nothing was presented, so the next frame, here one for the same size, still has to bring the change.
    void failedSwap() {
      hover(0, 9);
      g_failNextSwap = true;
      settle();
      TEST_CHECK(!g_failNextSwap);
      m_compositor.with(id(0), [&](Compositor::Window& window) { Compositor::configure(window, m_logical[0], {}); });
      check("a frame after a failed one");
    }

    // The crop for a larger buffer that was never presented must not reach the one that is still shown.
    void failedSwapOfLargerSize() {
      const auto resize = [&](Size size) {
        m_logical[0] = size;
        m_compositor.with(id(0), [&](Compositor::Window& window) { Compositor::configure(window, size, {}); });
      };
      g_failNextSwap = true;
      resize({500, 400});
      settle();
      TEST_CHECK(!g_failNextSwap);
      wl_surface_commit(surface(0).wlSurface());
      settle();
      // The failed frame's buffer is still taken, so it brings this size late.
      const int before = oldSizes;
      resize({510, 390});
      check("a size after a failed frame of another");
      TEST_CHECK(oldSizes == before + 1);
      oldSizes = before;
    }

    // A driver whose buffers are one size behind while the window is resized: no frame callback comes between the
    // sizes, so each of them gets one frame. The last size gets the frame it still needs.
    void lateSizes() {
      const auto resizeAll = [&](std::string_view what, int count) {
        g_lateSizes = true;
        m_compositor.with(id(0), [](Compositor::Window& window) { window.hidden = true; });
        for (int i = 0; i < count; ++i) {
          m_logical[0] = {400 + i * 10, 300 + i * 6 + count};
          m_compositor.with(id(0), [&](Compositor::Window& window) {
            Compositor::configure(window, m_logical[0], {});
          });
          settle();
          TEST_CHECK(m_compositor.with(id(0), [&](Compositor::Window& window) {
            return window.presentedSizes.size() == 1 && window.presentedSizes[0] != m_logical[0];
          }));
        }
        m_compositor.with(id(0), [](Compositor::Window& window) {
          window.presentedSizes.clear();
          window.hidden = false;
        });
        check(what);
        g_lateSizes = false;
        g_lateSize = nullptr;
      };
      resizeAll("two sizes on a late driver", 2);
      resizeAll("eight sizes on a late driver", 8);
      hover(0, 2);
      check("hover after late sizes");
    }

    // Other work left its own context current, as decoding images does.
    void otherContext() {
      TEST_CHECK(m_shared.makeCurrentSurfaceless());
      TEST_CHECK(eglGetCurrentContext() == m_shared.rootContext());
      TEST_CHECK(m_renderer.makeCurrent(surface(0).renderTarget()));
      TEST_CHECK(eglGetCurrentContext() != m_shared.rootContext());
      TEST_CHECK(m_shared.makeCurrentSurfaceless());
      hover(0, 3);
      check("a frame after work in another context");
    }

    // A reset is noticed with the next frame, also with one that changes nothing, and nothing is drawn afterwards.
    void reset() {
      int resets = 0;
      m_shared.setGraphicsResetCallback([&resets](RenderGraphicsResetStatus) { ++resets; });
      hover(0, 2);
      settle();
      TEST_CHECK(resets == 0);
      g_resetStatus = GL_INNOCENT_CONTEXT_RESET_KHR;
      surface(0).requestRedraw();
      settle();
      TEST_CHECK(resets == 1);
      const int before = presents(0);
      hover(0, 3);
      settle();
      TEST_CHECK(presents(0) == before);
      TEST_CHECK(resets == 1);
      g_resetStatus = GL_NO_ERROR;
      m_shared.setGraphicsResetCallback(nullptr);
    }

    // A driver whose buffers never get the size asked for does not keep the window drawing.
    void wrongSizes() {
      g_wrongSizes = true;
      for (int i = 0; i < 2; ++i) {
        const int before = presents(0);
        hover(0, 4 + i);
        settle();
        // The frame and three more at first; afterwards only the frames that something asks for.
        TEST_CHECK(presents(0) == before + (i == 0 ? 4 : 1));
      }
      g_wrongSizes = false;
      surface(0).requestRedraw();
      check("sizes that are right again");
      hover(0, 8);
      check("hover after wrong sizes");
    }

    // A hidden window changes, gets another size and scale, and is shown again.
    void hidden() {
      m_compositor.with(id(0), [](Compositor::Window& window) { window.hidden = true; });
      for (int i = 0; i < 4; ++i) {
        hover(0, i);
        hover(1, i);
        settle();
      }
      m_compositor.with(id(0), [&](Compositor::Window& window) {
        Compositor::configure(window, {350, 310}, {XDG_TOPLEVEL_STATE_SUSPENDED});
        wp_fractional_scale_v1_send_preferred_scale(window.fractionalScale, 150);
      });
      m_logical[0] = {350, 310};
      m_scale[0] = 150;
      settle();
      m_compositor.with(id(0), [](Compositor::Window& window) {
        window.hidden = false;
        Compositor::configure(window, {350, 310}, {});
      });
      check("shown again");
      hover(0, 6);
      check("hover after being shown again");
    }

    // A surface of the second window that is resized while the first one draws.
    void child() {
      m_child = std::make_unique<Child>(m_connection, SubsurfaceConfig{.width = 170, .height = 90});
      m_child->setRenderContext(&m_renderer);
      m_child->setSceneRoot(&m_lists[2].root());
      m_child->setConfigureCallback([this](std::uint32_t width, std::uint32_t height) {
        m_lists[2].resize(width, height);
      });
      TEST_CHECK(m_child->initialize(surface(1).wlSurface(), nullptr));
      const auto childId = wl_proxy_get_id(reinterpret_cast<wl_proxy*>(m_child->wlSurface()));
      constexpr std::array kSizes{Size{170, 90}, Size{200, 120}, Size{120, 200}, Size{120, 200}};
      for (std::size_t i = 0; i < kSizes.size(); ++i) {
        settle();
        hover(0, static_cast<int>(i));
        settle();
        m_child->requestRedraw();
        settle();
        m_child->onConfigure(static_cast<std::uint32_t>(kSizes[i].width), static_cast<std::uint32_t>(kSizes[i].height));
        settle();
        m_lists[2].light(static_cast<int>(i), 1.0F);
        m_child->requestRedraw();
        settle();
        const auto now = m_compositor.with(childId, [](Compositor::Window& window) { return window.shown; });
        TEST_CHECK(now.buffer == kSizes[i]);
        shown.emplace_back(std::format("subsurface {}", i), now);
      }
      m_child.reset();
      check("without the subsurface");
    }

    Compositor m_compositor;
    WaylandConnection m_connection;
    GlSharedContext m_shared;
    RenderContext m_renderer;
    std::array<List, 3> m_lists{List("fern"), List("moss"), List("oak")};
    std::array<std::unique_ptr<ToplevelSurface>, 2> m_windows;
    std::unique_ptr<Child> m_child;
    std::array<Size, 2> m_logical{};
    std::array<std::uint32_t, 2> m_scale{120, 120};
    std::array<int, 2> m_lit{};
    bool m_partial = false;
  };

  std::vector<std::pair<std::string, Shown>> run(bool fullRedraw) {
    g_partSwaps = 0;
    g_failedSwaps = 0;
    Run steps(fullRedraw);
    steps.steps();
    TEST_CHECK(g_failedSwaps == 2);
    TEST_CHECK(fullRedraw ? g_partSwaps == 0 : g_partSwaps > 20);
    std::println("{} pictures, {} partial frames, {} old sizes", steps.shown.size(), g_partSwaps, steps.oldSizes);
    TEST_CHECK(steps.oldSizes == 0);
    return std::move(steps.shown);
  }
} // namespace

int main() {
  // Buffers in shared memory, which the compositor here can read.
  setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
  const auto full = run(true);
  const auto partial = run(false);
  TEST_CHECK(full.size() == partial.size());
  for (std::size_t i = 0; i < full.size(); ++i) {
    TEST_CHECK(full[i].first == partial[i].first);
    TEST_CHECK(full[i].second.pixels.size() == partial[i].second.pixels.size());
    const auto differs = std::ranges::mismatch(partial[i].second.pixels, full[i].second.pixels);
    if (differs.in1 != partial[i].second.pixels.end()) {
      const auto at = differs.in1 - partial[i].second.pixels.begin();
      std::println(
          stderr, "{}: shows other pixels than full redraws do, first at {},{}", full[i].first,
          at % full[i].second.buffer.width, at / full[i].second.buffer.width
      );
      return EXIT_FAILURE;
    }
  }
  std::println("window redraw checks passed");
}
