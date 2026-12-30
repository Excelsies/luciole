#include "app/wake_watch.h"
#include "app_rig.h"
#include "i18n/i18n.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <dlfcn.h>
#include <fcntl.h>
#include <format>
#include <map>
#include <poll.h>
#include <print>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

// What a wake from sleep draws: every window and popup whole, once, from the textures it has. The clock cannot be set
// without privileges, so a pipe stands in for the kernel's timer where an event is needed.
namespace {
  // The pictures each surface showed: whole ones, and ones that changed a part.
  struct Swaps {
    int whole = 0;
    int part = 0;
  };
  std::map<EGLSurface, Swaps> g_swaps;

  // What the graphics memory was asked to do: textures made and dropped, and pixels sent to them.
  struct TextureWork {
    int made = 0;
    int dropped = 0;
    int uploads = 0;
  };
  TextureWork g_textures;

  template <typename Function> Function next(const char* name) {
    return reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));
  }

  using SwapWithDamage = EGLBoolean (*)(EGLDisplay, EGLSurface, const EGLint*, EGLint);
  SwapWithDamage g_swapWithDamage = nullptr;

  EGLBoolean swapWithDamage(EGLDisplay display, EGLSurface surface, const EGLint* rects, EGLint count) {
    EGLint width = 0;
    EGLint height = 0;
    eglQuerySurface(display, surface, EGL_WIDTH, &width);
    eglQuerySurface(display, surface, EGL_HEIGHT, &height);
    const bool whole = count == 1 && rects[0] <= 0 && rects[1] <= 0 && rects[2] >= width && rects[3] >= height;
    ++(whole ? g_swaps[surface].whole : g_swaps[surface].part);
    return g_swapWithDamage(display, surface, rects, count);
  }
} // namespace

// These take the place of libGLESv2's for the whole program.
extern "C" void glGenTextures(GLsizei n, GLuint* textures) {
  static const auto real = next<decltype(&glGenTextures)>("glGenTextures");
  g_textures.made += n;
  real(n, textures);
}

extern "C" void glDeleteTextures(GLsizei n, const GLuint* textures) {
  static const auto real = next<decltype(&glDeleteTextures)>("glDeleteTextures");
  g_textures.dropped += n;
  real(n, textures);
}

extern "C" void glTexImage2D(
    GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format,
    GLenum type, const void* pixels
) {
  static const auto real = next<decltype(&glTexImage2D)>("glTexImage2D");
  ++g_textures.uploads;
  real(target, level, internalformat, width, height, border, format, type, pixels);
}

extern "C" void glTexSubImage2D(
    GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type,
    const void* pixels
) {
  static const auto real = next<decltype(&glTexSubImage2D)>("glTexSubImage2D");
  ++g_textures.uploads;
  real(target, level, x, y, width, height, format, type, pixels);
}

// These take the place of libEGL's for the whole program.
extern "C" EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
  static const auto real = reinterpret_cast<EGLBoolean (*)(EGLDisplay, EGLSurface)>(dlsym(RTLD_NEXT, "eglSwapBuffers"));
  ++g_swaps[surface].whole;
  return real(dpy, surface);
}

extern "C" __eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* procname) {
  static const auto real = reinterpret_cast<__eglMustCastToProperFunctionPointerType (*)(const char*)>(
      dlsym(RTLD_NEXT, "eglGetProcAddress")
  );
  const auto found = real(procname);
  if (found != nullptr && std::string_view(procname).starts_with("eglSwapBuffersWithDamage")) {
    g_swapWithDamage = reinterpret_cast<SwapWithDamage>(found);
    return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(swapWithDamage);
  }
  return found;
}

namespace {
  using namespace luciole;
  using namespace luciole::test;
  using namespace std::chrono_literals;

  // A timer whose clock is set by writing to it.
  struct PipeTimer {
    int fds[2] = {-1, -1};
    int armed = 0;

    PipeTimer() { TEST_CHECK(::pipe2(fds, O_NONBLOCK | O_CLOEXEC) == 0); }
    ~PipeTimer() { ::close(fds[1]); }
    PipeTimer(const PipeTimer&) = delete;
    PipeTimer& operator=(const PipeTimer&) = delete;

