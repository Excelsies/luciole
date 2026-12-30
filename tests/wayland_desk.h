#pragma once

#include "test_check.h"
#include "xdg-shell-server-protocol.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <wayland-server.h>

namespace luciole::test {
  // As much of a compositor as windows and popups need, on a thread of the test's process: what they draw goes
  // nowhere, every size they ask for is theirs, and a frame is over at once. A test hands its keys and presses to the
  // application itself. There is a seat only when asked for, which sends nothing and is there so that the application
  // has a clipboard. The next connection this process makes to a compositor is to this one.
  class WaylandDesk {
  public:
    explicit WaylandDesk(bool seat = false) {
      TEST_CHECK(m_display != nullptr && m_end >= 0);
      TEST_CHECK(wl_display_init_shm(m_display) == 0);
      wl_global_create(m_display, &wl_compositor_interface, 4, nullptr, bindCompositor);
      wl_global_create(m_display, &xdg_wm_base_interface, 3, nullptr, bindShell);
      if (seat) {
        wl_global_create(m_display, &wl_seat_interface, 5, nullptr, bindSeat);
        wl_global_create(m_display, &wl_data_device_manager_interface, 3, nullptr, bindClipboard);
      }
      int sockets[2];
      TEST_CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
      TEST_CHECK(wl_client_create(m_display, sockets[0]) != nullptr);
      TEST_CHECK(::setenv("WAYLAND_SOCKET", std::to_string(sockets[1]).c_str(), 1) == 0);
      wl_event_loop_add_fd(
          wl_display_get_event_loop(m_display), m_end, WL_EVENT_READABLE,
          [](int, std::uint32_t, void* display) {
            wl_display_terminate(static_cast<wl_display*>(display));
            return 0;
          },
          m_display
      );
      m_thread = std::thread([this] { wl_display_run(m_display); });
    }
    ~WaylandDesk() {
      TEST_CHECK(::eventfd_write(m_end, 1) == 0);
      m_thread.join();
      wl_display_destroy_clients(m_display);
      wl_display_destroy(m_display);
      ::close(m_end);
    }
    WaylandDesk(const WaylandDesk&) = delete;
    WaylandDesk& operator=(const WaylandDesk&) = delete;

    // The pictures that windows have shown so far.
    static int drawn() { return pictures().load(); }

  private:
    struct Shown {
      wl_resource* buffer = nullptr;   // attached, and not committed yet
      wl_resource* frame = nullptr;    // the callback asked for since the last commit
      wl_resource* shell = nullptr;    // its xdg_surface
      wl_resource* toplevel = nullptr; // or
      wl_resource* popup = nullptr;
      std::int32_t width = 1, height = 1; // of the popup
      bool configured = false;
    };
    struct Placed {
      std::int32_t width = 1, height = 1;
    };

    static std::atomic<int>& pictures() {
      static std::atomic<int> count = 0;
      return count;
    }
    static void gone(wl_client* /*client*/, wl_resource* resource) { wl_resource_destroy(resource); }
    template <typename T> static T& of(wl_resource* resource) {
      return *static_cast<T*>(wl_resource_get_user_data(resource));
    }

    static void configure(Shown& shown) {
      wl_array states;
      wl_array_init(&states);
      if (shown.toplevel != nullptr) {
        *static_cast<std::uint32_t*>(wl_array_add(&states, sizeof(std::uint32_t))) = XDG_TOPLEVEL_STATE_ACTIVATED;
        xdg_toplevel_send_configure(shown.toplevel, 0, 0, &states);
      } else if (shown.popup != nullptr) {
        xdg_popup_send_configure(shown.popup, 0, 0, shown.width, shown.height);
      }
      wl_array_release(&states);
      xdg_surface_send_configure(shown.shell, 1);
    }

    static void commit(wl_client* /*client*/, wl_resource* resource) {
      auto& shown = of<Shown>(resource);
      if (shown.shell != nullptr && (shown.toplevel != nullptr || shown.popup != nullptr) && !shown.configured) {
        shown.configured = true;
        configure(shown);
      }
      if (auto* const buffer = std::exchange(shown.buffer, nullptr)) {
        pictures() += shown.toplevel != nullptr ? 1 : 0;
        wl_buffer_send_release(buffer);
      }
      if (auto* const frame = std::exchange(shown.frame, nullptr)) {
        wl_callback_send_done(frame, 0);
        wl_resource_destroy(frame);
      }
    }