    void setClock() const { TEST_CHECK(::write(fds[1], "w", 1) == 1); }
    WakeWatch::ClockCalls calls() {
      return {
          .create = [this] { return fds[0]; },
          .arm = [this](int) { return ++armed, 0; },
          .read =
              [](int fd) {
                char byte = 0;
                return ::read(fd, &byte, 1) == 1 ? ECANCELED : errno;
              },
      };
    }
  };

  // One turn of an event loop that does not wait; the number of descriptors the source gave.
  std::size_t turn(PollSource& source) {
    std::vector<pollfd> fds;
    const auto start = source.addPollFds(fds);
    if (!fds.empty()) {
      TEST_CHECK(::poll(fds.data(), fds.size(), 0) >= 0);
    }
    source.dispatch(fds, start);
    return fds.size();
  }

  void theKernelTimerWaitsForTheClockToBeSet() {
    int woken = 0;
    WakeWatch watch([&] { ++woken; });
    std::vector<pollfd> fds;
    watch.addPollFds(fds);
    TEST_CHECK(fds.size() == 1 && fds[0].events == POLLIN);
    std::ifstream info(std::format("/proc/self/fdinfo/{}", fds[0].fd));
    const std::string text{std::istreambuf_iterator<char>(info), std::istreambuf_iterator<char>()};
    // The real time clock, absolute and cancelled when it is set, far in the future.
    TEST_CHECK(text.contains("clockid: 0\n"));
    TEST_CHECK(text.contains("settime flags: 03\n"));
    TEST_CHECK(!text.contains("it_value: (0, 0)"));
    TEST_CHECK(::poll(fds.data(), 1, 50) == 0);
    fds[0].revents = POLLIN; // nothing is there to read
    watch.dispatch(fds, 0);
    TEST_CHECK(woken == 0 && turn(watch) == 1);
  }

  void eachSettingOfTheClockIsToldOnce() {
    PipeTimer timer;
    int woken = 0;
    WakeWatch watch([&] { ++woken; }, timer.calls());
    TEST_CHECK(timer.armed == 1);
    turn(watch);
    TEST_CHECK(woken == 0 && timer.armed == 1);
    for (int time = 1; time <= 2; ++time) {
      timer.setClock();
      turn(watch);
      TEST_CHECK(woken == time && timer.armed == time + 1);
      turn(watch);
      TEST_CHECK(woken == time && timer.armed == time + 1);
    }
  }

  void withoutATimerNothingIsPolled() {
    int woken = 0;
    PipeTimer timer;
    auto none = timer.calls();
    none.create = [] {
      errno = EMFILE;
      return -1;
    };
    WakeWatch uncreated([&] { ++woken; }, none);
    TEST_CHECK(turn(uncreated) == 0 && timer.armed == 0);
    ::close(timer.fds[0]);

    PipeTimer other;
    auto refused = other.calls();
    refused.arm = [](int) { return EINVAL; };
    WakeWatch unarmed([&] { ++woken; }, refused);
    TEST_CHECK(turn(unarmed) == 0);

    PipeTimer third;
    auto broken = third.calls();
    broken.read = [](int) { return EBADF; };
    WakeWatch failing([&] { ++woken; }, broken);
    third.setClock();
    TEST_CHECK(turn(failing) == 1);
    TEST_CHECK(turn(failing) == 0); // given up rather than asked forever
    TEST_CHECK(woken == 0);
  }

  // The application's loop for a while, with the watch among its sources.
  void run(AppRig& rig, PollSource& watch, std::chrono::milliseconds time) {
    const auto end = std::chrono::steady_clock::now() + time;
    MainLoop loop(
        rig.connection, {&rig.deferred, &rig.timers, &rig.glib, &rig.app->imageTextures(), &watch, &rig.tick},
        [end] { return std::chrono::steady_clock::now() < end; }
    );
    loop.run();
  }

  // Until no picture has come for a while, carets aside.
  void atRest(AppRig& rig, PollSource& watch) {
    for (int tries = 0; tries < 100; ++tries) {
      g_swaps.clear();
      run(rig, watch, 300ms);
      if (std::ranges::all_of(g_swaps, [](const auto& each) { return each.second.whole == 0; })) {
        return;
      }
    }
    TEST_CHECK(false);
  }