    static void bindCompositor(wl_client* client, void* /*data*/, std::uint32_t version, std::uint32_t id) {
      static const struct wl_region_interface region{
          .destroy = gone,
          .add = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {},
          .subtract = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {},
      };
      static const struct wl_surface_interface surface = [] {
        struct wl_surface_interface made{};
        made.destroy = gone;
        made.attach = [](wl_client*, wl_resource* on, wl_resource* buffer, std::int32_t, std::int32_t) {
          of<Shown>(on).buffer = buffer;
        };
        made.damage = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {};
        made.damage_buffer = made.damage;
        made.frame = [](wl_client* by, wl_resource* on, std::uint32_t callback) {
          auto& shown = of<Shown>(on);
          auto* const next = wl_resource_create(by, &wl_callback_interface, 1, callback);
          if (auto* const before = std::exchange(shown.frame, next)) {
            wl_callback_send_done(before, 0);
            wl_resource_destroy(before);
          }
        };
        made.set_opaque_region = [](wl_client*, wl_resource*, wl_resource*) {};
        made.set_input_region = [](wl_client*, wl_resource*, wl_resource*) {};
        made.set_buffer_transform = [](wl_client*, wl_resource*, std::int32_t) {};
        made.set_buffer_scale = [](wl_client*, wl_resource*, std::int32_t) {};
        made.commit = commit;
        return made;
      }();
      static const struct wl_compositor_interface compositor = [] {
        struct wl_compositor_interface made{};
        made.create_surface = [](wl_client* by, wl_resource* on, std::uint32_t made) {
          auto* const resource = wl_resource_create(by, &wl_surface_interface, wl_resource_get_version(on), made);
          wl_resource_set_implementation(resource, &surface, new Shown, [](wl_resource* gone) {
            delete &of<Shown>(gone);
          });
        };
        made.create_region = [](wl_client* by, wl_resource* /*on*/, std::uint32_t made) {
          wl_resource_set_implementation(
              wl_resource_create(by, &wl_region_interface, 1, made), &region, nullptr, nullptr
          );
        };
        return made;
      }();
      wl_resource_set_implementation(
          wl_resource_create(client, &wl_compositor_interface, static_cast<int>(version), id), &compositor, nullptr,
          nullptr
      );
    }