  // Runs for a while in which only a blinking caret may draw.
  void quiet(AppRig& rig, PollSource& watch, bool caret, std::source_location caller) {
    g_swaps.clear();
    run(rig, watch, 600ms);
    for (const auto& [surface, swaps] : g_swaps) {
      if (swaps.whole != 0 || (!caret && swaps.part != 0)) {
        std::println("line {}: {} whole and {} partial pictures at rest", caller.line(), swaps.whole, swaps.part);
        TEST_CHECK(false);
      }
    }
  }

  // Sets the clock a few times in a row and checks what `surfaces` windows and popups draw for each: one whole
  // picture and nothing after it, without a texture loaded or dropped.
  void wakes(
      AppRig& rig, WakeWatch& watch, const PipeTimer& timer, std::size_t surfaces, bool caret = false,
      std::source_location caller = std::source_location::current()
  ) {
    atRest(rig, watch);
    quiet(rig, watch, caret, caller); // no event, no repaint
    for (int time = 0; time < 3; ++time) {
      g_swaps.clear();
      g_textures = {};
      timer.setClock();
      run(rig, watch, 600ms);
      std::size_t whole = 0;
      for (const auto& [surface, swaps] : g_swaps) {
        if (swaps.whole != 1 || (!caret && swaps.part != 0)) {
          std::println(
              "line {}: a surface showed {} whole and {} partial pictures", caller.line(), swaps.whole, swaps.part
          );
          TEST_CHECK(false);
        }
        ++whole;
      }
      if (whole != surfaces) {
        std::println("line {}: {} surfaces were drawn, not {}", caller.line(), whole, surfaces);
        TEST_CHECK(false);
      }
      if (g_textures.made != 0 || g_textures.dropped != 0 || g_textures.uploads != 0) {
        std::println(
            "line {}: a wake made {} textures, dropped {} and uploaded {} times", caller.line(), g_textures.made,
            g_textures.dropped, g_textures.uploads
        );
        TEST_CHECK(false);
      }
    }
    quiet(rig, watch, caret, caller);
  }

  void everyWindowAndPopupIsDrawnWholeOnce() {
    AppFiles files;
    files.write("tools.txt", "rake\n");
    fs::create_directories(files.folder / "shed");
    g_textures = {};
    AppRig rig(files);
    PipeTimer timer;
    WakeWatch watch([&] { rig.app->repaintAfterWake(); }, timer.calls());

    atRest(rig, watch);
    TEST_CHECK(g_textures.made > 0 && g_textures.uploads > 0); // the counts see what the program loads
    wakes(rig, watch, timer, 1);
    auto* const first = rig.page().boundSurface()->wlSurface();
    rig.app->show(
        {.kind = FileManagerRequest::Kind::Folders, .locations = {Location::fromPath(files.folder / "shed")}}
    );
    rig.app->focus(first, true);
    wakes(rig, watch, timer, 2);

    // A menu and the submenu beside it.
    rig.choose("tools.txt");
    rig.key(XKB_KEY_Menu);
    rig.until([&] { return rig.context().popupSurface() != nullptr; });
    wakes(rig, watch, timer, 3);
    bool submenu = false;
    for (int row = 0; row < 30 && !submenu; ++row) {
      rig.key(XKB_KEY_Down);
      atRest(rig, watch);
      rig.key(XKB_KEY_Right);
      g_swaps.clear();
      run(rig, watch, 300ms);
      submenu = std::ranges::any_of(g_swaps, [](const auto& each) { return each.second.whole != 0; });
    }
    TEST_CHECK(submenu);
    wakes(rig, watch, timer, 4);
    rig.key(XKB_KEY_Escape); // the submenu
    rig.frames();
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return !rig.page().popup(); });

    // The menu of a text field.
    rig.key('l', KeyMod::Ctrl);
    rig.frames();
    Node* top = rig.page().root(); // the location field is in the window around the page
    while (top->parent() != nullptr) {
      top = top->parent();
    }
    const auto* const field = AppRig::find<Input>(top);
    TEST_CHECK(field != nullptr);
    const auto at = sceneRect(*field);
    rig.press(at.x + 20, at.y + at.height / 2, false, BTN_RIGHT);
    rig.until([&] { return rig.page().popup(); });
    wakes(rig, watch, timer, 3, true);
  }
} // namespace

int main() {
  theKernelTimerWaitsForTheClockToBeSet();
  eachSettingOfTheClockIsToldOnce();
  withoutATimerNothingIsPolled();
  everyWindowAndPopupIsDrawnWholeOnce();
  std::println("wake checks passed");
  return 0;
}