    static void bindShell(wl_client* client, void* /*data*/, std::uint32_t version, std::uint32_t id) {
      static const struct xdg_positioner_interface positioner = [] {
        struct xdg_positioner_interface made{};
        made.destroy = gone;
        made.set_size = [](wl_client*, wl_resource* on, std::int32_t width, std::int32_t height) {
          of<Placed>(on) = {.width = width, .height = height};
        };
        made.set_anchor_rect = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {};
        made.set_anchor = [](wl_client*, wl_resource*, std::uint32_t) {};
        made.set_gravity = made.set_anchor;
        made.set_constraint_adjustment = made.set_anchor;
        made.set_offset = [](wl_client*, wl_resource*, std::int32_t, std::int32_t) {};
        made.set_reactive = [](wl_client*, wl_resource*) {};
        made.set_parent_size = made.set_offset;
        made.set_parent_configure = made.set_anchor;
        return made;
      }();
      static const struct xdg_toplevel_interface toplevel = [] {
        struct xdg_toplevel_interface made{};
        made.destroy = gone;
        made.set_parent = [](wl_client*, wl_resource*, wl_resource*) {};
        made.set_title = [](wl_client*, wl_resource*, const char*) {};
        made.set_app_id = made.set_title;
        made.show_window_menu = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t, std::int32_t, std::int32_t) {
        };
        made.move = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t) {};
        made.resize = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t, std::uint32_t) {};
        made.set_max_size = [](wl_client*, wl_resource*, std::int32_t, std::int32_t) {};
        made.set_min_size = made.set_max_size;
        made.set_maximized = [](wl_client*, wl_resource*) {};
        made.unset_maximized = made.set_maximized;
        made.set_fullscreen = [](wl_client*, wl_resource*, wl_resource*) {};
        made.unset_fullscreen = made.set_maximized;
        made.set_minimized = made.set_maximized;
        return made;
      }();
      static const struct xdg_popup_interface popup{
          .destroy = gone,
          .grab = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t) {},
          .reposition =
              [](wl_client*, wl_resource* on, wl_resource* placed, std::uint32_t token) {
                auto& shown = of<Shown>(on);
                shown.width = of<Placed>(placed).width;
                shown.height = of<Placed>(placed).height;
                xdg_popup_send_repositioned(on, token);
                configure(shown);
              },
      };
      static const struct xdg_surface_interface surface = [] {
        struct xdg_surface_interface made{};
        made.destroy = gone;
        made.get_toplevel = [](wl_client* by, wl_resource* on, std::uint32_t made) {
          auto& shown = of<Shown>(on);
          shown.toplevel = wl_resource_create(by, &xdg_toplevel_interface, wl_resource_get_version(on), made);
          wl_resource_set_implementation(shown.toplevel, &toplevel, nullptr, nullptr);
        };
        made.get_popup = [](wl_client* by, wl_resource* on, std::uint32_t made, wl_resource* /*parent*/,
                            wl_resource* placed) {
          auto& shown = of<Shown>(on);
          shown.width = of<Placed>(placed).width;
          shown.height = of<Placed>(placed).height;
          shown.popup = wl_resource_create(by, &xdg_popup_interface, wl_resource_get_version(on), made);
          wl_resource_set_implementation(shown.popup, &popup, &shown, nullptr);
        };
        made.set_window_geometry = [](wl_client*, wl_resource*, std::int32_t, std::int32_t, std::int32_t,
                                      std::int32_t) {};
        made.ack_configure = [](wl_client*, wl_resource*, std::uint32_t) {};
        return made;
      }();
      static const struct xdg_wm_base_interface shell{
          .destroy = gone,
          .create_positioner =
              [](wl_client* by, wl_resource* on, std::uint32_t made) {
                wl_resource_set_implementation(
                    wl_resource_create(by, &xdg_positioner_interface, wl_resource_get_version(on), made), &positioner,
                    new Placed, [](wl_resource* gone) { delete &of<Placed>(gone); }
                );
              },
          .get_xdg_surface =
              [](wl_client* by, wl_resource* on, std::uint32_t made, wl_resource* shown) {
                auto* const resource =
                    wl_resource_create(by, &xdg_surface_interface, wl_resource_get_version(on), made);
                of<Shown>(shown).shell = resource;
                wl_resource_set_implementation(resource, &surface, &of<Shown>(shown), nullptr);
              },
          .pong = [](wl_client*, wl_resource*, std::uint32_t) {},
      };
      wl_resource_set_implementation(
          wl_resource_create(client, &xdg_wm_base_interface, static_cast<int>(version), id), &shell, nullptr, nullptr
      );
    }

    static void bindSeat(wl_client* client, void* /*data*/, std::uint32_t version, std::uint32_t id) {
      static const struct wl_seat_interface seat = [] {
        struct wl_seat_interface made{};
        made.release = gone; // no capabilities are told, so nothing else is asked for
        return made;
      }();
      wl_resource_set_implementation(
          wl_resource_create(client, &wl_seat_interface, static_cast<int>(version), id), &seat, nullptr, nullptr
      );
    }

    static void bindClipboard(wl_client* client, void* /*data*/, std::uint32_t version, std::uint32_t id) {
      static const struct wl_data_source_interface source{
          .offer = [](wl_client*, wl_resource*, const char*) {},
          .destroy = gone,
          .set_actions = [](wl_client*, wl_resource*, std::uint32_t) {},
      };
      static const struct wl_data_device_interface device{
          .start_drag = [](wl_client*, wl_resource*, wl_resource*, wl_resource*, wl_resource*, std::uint32_t) {},
          .set_selection = [](wl_client*, wl_resource*, wl_resource*, std::uint32_t) {},
          .release = gone,
      };
      static const struct wl_data_device_manager_interface manager = [] {
        struct wl_data_device_manager_interface made{};
        made.create_data_source = [](wl_client* by, wl_resource* on, std::uint32_t made) {
          wl_resource_set_implementation(
              wl_resource_create(by, &wl_data_source_interface, wl_resource_get_version(on), made), &source, nullptr,
              nullptr
          );
        };
        made.get_data_device = [](wl_client* by, wl_resource* on, std::uint32_t made, wl_resource* /*seat*/) {
          wl_resource_set_implementation(
              wl_resource_create(by, &wl_data_device_interface, wl_resource_get_version(on), made), &device, nullptr,
              nullptr
          );
        };
        return made;
      }();
      wl_resource_set_implementation(
          wl_resource_create(client, &wl_data_device_manager_interface, static_cast<int>(version), id), &manager,
          nullptr, nullptr
      );
    }

    wl_display* m_display = wl_display_create();
    int m_end = ::eventfd(0, EFD_CLOEXEC);
    std::thread m_thread;
  };
} // namespace luciole::test
