// Drawing only what changed must show the pixels a full redraw shows. Random scenes go through random changes; each
// frame is drawn through RenderContext into a chain of buffers that keep their old pixels, and again in full, and
// the two are compared byte for byte.

#include "gl_test_context.h"
#include "render/backend/render_backend.h"
#include "render/core/texture_manager.h"
#include "render/frame_history.h"
#include "render/render_context.h"
#include "render/render_target.h"
#include "render/scene/custom_draw_node.h"
#include "render/scene/glyph_node.h"
#include "render/scene/image_node.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "render/scene/ring_node.h"
#include "render/scene/spinner_node.h"
#include "render/scene/text_node.h"
#include "test_check.h"
#include "ui/controls/glyph_atlas.h"
#include "ui/controls/glyph_batch_node.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <functional>
#include <glib.h>
#include <limits>
#include <memory>
#include <optional>
#include <print>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
  using Pixels = std::vector<std::uint8_t>; // RGBA, bottom row first

  constexpr RenderScissor whole(std::uint32_t width, std::uint32_t height) {
    return {.x = 0, .y = 0, .width = static_cast<std::int32_t>(width), .height = static_cast<std::int32_t>(height)};
  }

  bool covers(const RenderScissor& outer, const RenderScissor& inner) {
    return outer.x <= inner.x
        && outer.y <= inner.y
        && outer.x + outer.width >= inner.x + inner.width
        && outer.y + outer.height >= inner.y + inner.height;
  }

  RoundedRectStyle filled(Color fill) {
    RoundedRectStyle style;
    style.fill = fill;
    return style;
  }

  Pixels readPixels(std::uint32_t width, std::uint32_t height) {
    Pixels pixels(static_cast<std::size_t>(width) * height * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(
        0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data()
    );
    return pixels;
  }

  // Stands in for a window: buffers that come back in any order with the pixels of the frame they last showed, and a
  // screen that takes from a presented buffer only what the frame says it changed.
  class FakeWindow final : public RenderSurfaceTarget {
  public:
    struct Buffer {
      std::unique_ptr<RenderFramebuffer> framebuffer;
      std::uint64_t shown = 0; // the present that last used it; 0 for never
    };

    void resize(std::uint32_t width, std::uint32_t height) override {
      if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        m_buffers.clear();
      }
    }
    void destroy() override { m_buffers.clear(); }
    bool isReady() const noexcept override { return true; }

    // Takes the buffer to draw into. At most four exist, as in Mesa's Wayland window.
    void acquire(RenderBackend& backend, std::mt19937& random) {
      constexpr std::size_t kMost = 4;
      const bool fresh = m_buffers.empty() || (m_buffers.size() < kMost && random() % 40 == 0);
      if (fresh) {
        m_buffers.push_back({backend.createFramebuffer(m_width, m_height), 0});
        TEST_CHECK(m_buffers.back().framebuffer != nullptr);
        m_current = m_buffers.size() - 1;
      } else {
        m_current = random() % m_buffers.size();
      }
      auto& buffer = m_buffers[m_current];
      backend.bindFramebuffer(*buffer.framebuffer);
      if (fresh || random() % 50 == 0) {
        // Content the driver does not vouch for.
        buffer.shown = 0;
        backend.setFrameClip(std::nullopt);
        backend.clear(rgba(0.9F, 0.1F, 0.7F, 1.0F));
      }
    }
    int age() const {
      return m_buffers[m_current].shown == 0 ? 0 : static_cast<int>(m_presents + 1 - m_buffers[m_current].shown);
    }

    void present(std::span<const RenderScissor> changed) {
      m_drawn = readPixels(m_width, m_height);
      const auto everything = whole(m_width, m_height);
      if (changed.empty() || m_screen.size() != m_drawn.size()) {
        TEST_CHECK(changed.empty());
        changed = {&everything, 1};
        m_screen.resize(m_drawn.size());
      }
      const std::size_t stride = static_cast<std::size_t>(m_width) * 4;
      for (const auto& r : changed) {
        TEST_CHECK(r.x >= 0 && r.y >= 0 && r.width > 0 && r.height > 0);
        TEST_CHECK(r.x + r.width <= everything.width && r.y + r.height <= everything.height);
        for (auto y = static_cast<std::size_t>(r.y); y < static_cast<std::size_t>(r.y + r.height); ++y) {
          const auto from = y * stride + static_cast<std::size_t>(r.x) * 4;
          std::memcpy(m_screen.data() + from, m_drawn.data() + from, static_cast<std::size_t>(r.width) * 4);
        }
      }
      m_changedPixels = 0;
      for (const auto& r : changed) {
        m_changedPixels += r.width * r.height;
      }
      m_buffers[m_current].shown = ++m_presents;
    }

    // The graphics memory of every buffer goes, as after a suspend; the driver still tells their ages.
    void loseContents(RenderBackend& backend) {
      backend.setFrameClip(std::nullopt);
      for (const auto& buffer : m_buffers) {
        backend.bindFramebuffer(*buffer.framebuffer);
        backend.clear(rgba(0.1F, 0.9F, 0.2F, 1.0F));
      }
      std::ranges::fill(m_screen, std::uint8_t{33});
    }

    const Pixels& drawn() const { return m_drawn; }
    const Pixels& screen() const { return m_screen; }
    std::uint64_t presents() const { return m_presents; }
    // Of the last present.
    int changedPixels() const { return m_changedPixels; }

  private:
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    std::vector<Buffer> m_buffers;
    std::size_t m_current = 0;
    std::uint64_t m_presents = 0;
    int m_changedPixels = 0;
    Pixels m_drawn;
    Pixels m_screen;
  };

  // The toolkit's backend with FakeWindow in place of EGL's window surface.
  class WindowlessBackend final : public RenderBackend {
  public:
    explicit WindowlessBackend(std::mt19937& random) : m_gles(createDefaultRenderBackend()), m_random(random) {
      // The backend expects a new context; the tests share one.
      glDisable(GL_SCISSOR_TEST);
      glDisable(GL_BLEND);
    }
    ~WindowlessBackend() override { destroyExtensions(); }

    // Whether bufferAge() answers, as with and without EGL_EXT_buffer_age.
    bool tellsAge = true;
    // Whether the next present fails.
    bool failPresent = false;
    // Whether the next present shows a buffer of an earlier size, which leaves nothing right on the screen.
    bool oldSize = false;
    // How many of the next frames cannot begin, as when the compositor took the window's surface away.
    int failBegins = 0;
    // Whether the context is lost, so that nothing makes it current.
    bool lost = false;
    int clippedFrames = 0;

    void initialize(GlSharedContext& /*shared*/) override {}
    void cleanup() override {
      destroyExtensions();
      m_gles->cleanup();
    }
    bool makeCurrent(RenderTarget& /*target*/) override { return true; }
    bool makeCurrentNoSurface() override { return !lost; }
    bool beginFrame(RenderTarget& target) override {
      if (failBegins > 0) {
        --failBegins;
        return false;
      }
      window(target).acquire(*m_gles, m_random);
      m_gles->setViewport(target.bufferWidth(), target.bufferHeight());
      m_gles->setBlendMode(RenderBlendMode::PremultipliedAlpha);
      m_gles->setFrameClip(std::nullopt);
      m_clipped = false;
      return true;
    }
    int bufferAge(RenderTarget& target) override { return tellsAge ? window(target).age() : 0; }
    PresentResult endFrame(RenderTarget& target, std::span<const RenderScissor> changed) override {
      clippedFrames += m_clipped ? 1 : 0;
      if (std::exchange(failPresent, false)) {
        return PresentResult::Failed;
      }
      if (std::exchange(oldSize, false)) {
        window(target).loseContents(*m_gles);
        return PresentResult::OldSize;
      }
      window(target).present(changed);
      return PresentResult::Presented;
    }
    RenderGraphicsResetStatus graphicsResetStatus() override { return RenderGraphicsResetStatus::NoError; }
    void invalidateGpuResources() override { m_gles->invalidateGpuResources(); }
    void abandonAfterGraphicsReset() noexcept override {}
    std::unique_ptr<RenderSurfaceTarget> createSurfaceTarget(wl_surface* /*surface*/) override {
      return std::make_unique<FakeWindow>();
    }
    std::unique_ptr<RenderFramebuffer> createFramebuffer(std::uint32_t width, std::uint32_t height) override {
      return m_gles->createFramebuffer(width, height);
    }
    void bindFramebuffer(const RenderFramebuffer& framebuffer) override { m_gles->bindFramebuffer(framebuffer); }
    void bindDefaultFramebuffer() override { m_gles->bindDefaultFramebuffer(); }
    void setViewport(std::uint32_t width, std::uint32_t height) override { m_gles->setViewport(width, height); }
    void clear(Color color) override { m_gles->clear(color); }
    void setBlendMode(RenderBlendMode mode) override { m_gles->setBlendMode(mode); }
    int maxTextureSize() override { return m_gles->maxTextureSize(); }
    void setScissor(RenderScissor scissor) override { m_gles->setScissor(scissor); }
    void disableScissor() override { m_gles->disableScissor(); }
    void setFrameClip(const std::optional<RenderScissor>& clip) override {
      m_clipped = m_clipped || clip.has_value();
      m_gles->setFrameClip(clip);
    }
    void setRecording(FrameRecording* recording) override { m_gles->setRecording(recording); }
    void drawRect(float sw, float sh, float w, float h, const RoundedRectStyle& style, const Mat3& transform) override {
      m_gles->drawRect(sw, sh, w, h, style, transform);
    }
    void drawImage(const RenderImageDraw& draw) override { m_gles->drawImage(draw); }
    void drawGlyph(const RenderGlyphDraw& draw) override { m_gles->drawGlyph(draw); }
    void drawSpinner(float sw, float sh, float w, float h, const SpinnerStyle& style, const Mat3& transform) override {
      m_gles->drawSpinner(sw, sh, w, h, style, transform);
    }
    void drawFullscreenTexture(TextureId texture, bool flipY) override {
      m_gles->drawFullscreenTexture(texture, flipY);
    }
    void drawFullscreenTint(Color color) override { m_gles->drawFullscreenTint(color); }
    void drawFramebufferBlur(
        TextureId texture, std::uint32_t width, std::uint32_t height, float x, float y, float radius
    ) override {
      m_gles->drawFramebufferBlur(texture, width, height, x, y, radius);
    }
    TextureManager& textureManager() override { return m_gles->textureManager(); }

    static FakeWindow& window(RenderTarget& target) { return static_cast<FakeWindow&>(*target.surfaceTarget()); }

  private:
    std::unique_ptr<RenderBackend> m_gles;
    std::mt19937& m_random;
    bool m_clipped = false;
  };

  // Paints two overlapping bars that reach past its own box.
  class Bars final : public CustomDrawNode {
  public:
    enum class Tells : std::uint8_t { Nothing, Revision, Primitives };
    explicit Bars(Tells tells) : m_tells(tells) { setColor({}); }

    void setColor(Color color) {
      m_color = color;
      if (m_tells == Tells::Revision) {
        notePaintChanged();
      }
      markPaintDirty();
    }
    bool drawsPrimitivesOnly() const noexcept override { return m_tells == Tells::Primitives; }
    void draw(RenderBackend& backend, const CustomDrawContext& c) const override {
      if (m_tells == Tells::Nothing) {
        backend.disableScissor(); // paint nothing is known about may leave its clip
      }
      const auto style = filled(rgba(m_color.r, m_color.g, m_color.b, m_color.a * c.opacity));
      backend.drawRect(
          c.surfaceWidth, c.surfaceHeight, c.width * 1.5F, 7.0F, style, c.transform * Mat3::translation(-6.0F, 3.0F)
      );
      backend.drawRect(
          c.surfaceWidth, c.surfaceHeight, 7.0F, c.height * 1.5F, style, c.transform * Mat3::translation(3.0F, -6.0F)
      );
    }

  private:
    Tells m_tells;
    Color m_color;
  };

  class Scene {
  public:
    Scene(std::mt19937& random, RenderBackend& backend) : m_random(random), m_textures(backend.textureManager()) {
      for (auto& texture : m_images) {
        texture = upload();
      }
      for (int i = 0; i < 14; ++i) {
        add();
      }
    }
    ~Scene() {
      for (auto& texture : m_images) {
        m_textures.unload(texture);
      }
    }
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    Node& root() { return m_root; }
    Node* overlay() { return m_showOverlay ? &m_overlay : nullptr; }

    void change() {
      switch (below(24)) {
      case 0:
      case 1:
      case 2:
        add();
        break;
      case 7:
        remove();
        break;
      case 3:
        replaceTexture();
        break;
      case 4:
        updateTexture();
        break;
      case 5:
        m_showOverlay = !m_showOverlay;
        break;
      case 6:
        move();
        break;
      default:
        if (auto* node = pick(); node != nullptr) {
          alter(*node);
        }
        break;
      }
    }

  private:
    std::uint32_t below(std::uint32_t limit) { return static_cast<std::uint32_t>(m_random() % limit); }
    float between(float low, float high) { return low + (high - low) * static_cast<float>(below(10001)) / 10000.0F; }
    // Half of the lengths are whole, so edges on and off the pixel grid both occur.
    float length(float low, float high) {
      const float value = between(low, high);
      return below(2) == 0 ? std::round(value) : value;
    }
    Color color() {
      return rgba(between(0, 1), between(0, 1), between(0, 1), below(3) == 0 ? 1.0F : between(0.2F, 1.0F));
    }

    std::vector<std::uint8_t> noise(int width, int height) {
      std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
      for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = i % 4 == 3 ? 255 : static_cast<std::uint8_t>(m_random());
      }
      return pixels;
    }
    TextureHandle upload() {
      const auto pixels = noise(8, 8);
      const auto handle = m_textures.loadFromPixels(pixels.data(), 8, 8, TextureDataFormat::Rgba);
      TEST_CHECK(handle.valid());
      return handle;
    }

    // Deletes a texture and uploads another, which mostly gets the same name.
    void replaceTexture() {
      const auto at = below(static_cast<std::uint32_t>(m_images.size()));
      const auto old = m_images[at].id;
      m_textures.unload(m_images[at]);
      m_images[at] = upload();
      forEach(m_root, [&](Node& node) {
        if (node.type() == NodeType::Image && static_cast<ImageNode&>(node).textureId() == old) {
          static_cast<ImageNode&>(node).setTextureId(m_images[at].id);
        }
      });
    }
    void updateTexture() {
      const auto pixels = noise(3, 3);
      auto& texture = m_images[below(static_cast<std::uint32_t>(m_images.size()))];
      TEST_CHECK(m_textures.updateSubImage(texture, pixels.data(), 2, 2, 3, 3, TextureDataFormat::Rgba));
    }

    template <typename F> static void forEach(Node& node, const F& visit) {
      visit(node);
      for (const auto& child : node.children()) {
        forEach(*child, visit);
      }
    }
    std::vector<Node*> nodes() {
      std::vector<Node*> all;
      for (Node* root : {&m_root, &m_overlay}) {
        forEach(*root, [&](Node& node) {
          if (&node != &m_root && &node != &m_overlay) {
            all.push_back(&node);
          }
        });
      }
      return all;
    }
    Node* pick() {
      const auto all = nodes();
      return all.empty() ? nullptr : all[below(static_cast<std::uint32_t>(all.size()))];
    }
    Node& parentForNew() {
      auto* node = pick();
      if (node == nullptr || below(2) == 0 || node->type() == NodeType::RenderProxy) {
        return below(6) == 0 ? m_overlay : m_root;
      }
      return *node;
    }

    std::unique_ptr<Node> make() {
      switch (below(13)) {
      case 0:
      case 1:
      case 2:
        return std::make_unique<RectNode>();
      case 3:
      case 4:
        return std::make_unique<TextNode>();
      case 5:
        return std::make_unique<GlyphNode>();
      case 6:
      case 7:
        return std::make_unique<ImageNode>();
      case 8:
        return std::make_unique<SpinnerNode>();
      case 9:
        return std::make_unique<RingNode>();
      case 10:
        return std::make_unique<Bars>(
            below(12) == 0      ? Bars::Tells::Nothing
                : below(2) == 0 ? Bars::Tells::Revision
                                : Bars::Tells::Primitives
        );
      case 11:
        return std::make_unique<RenderProxyNode>();
      default: {
        auto group = std::make_unique<Node>();
        group->setClipChildren(true);
        return group;
      }
      }
    }
    void add() {
      if (nodes().size() > 40) {
        return;
      }
      auto node = make();
      node->setPosition(length(-20, 200), length(-20, 140));
      node->setSize(length(1, 90), length(1, 70));
      dress(*node);
      Node& parent = parentForNew();
      parent.insertChildAt(below(static_cast<std::uint32_t>(parent.children().size() + 1)), std::move(node));
    }
    // A proxy keeps a plain pointer to its source.
    void dropProxies(const Node& gone) {
      forEach(const_cast<Node&>(gone), [&](Node& inside) {
        for (Node* root : {&m_root, &m_overlay}) {
          forEach(*root, [&](Node& node) {
            if (node.type() == NodeType::RenderProxy && static_cast<RenderProxyNode&>(node).source() == &inside) {
              static_cast<RenderProxyNode&>(node).setSource(nullptr);
            }
          });
        }
      });
    }
    void remove() {
      if (auto* node = pick(); node != nullptr) {
        dropProxies(*node);
        TEST_CHECK(node->parent()->removeChild(node) != nullptr);
      }
    }
    // To another place among its siblings.
    void move() {
      if (auto* node = pick(); node != nullptr) {
        Node* parent = node->parent();
        auto taken = parent->removeChild(node);
        parent->insertChildAt(below(static_cast<std::uint32_t>(parent->children().size() + 1)), std::move(taken));
      }
    }

    void alter(Node& node) {
      switch (below(12)) {
      case 0:
      case 1:
        node.setPosition(length(-20, 200), length(-20, 140));
        break;
      case 2:
        node.setTranslate(length(-9, 9), length(-9, 9));
        break;
      case 3:
        node.setSize(length(1, 90), length(1, 70));
        break;
      case 4:
        node.setRotation(below(2) == 0 ? 0.0F : between(-3, 3));
        break;
      case 5:
        node.setScale(below(2) == 0 ? 1.0F : between(0.3F, 1.8F), below(2) == 0 ? 1.0F : between(0.3F, 1.8F));
        break;
      case 6:
        node.setOpacity(below(2) == 0 ? 1.0F : between(0, 1));
        break;
      case 7:
        node.setVisible(!node.visible());
        break;
      case 8:
        node.setZIndex(static_cast<std::int32_t>(below(3)) - 1);
        break;
      case 9:
        node.setClipChildren(!node.clipChildren());
        break;
      default:
        dress(node);
        break;
      }
    }

    void dressRect(RectNode& node) {
      auto style = filled(color());
      style.border = color();
      style.radius = below(2) == 0 ? 0.0F : between(0, 20);
      style.borderWidth = below(2) == 0 ? 0.0F : length(1, 5);
      style.softness = below(3) == 0 ? between(1, 14) : 1.0F;
      style.outerShadow = below(5) == 0;
      style.shadowCutoutOffsetX = between(-4, 4);
      style.shadowCutoutOffsetY = between(-4, 4);
      style.invertFill = below(12) == 0;
      if (below(5) == 0) {
        style.fillMode = FillMode::LinearGradient;
        style.gradientStops = {{{0.0F, color()}, {0.3F, color()}, {0.6F, color()}, {1.0F, color()}}};
      }
      node.setStyle(style);
    }
    void dress(Node& node) {
      static constexpr std::array<const char*, 6> kTexts{"fern", "Oak and ash", "moss\nivy",
                                                         "A",    "gjpqy",       "rose garden"};
      switch (node.type()) {
      case NodeType::Rect:
        dressRect(static_cast<RectNode&>(node));
        break;
      case NodeType::Text: {
        auto& text = static_cast<TextNode&>(node);
        text.setText(kTexts[below(kTexts.size())]);
        text.setFontSize(length(8, 26));
        text.setColor(color());
        if (below(3) == 0) {
          text.setShadow(color(), length(-5, 5), length(-5, 5));
        }
        break;
      }
      case NodeType::Glyph: {
        auto& glyph = static_cast<GlyphNode&>(node);
        glyph.setCodepoint(U'\uEA00' + below(200));
        glyph.setFontSize(length(8, 40));
        glyph.setColor(color());
        break;
      }
      case NodeType::Image: {
        auto& image = static_cast<ImageNode&>(node);
        image.setTextureId(m_images[below(static_cast<std::uint32_t>(m_images.size()))].id);
        image.setRadius(below(2) == 0 ? 0.0F : between(0, 12));
        image.setSaturation(below(2) == 0 ? 1.0F : between(0, 1));
        image.setBorder(color(), below(2) == 0 ? 0.0F : length(1, 4));
        break;
      }
      case NodeType::Spinner:
        static_cast<SpinnerNode&>(node).setColor(color());
        static_cast<SpinnerNode&>(node).setThickness(between(1, 6));
        break;
      case NodeType::CustomDraw:
        if (auto* ring = dynamic_cast<RingNode*>(&node); ring != nullptr) {
          ring->setStyle({.fill = color(), .track = color(), .thickness = between(1, 6), .progress = between(0, 1)});
        } else {
          static_cast<Bars&>(node).setColor(color());
        }
        break;
      case NodeType::RenderProxy: {
        // A source that holds a proxy could make two proxies draw each other without end.
        auto* source = pick();
        bool holdsProxy = false;
        if (source != nullptr) {
          forEach(*source, [&](Node& inside) { holdsProxy = holdsProxy || inside.type() == NodeType::RenderProxy; });
        }
        static_cast<RenderProxyNode&>(node).setSource(holdsProxy ? nullptr : source);
        break;
      }
      case NodeType::Base:
        break;
      }
      // What was once a proxy's source can have gained a proxy among its children since.
      forEach(m_root, [&](Node& other) { checkProxy(other); });
      forEach(m_overlay, [&](Node& other) { checkProxy(other); });
    }
    static void checkProxy(Node& node) {
      if (node.type() != NodeType::RenderProxy || static_cast<RenderProxyNode&>(node).source() == nullptr) {
        return;
      }
      bool holdsProxy = false;
      forEach(const_cast<Node&>(*static_cast<RenderProxyNode&>(node).source()), [&](Node& inside) {
        holdsProxy = holdsProxy || inside.type() == NodeType::RenderProxy;
      });
      if (holdsProxy) {
        static_cast<RenderProxyNode&>(node).setSource(nullptr);
      }
    }

    std::mt19937& m_random;
    TextureManager& m_textures;
    std::array<TextureHandle, 4> m_images;
    Node m_root;
    Node m_overlay;
    bool m_showOverlay = true;
  };

  void setSize(RenderTarget& target, std::uint32_t width, std::uint32_t height, float scale) {
    target.setContentScale(scale);
    target.setLogicalSize(width, height);
    target.resize(
        static_cast<std::uint32_t>(std::lround(static_cast<float>(width) * scale)),
        static_cast<std::uint32_t>(std::lround(static_cast<float>(height) * scale))
    );
  }

  void checkSame(const Pixels& shown, const Pixels& expected, std::uint32_t width, const char* what, int step) {
    TEST_CHECK(shown.size() == expected.size());
    const auto differs = std::ranges::mismatch(shown, expected);
    if (differs.in1 == shown.end()) {
      return;
    }
    const auto pixel = static_cast<std::size_t>(differs.in1 - shown.begin()) / 4;
    std::println(
        stderr, "step {}: {} differs from the full redraw, first at x {} y {} from the bottom left", step, what,
        pixel % width, pixel / width
    );
    std::exit(EXIT_FAILURE);
  }

  struct Counts {
    int unchanged = 0;
    int presented = 0;
    int clipped = 0;
  };

  Counts runSequence(std::uint32_t seed, int steps, bool tellsAge) {
    std::mt19937 random(seed);
    auto owned = std::make_unique<WindowlessBackend>(random);
    auto& backend = *owned;
    backend.tellsAge = tellsAge;
    RenderContext context;
    context.initialize(std::move(owned));
    context.setFullRedraw(false);
    RenderTarget target;
    RenderTarget reference;
    target.create(nullptr, context);
    reference.create(nullptr, context);
    setSize(target, 200, 140, 1.0F);
    Counts counts;
    {
      Scene scene(random, backend);
      for (int step = 0; step < steps; ++step) {
        const auto event = random() % 100;
        if (event == 0) {
          constexpr std::array kScales{1.0F, 1.25F, 1.5F, 1.75F, 2.0F, 1.1F};
          setSize(
              target, 160 + static_cast<std::uint32_t>(random() % 60), 120 + static_cast<std::uint32_t>(random() % 40),
              kScales[random() % kScales.size()]
          );
        } else if (event == 1) {
          WindowlessBackend::window(target).loseContents(backend);
          context.invalidateGlyphTexturesNextFrame();
        } else if (event == 2) {
          target.setTextScale(random() % 2 == 0 ? 1.0F : 1.3F);
        } else if (event == 3) {
          backend.failPresent = true;
        } else if (event == 4) {
          backend.oldSize = true;
        } else if (event == 5) {
          backend.failBegins = 1;
        }
        for (auto changes = random() % 4; changes > 0; --changes) {
          scene.change();
        }

        const bool fails = backend.failPresent || backend.failBegins > 0;
        const bool old = backend.oldSize;
        const int clippedBefore = backend.clippedFrames;
        const auto presentsBefore = WindowlessBackend::window(target).presents();
        const auto frame = context.renderScene(target, &scene.root(), scene.overlay());
        const auto presents = WindowlessBackend::window(target).presents() - presentsBefore;
        counts.clipped += backend.clippedFrames - clippedBefore;
        backend.failPresent = false;
        backend.oldSize = false;
        backend.failBegins = 0;
        if (frame == SceneFrame::Skipped || frame == SceneFrame::OldSize) {
          TEST_CHECK(frame == SceneFrame::Skipped ? fails : old);
          continue;
        }
        TEST_CHECK(presents == (frame == SceneFrame::Presented ? 1U : 0U));
        (frame == SceneFrame::Presented ? counts.presented : counts.unchanged) += 1;

        setSize(reference, target.logicalWidth(), target.logicalHeight(), target.contentScale());
        reference.setTextScale(target.textScale());
        context.setFullRedraw(true);
        TEST_CHECK(context.renderScene(reference, &scene.root(), scene.overlay()) == SceneFrame::Presented);
        context.setFullRedraw(false);
        const auto& expected = WindowlessBackend::window(reference).drawn();
        if (frame == SceneFrame::Presented) {
          checkSame(WindowlessBackend::window(target).drawn(), expected, target.bufferWidth(), "the buffer", step);
        }
        checkSame(WindowlessBackend::window(target).screen(), expected, target.bufferWidth(), "the screen", step);
      }
    }
    target.destroy();
    reference.destroy();
    TEST_CHECK(glGetError() == GL_NO_ERROR);
    return counts;
  }

  void randomScenesMatchFullRedraws(int sequences, int steps) {
    Counts all;
    for (int i = 0; i < sequences; ++i) {
      const auto seed = 9100U + static_cast<std::uint32_t>(i);
      std::println("sequence with seed {}", seed);
      const auto counts = runSequence(seed, steps, true);
      all.unchanged += counts.unchanged;
      all.presented += counts.presented;
      all.clipped += counts.clipped;
    }
    std::println("{} frames in part, {} in all, {} not needed", all.clipped, all.presented, all.unchanged);
    // The comparison says nothing unless many frames were drawn in part.
    TEST_CHECK(all.clipped * 3 > all.presented);
    TEST_CHECK(all.unchanged > 0);

    const auto ageless = runSequence(77, steps, false);
    TEST_CHECK(ageless.clipped == 0);
    TEST_CHECK(ageless.presented > 0);
  }

  // A region never loses a pixel it was given, whatever it joins.
  void regionsKeepWhatWasAdded() {
    std::mt19937 random(5);
    for (int round = 0; round < 300; ++round) {
      PixelRegion region;
      std::vector<RenderScissor> added;
      for (int i = 0; i < 40; ++i) {
        const auto one = [&](std::uint32_t limit) { return static_cast<std::int32_t>(random() % limit); };
        const RenderScissor rect{.x = one(900), .y = one(900), .width = one(60), .height = one(60)};
        region.add(rect);
        added.push_back(rect);
        TEST_CHECK(region.rects().size() <= PixelRegion::kMaxRects);
      }
      for (const auto& rect : added) {
        if (rect.width == 0 || rect.height == 0) {
          continue;
        }
        TEST_CHECK(std::ranges::any_of(region.rects(), [&](const RenderScissor& r) { return covers(r, rect); }));
      }
    }
  }

  // A target drawn in part and one drawn whole, for a scene the test changes itself.
  class Stage {
  public:
    Stage(std::uint32_t width, std::uint32_t height, float scale) : m_random(3) {
      auto owned = std::make_unique<WindowlessBackend>(m_random);
      backend = owned.get();
      context.initialize(std::move(owned));
      for (auto* each : {&target, &m_reference}) {
        each->create(nullptr, context);
        setSize(*each, width, height, scale);
      }
    }
    ~Stage() {
      target.destroy();
      m_reference.destroy();
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    TextureManager& textures() { return backend->textureManager(); }
    SceneFrame render() {
      context.setFullRedraw(false);
      return context.renderScene(target, &root);
    }
    // Draws the scene both ways and compares the screens.
    SceneFrame check(const char* what, int step = 0) {
      const auto frame = render();
      setSize(m_reference, target.logicalWidth(), target.logicalHeight(), target.contentScale());
      context.setFullRedraw(true);
      TEST_CHECK(context.renderScene(m_reference, &root) == SceneFrame::Presented);
      context.setFullRedraw(false);
      checkSame(
          WindowlessBackend::window(target).screen(), WindowlessBackend::window(m_reference).screen(),
          target.bufferWidth(), what, step
      );
      return frame;
    }
    // Until every buffer shows the scene, so that the next frame is drawn in part.
    void settle(const char* what) {
      TEST_CHECK(check(what) == SceneFrame::Presented);
      TEST_CHECK(check(what) == SceneFrame::Unchanged);
    }
    RectNode& addRect(float x, float y, float width, float height, Color color) {
      auto node = std::make_unique<RectNode>();
      node->setPosition(x, y);
      node->setSize(width, height);
      node->setStyle(filled(color));
      auto& added = *node;
      root.addChild(std::move(node));
      return added;
    }
    ImageNode& addImage(float x, float y, TextureId texture) {
      auto node = std::make_unique<ImageNode>();
      node->setPosition(x, y);
      node->setSize(40.0F, 40.0F);
      node->setTextureId(texture);
      auto& added = *node;
      root.addChild(std::move(node));
      return added;
    }

  private:
    std::mt19937 m_random;

  public:
    WindowlessBackend* backend = nullptr;
    RenderContext context;
    RenderTarget target;
    Node root;

  private:
    RenderTarget m_reference;
  };

  const Color kRed = rgba(0.9F, 0.2F, 0.1F, 1.0F);
  const Color kBlue = rgba(0.1F, 0.2F, 0.9F, 1.0F);

  // Paints with the backend only, whatever `paint` says.
  class Painter final : public CustomDrawNode {
  public:
    using Paint = std::function<void(RenderBackend&, const CustomDrawContext&)>;
    explicit Painter(Paint paint) : m_paint(std::move(paint)) {}
    bool drawsPrimitivesOnly() const noexcept override { return true; }
    void draw(RenderBackend& backend, const CustomDrawContext& context) const override { m_paint(backend, context); }

  private:
    Paint m_paint;
  };

  std::vector<std::uint8_t> solid(int width, int height, std::uint8_t value) {
    return std::vector<std::uint8_t>(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, value);
  }

  // Paint that says nothing about itself may land anywhere, so its frames are drawn whole.
  void unknownPaintRedrawsEverything() {
    Stage stage(200, 200, 1.0F);
    auto group = std::make_unique<Node>();
    group->setPosition(60.0F, 60.0F);
    group->setSize(10.0F, 10.0F);
    group->setClipChildren(true);
    auto bars = std::make_unique<Bars>(Bars::Tells::Nothing);
    bars->setSize(80.0F, 80.0F);
    auto* paint = bars.get();
    group->addChild(std::move(bars));
    stage.root.addChild(std::move(group));
    for (int step = 0; step < 6; ++step) {
      paint->setColor(rgba(0.2F, static_cast<float>(step) * 0.15F, 0.4F, 1.0F));
      TEST_CHECK(stage.check("the screen", step) == SceneFrame::Presented);
    }
    TEST_CHECK(stage.backend->clippedFrames == 0);
  }

  // A texture's pixels can change while the nodes that show it stay the same.
  void changedTexturesAreDrawnAgain() {
    Stage stage(200, 100, 1.0F);
    auto& textures = stage.textures();
    const auto draw = [&](const char* what) { TEST_CHECK(stage.check(what) == SceneFrame::Presented); };

    // Drawn into as a framebuffer.
    const auto offscreen = stage.backend->createFramebuffer(16, 16);
    TEST_CHECK(offscreen != nullptr);
    const auto paint = [&](Color color) {
      stage.backend->bindFramebuffer(*offscreen);
      stage.backend->clear(color);
      stage.backend->bindDefaultFramebuffer();
    };
    paint(kRed);
    stage.addImage(5.0F, 5.0F, offscreen->colorTexture());
    draw("a framebuffer's texture");
    paint(kBlue);
    draw("a framebuffer's texture, drawn into again");

    // Drawn as a glyph, and changed in place.
    auto glyph = textures.loadFromPixels(solid(8, 8, 90).data(), 8, 8, TextureDataFormat::Rgba);
    auto painter = std::make_unique<Painter>([&](RenderBackend& backend, const CustomDrawContext& c) {
      RenderGlyphDraw one;
      one.texture = glyph.id;
      one.surfaceWidth = c.surfaceWidth;
      one.surfaceHeight = c.surfaceHeight;
      one.width = 30.0F;
      one.height = 30.0F;
      one.transform = c.transform;
      backend.drawGlyph(one);
    });
    painter->setPosition(50.0F, 5.0F);
    painter->setSize(30.0F, 30.0F);
    stage.root.addChild(std::move(painter));
    draw("a glyph's texture");
    TEST_CHECK(stage.render() == SceneFrame::Unchanged);
    TEST_CHECK(textures.updateSubImage(glyph, solid(8, 8, 200).data(), 0, 0, 8, 8, TextureDataFormat::Rgba));
    draw("a glyph's texture, changed in place");

    // A texture nobody tells the changes of, under a name whose changes were told while it was another texture.
    auto gone = textures.loadFromPixels(solid(8, 8, 60).data(), 8, 8, TextureDataFormat::Rgba);
    const auto name = gone.id;
    textures.unload(gone);
    GLuint raw = 0;
    glGenTextures(1, &raw);
    TEST_CHECK(TextureId{raw} == name);
    const auto fill = [&](std::uint8_t value) {
      glBindTexture(GL_TEXTURE_2D, raw);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, solid(8, 8, value).data());
    };
    fill(60);
    auto& foreign = stage.addImage(100.0F, 5.0F, TextureId{raw});
    draw("a foreign texture");
    fill(220);
    draw("a foreign texture, changed");
    TEST_CHECK(stage.root.removeChild(&foreign) != nullptr);
    TEST_CHECK(textures.updateSubImage(glyph, solid(8, 8, 120).data(), 0, 0, 8, 8, TextureDataFormat::Rgba));
    draw("no foreign texture");
    const auto managed = std::exchange(glyph.id, TextureId{raw});
    draw("a foreign glyph texture");
    fill(30);
    draw("a foreign glyph texture, changed");
    glyph.id = managed;
    glDeleteTextures(1, &raw);
    textures.unload(glyph);
  }

  // Lines of characters in a batch, clipped as the views that draw text clip theirs.
  struct Lines {
    Lines(Node& root, float x, float y, float width, float height) {
      auto group = std::make_unique<Node>();
      group->setPosition(x, y);
      group->setSize(width, height);
      group->setClipChildren(true);
      auto node = std::make_unique<GlyphBatchNode>();
      node->setSize(width, height);
      batch = static_cast<GlyphBatchNode*>(group->addChild(std::move(node)));
      root.addChild(std::move(group));
    }
    void fill(luciole::GlyphAtlas& atlas, std::span<const std::string> lines) {
      TEST_CHECK(atlas.ready());
      // Every character is in the atlas before the mesh begins, as after a view's last pass.
      for (const auto& line : lines) {
        for (std::size_t i = 0; i < line.size(); ++i) {
          const auto one = std::string_view(line).substr(i, 1);
          TEST_CHECK(atlas.find(one, 1) != nullptr || atlas.add(one, 1, false) != nullptr);
        }
      }
      batch->begin(atlas, 1);
      for (std::size_t row = 0; row < lines.size(); ++row) {
        for (std::size_t i = 0; i < lines[row].size(); ++i) {
          batch->addGlyph(
              *atlas.find(std::string_view(lines[row]).substr(i, 1), 1),
              static_cast<double>(i) * atlas.raster().cellWidth(),
              static_cast<double>(row) * atlas.raster().cellHeight(), kRed
          );
        }
      }
      batch->end();
    }
    GlyphBatchNode* batch = nullptr;
  };

  // A batch of characters names its paint: what changes in it is drawn again, and nothing else is.
  void batchesOfCharactersAreDrawnInPart() {
    Stage stage(300, 200, 1.0F);
    stage.addRect(0.0F, 0.0F, 300.0F, 200.0F, kBlue);
    luciole::GlyphAtlas atlas(stage.textures(), 14, 1);
    Lines text(stage.root, 10.0F, 10.0F, 180.0F, 100.0F);
    Lines caret(stage.root, 10.0F, 10.0F, 180.0F, 100.0F);
    std::vector<std::string> lines{"first row", "second row", "third row"};
    text.fill(atlas, lines);
    const auto placeCaret = [&](int column, int row) {
      TEST_CHECK(atlas.ready());
      caret.batch->begin(atlas, 1);
      caret.batch->addRect(column * atlas.raster().cellWidth(), row * atlas.raster().cellHeight(), 2, 14, kRed);
      caret.batch->end();
    };
    placeCaret(0, 0);
    stage.settle("text");
    const int before = stage.backend->clippedFrames;
    const auto changed = [&](const char* what, int step) {
      TEST_CHECK(stage.check(what, step) == SceneFrame::Presented);
      TEST_CHECK(stage.check(what, step) == SceneFrame::Unchanged);
    };
    int step = 0;
    for (const char typed : std::string_view("typed")) {
      lines[1] += typed;
      text.fill(atlas, lines);
      placeCaret(static_cast<int>(lines[1].size()), 1);
      changed("typing", step++);
    }
    for (int column = 0; column < 4; ++column) {
      placeCaret(column, 2);
      changed("a moved caret", column);
      caret.batch->setOpacity(0.0F);
      changed("a caret blinked off", column);
      caret.batch->setOpacity(1.0F);
      changed("a caret blinked on", column);
    }
    for (int i = 1; i <= 6; ++i) {
      text.batch->setPosition(0.0F, -3.5F * static_cast<float>(i));
      changed("scrolled text", i);
    }
    text.batch->clear();
    changed("no text", 0);
    TEST_CHECK(stage.backend->clippedFrames > before);
  }

  // The atlas is shared: what another view adds to it must not change what a batch filled before shows, unless the
  // batch is drawn again.
  void sharedAtlasChangesAreDrawn() {
    Stage stage(300, 200, 1.0F);
    stage.addRect(0.0F, 0.0F, 300.0F, 200.0F, kBlue);
    luciole::GlyphAtlas atlas(stage.textures(), 96, 1);
    Lines older(stage.root, 0.0F, 0.0F, 140.0F, 180.0F);
    Lines newer(stage.root, 150.0F, 0.0F, 140.0F, 180.0F);
    auto& other = stage.addRect(280.0F, 180.0F, 10.0F, 10.0F, kRed);
    const std::array<std::string, 1> shown{"Ab"};
    const std::array<std::string, 1> others{"cd"};
    older.fill(atlas, shown);
    stage.settle("one view");
    newer.fill(atlas, others);
    TEST_CHECK(stage.check("new characters for another view") == SceneFrame::Presented);

    std::uint32_t next = 0x4E00;
    const auto addOne = [&] {
      std::array<char, 7> bytes{};
      const int length = g_unichar_to_utf8(next++, bytes.data());
      TEST_CHECK(atlas.add({bytes.data(), static_cast<std::size_t>(length)}, 2, true) != nullptr);
    };
    // Until the texture has started over in a larger one, and then in the same one.
    bool inPlace = false;
    for (int start = 0; !inPlace; ++start) {
      older.fill(atlas, shown);
      TEST_CHECK(stage.check("filled again", start) != SceneFrame::Skipped);
      const auto generation = atlas.generation();
      const auto bytes = atlas.bytes();
      while (atlas.generation() == generation) {
        addOne();
      }
      inPlace = atlas.bytes() == bytes;
      other.setSize(10.0F + static_cast<float>(start), 10.0F);
      stage.check("a texture that started over", start);
      // More characters land in the places the old mesh points at.
      for (int i = 0; i < 4; ++i) {
        addOne();
      }
      other.setSize(5.0F, 5.0F + static_cast<float>(start));
      stage.check("places used again", start);
      // All of a batch that was not filled again, not only what another change touches.
      older.batch->setOpacity(start % 2 == 0 ? 0.9F : 1.0F);
      stage.check("the old mesh drawn again", start);
    }
    // Filled again, a batch shows its characters again, until the atlas goes.
    auto own = std::make_unique<luciole::GlyphAtlas>(stage.textures(), 96, 1);
    older.fill(*own, shown);
    older.batch->setOpacity(1.0F);
    TEST_CHECK(stage.check("an atlas of its own") == SceneFrame::Presented);
    TEST_CHECK(stage.check("an atlas of its own") == SceneFrame::Unchanged);
    own.reset();
    TEST_CHECK(stage.check("an atlas that is gone") == SceneFrame::Presented);
  }

  // Drops `count` textures of `side` pixels a side while the frame that shows them is drawn, as the text caches do.
  std::unique_ptr<Painter>
  dropper(TextureManager& textures, int count, int side, std::vector<TextureId>& names, std::size_t& mostHeld, int at) {
    return std::make_unique<Painter>([&textures, &names, &mostHeld, count, side,
                                      at](RenderBackend& backend, const CustomDrawContext& c) {
      for (int i = at; i < at + count; ++i) {
        auto texture = textures.loadFromPixels(
            solid(side, side, static_cast<std::uint8_t>(40 + i * 25)).data(), side, side, TextureDataFormat::Rgba
        );
        TEST_CHECK(texture.valid());
        names.push_back(texture.id);
        RenderImageDraw image;
        image.texture = texture.id;
        image.surfaceWidth = c.surfaceWidth;
        image.surfaceHeight = c.surfaceHeight;
        image.width = 14.0F;
        image.height = 14.0F;
        image.transform = c.transform * Mat3::translation(static_cast<float>(i) * 18.0F, 0.0F);
        backend.drawImage(image);
        textures.unload(texture);
        mostHeld = std::max(mostHeld, textures.heldBytes());
      }
    });
  }

  // Textures dropped during a frame go with its end, and before it once they take much memory.
  void droppedTexturesAreDeleted() {
    std::vector<TextureId> names;
    std::size_t mostHeld = 0;
    const auto noneLeft = [&] {
      TEST_CHECK(!names.empty());
      for (const auto name : std::exchange(names, {})) {
        TEST_CHECK(glIsTexture(static_cast<GLuint>(name.value())) == GL_FALSE);
      }
    };
    {
      Stage stage(200, 100, 1.0F);
      stage.addRect(0.0F, 0.0F, 200.0F, 100.0F, kBlue);
      stage.root.addChild(dropper(stage.textures(), 3, 16, names, mostHeld, 0));
      TEST_CHECK(stage.render() == SceneFrame::Presented);
      TEST_CHECK(mostHeld == 3UL * 16 * 16 * 4);
      noneLeft();
      TEST_CHECK(stage.textures().heldBytes() == 0);
      TEST_CHECK(stage.check("dropped textures") == SceneFrame::Presented);
      names.clear(); // the comparison's own buffers may have taken a name
    }
    {
      // 80 MiB in all, over nodes with clips of their own and more content after them.
      Stage stage(200, 100, 1.5F);
      stage.addRect(0.0F, 0.0F, 200.0F, 100.0F, kBlue);
      for (int i = 0; i < 5; ++i) {
        auto clip = std::make_unique<Node>();
        clip->setPosition(10.0F, 10.0F);
        clip->setSize(80.0F, 9.0F);
        clip->setClipChildren(true);
        clip->addChild(dropper(stage.textures(), 1, 2048, names, mostHeld, i));
        stage.root.addChild(std::move(clip));
      }
      auto& last = stage.addRect(150.0F, 60.0F, 20.0F, 20.0F, kRed);
      for (int step = 0; step < 3; ++step) {
        mostHeld = 0;
        last.setPosition(150.0F, 60.0F + static_cast<float>(step));
        TEST_CHECK(stage.render() == SceneFrame::Presented);
        TEST_CHECK(mostHeld <= 48UL * 1024 * 1024);
        noneLeft();
        TEST_CHECK(stage.check("many dropped textures", step) == SceneFrame::Presented);
        names.clear();
      }
      TEST_CHECK(stage.backend->clippedFrames == 0);
      // What such a frame showed after it stopped recording is not known to the next one.
      // The surface cannot be bound when the limit is reached, nor for some of the nodes after it, the last time for
      // all five of them. What they draw meanwhile is still recorded.
      for (int fails = 1; fails <= 5; ++fails) {
        last.setPosition(150.0F, 64.0F + static_cast<float>(fails));
        stage.backend->failBegins = fails;
        TEST_CHECK(stage.check("many dropped textures, bound late", fails) == SceneFrame::Presented);
        TEST_CHECK(stage.backend->failBegins == 0);
      }
      last.setPosition(150.0F, 75.0F);
      names.clear();
      stage.backend->failBegins = 1000;
      TEST_CHECK(stage.render() == SceneFrame::Skipped);
      TEST_CHECK(stage.backend->failBegins < 999); // tried at the limit and at the end
      noneLeft();
      stage.backend->failBegins = 0;
      TEST_CHECK(stage.check("many dropped textures after a frame without them") == SceneFrame::Presented);
      names.clear();
      while (stage.root.children().size() > 1) {
        stage.root.removeChild(stage.root.children().back().get());
      }
      TEST_CHECK(stage.check("nothing after many dropped textures") == SceneFrame::Presented);
    }
    {
      Stage stage(20, 20, 1.0F);
      auto& textures = stage.textures();
      auto texture = textures.loadFromPixels(solid(8, 8, 1).data(), 8, 8, TextureDataFormat::Rgba);
      names.push_back(texture.id);
      textures.holdUnloads(true);
      textures.unload(texture);
      TEST_CHECK(glIsTexture(static_cast<GLuint>(names[0].value())) == GL_TRUE);
      textures.cleanup();
      noneLeft();
    }
  }

  // Whatever changes a window's buffers besides a frame drawn in part forgets what they showed.
  void forgottenBuffersAreDrawnWhole() {
    Stage stage(100, 100, 2.0F);
    auto& rect = stage.addRect(20.0F, 20.0F, 30.0F, 30.0F, kRed);
    stage.settle("the first scene");

    // A frame drawn whole on request, of another scene.
    rect.setStyle(filled(kBlue));
    stage.context.setFullRedraw(true);
    TEST_CHECK(stage.context.renderScene(stage.target, &stage.root) == SceneFrame::Presented);
    rect.setStyle(filled(kRed));
    TEST_CHECK(stage.check("the scene from before a full redraw") == SceneFrame::Presented);
    TEST_CHECK(stage.render() == SceneFrame::Unchanged);

    // Lost graphics memory.
    WindowlessBackend::window(stage.target).loseContents(*stage.backend);
    stage.context.invalidateGpuResourcesNextFrame();
    TEST_CHECK(stage.check("the scene after graphics memory was lost") == SceneFrame::Presented);
    TEST_CHECK(stage.render() == SceneFrame::Unchanged);

    // The same number of pixels for another logical size, and for another scale.
    setSize(stage.target, 200, 200, 1.0F);
    TEST_CHECK(stage.check("the scene at another scale") == SceneFrame::Presented);
    TEST_CHECK(stage.render() == SceneFrame::Unchanged);
    stage.target.setLogicalSize(150, 150);
    TEST_CHECK(stage.render() == SceneFrame::Presented);
    TEST_CHECK(stage.render() == SceneFrame::Unchanged);
    stage.target.setContentScale(1.5F);
    TEST_CHECK(stage.render() == SceneFrame::Presented);
    TEST_CHECK(WindowlessBackend::window(stage.target).changedPixels() == 200 * 200);

    // Another window surface for the same target.
    TEST_CHECK(stage.render() == SceneFrame::Unchanged);
    stage.target.destroy();
    stage.target.create(nullptr, stage.context);
    setSize(stage.target, 100, 100, 2.0F);
    TEST_CHECK(stage.check("a new window surface") == SceneFrame::Presented);
    stage.target.destroy();
    stage.target.create(nullptr, stage.context);
    setSize(stage.target, 100, 100, 2.0F);
    TEST_CHECK(stage.check("a new window surface of the same size") == SceneFrame::Presented);
  }

  // A frame that could not be drawn is no reason to believe that the screen shows the scene, nor to walk it.
  void framesThatCannotBeDrawnAreSkipped() {
    Stage stage(100, 100, 1.0F);
    auto& rect = stage.addRect(20.0F, 20.0F, 30.0F, 30.0F, kRed);
    int walks = 0;
    stage.root.addChild(std::make_unique<Painter>([&walks](RenderBackend&, const CustomDrawContext&) { ++walks; }));
    stage.settle("the scene");

    rect.setStyle(filled(kBlue));
    stage.backend->failBegins = 1;
    TEST_CHECK(stage.render() == SceneFrame::Skipped);
    TEST_CHECK(stage.check("a frame after one that could not begin") == SceneFrame::Presented);

    rect.setStyle(filled(kRed));
    TEST_CHECK(stage.context.makeCurrent(stage.target));
    stage.backend->lost = true;
    TEST_CHECK(!stage.context.makeCurrent(stage.target));
    walks = 0;
    TEST_CHECK(stage.render() == SceneFrame::Skipped);
    TEST_CHECK(walks == 0);
    stage.backend->lost = false;
    TEST_CHECK(stage.check("a frame after one without a context") == SceneFrame::Presented);
    TEST_CHECK(walks > 0);

    const RenderTarget none;
    TEST_CHECK(!stage.context.makeCurrent(none));
  }

  // A frame drawn in part leaves no clip behind for what is drawn elsewhere.
  void partsLeaveNoClip() {
    Stage stage(100, 100, 1.0F);
    auto& rect = stage.addRect(10.0F, 10.0F, 5.0F, 5.0F, kRed);
    const auto offscreen = stage.backend->createFramebuffer(100, 100);
    int inPart = 0;
    for (int step = 0; step < 20; ++step) {
      rect.setPosition(10.0F + static_cast<float>(step), 10.0F);
      const int before = stage.backend->clippedFrames;
      TEST_CHECK(stage.render() == SceneFrame::Presented);
      inPart += stage.backend->clippedFrames - before;
      stage.backend->bindFramebuffer(*offscreen);
      const auto level = static_cast<std::uint8_t>(step % 2 == 0 ? 0 : 255);
      const auto channel = static_cast<float>(step % 2);
      stage.backend->clear(rgba(channel, channel, channel, channel));
      TEST_CHECK(std::ranges::all_of(readPixels(100, 100), [level](std::uint8_t value) { return value == level; }));
    }
    TEST_CHECK(inPart > 0);
  }

  // A corner that is no number could be anywhere.
  void cornersThatAreNoNumbersCoverTheClip() {
    const FrameRecording::Extent extent{.width = 100, .height = 100, .bufferWidth = 100, .bufferHeight = 100};
    const FrameRecording empty = [&] {
      FrameRecording recording;
      recording.begin(extent);
      return recording;
    }();
    for (const float wrong :
         {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
          -std::numeric_limits<float>::infinity()}) {
      for (const std::size_t at : {0U, 1U, 3U, 4U, 6U, 7U}) {
        FrameRecording recording;
        recording.begin(extent);
        recording.setClip(RenderScissor{.x = 10, .y = 20, .width = 30, .height = 40});
        Mat3 transform = Mat3::translation(50.0F, 50.0F);
        transform.m[at] = wrong;
        recording.rect(100.0F, 100.0F, 5.0F, 5.0F, filled(kRed), transform);
        const auto changed = FrameRecording::changedPixels(empty, recording);
        TEST_CHECK(changed.rects().size() == 1);
        const auto& all = changed.rects().front();
        TEST_CHECK(all.x == 10 && all.y == 20 && all.width == 30 && all.height == 40);
      }
    }
  }

  // The text cache drops textures while the frame that uses them is still being recorded.
  void moreTextsThanTheCacheHolds() {
    Stage stage(600, 420, 1.0F);
    for (int i = 0; i < 700; ++i) {
      auto text = std::make_unique<TextNode>();
      text->setText(std::format("{}", i));
      text->setFontSize(9.0F);
      text->setColor(rgba(1.0F, 1.0F, 1.0F, 1.0F));
      text->setPosition(static_cast<float>(i % 28) * 21.0F, static_cast<float>(i / 28) * 16.0F + 12.0F);
      stage.root.addChild(std::move(text));
    }
    TEST_CHECK(stage.check("the screen") == SceneFrame::Presented);
  }

  // Parts are joined, or the frame is drawn whole, when that is less work than drawing each by itself.
  void partsAreJoinedWhenThatIsLessWork() {
    const FrameRecording::Extent extent{.width = 1000, .height = 1000, .bufferWidth = 1000, .bufferHeight = 1000};
    // Draws of one size, spread down `rows` pixels, and across the surface unless they are as wide as that.
    const auto partsOf = [&](const PixelRegion& region, int count, float width, float height, int rows) {
      FrameRecording recording;
      recording.begin(extent);
      for (int i = 0; i < count; ++i) {
        const auto x = width >= 1000.0F ? 0.0F : static_cast<float>((i * 37) % 990);
        recording.rect(
            1000.0F, 1000.0F, width, height, filled(kRed), Mat3::translation(x, static_cast<float>((i * 91) % rows))
        );
      }
      auto parts = recording.cheapestParts(region);
      TEST_CHECK(!parts.empty());
      if (!parts.coversEverything()) {
        for (const auto& rect : region.rects()) {
          TEST_CHECK(std::ranges::any_of(parts.rects(), [&](const RenderScissor& part) { return covers(part, rect); }));
        }
      }
      return parts;
    };
    PixelRegion dots;
    for (int i = 0; i < 6; ++i) {
      dots.add({.x = 160 * i, .y = 160 * i, .width = 10, .height = 60});
    }
    TEST_CHECK(dots.rects().size() == 6);
    // Small draws all over: each part touches few of them.
    TEST_CHECK(partsOf(dots, 4000, 18.0F, 9.0F, 990).rects().size() == 6);
    // Lines that cross both parts are drawn once when the parts are one.
    PixelRegion beside;
    beside.add({.x = 0, .y = 940, .width = 10, .height = 60});
    beside.add({.x = 200, .y = 940, .width = 10, .height = 60});
    TEST_CHECK(beside.rects().size() == 2);
    const auto joined = partsOf(beside, 1000, 1000.0F, 1.0F, 60);
    TEST_CHECK(!joined.coversEverything() && joined.rects().size() == 1);
    // Parts that hold nearly all of the surface. With large draws each pixel left out counts; with narrow ones it is
    // less work to make each draw once, for the whole surface.
    PixelRegion most;
    most.add({.x = 0, .y = 0, .width = 1000, .height = 490});
    TEST_CHECK(!partsOf(most, 40, 1000.0F, 1000.0F, 1).coversEverything());
    most.add({.x = 0, .y = 500, .width = 1000, .height = 499});
    TEST_CHECK(most.rects().size() == 2);
    TEST_CHECK(!partsOf(most, 40, 1000.0F, 1000.0F, 1).coversEverything());
    TEST_CHECK(partsOf(most, 4000, 2.0F, 1000.0F, 1).rects().size() == 1);
    most = {};
    most.add({.x = 0, .y = 0, .width = 1000, .height = 480});
    most.add({.x = 0, .y = 500, .width = 1000, .height = 500});
    TEST_CHECK(partsOf(most, 4000, 2.0F, 1000.0F, 1).coversEverything());
  }

  // One small change in a window full of nodes costs a small part of it, and no change costs nothing.
  void smallChangesStaySmall() {
    std::mt19937 random(1);
    auto owned = std::make_unique<WindowlessBackend>(random);
    RenderContext context;
    context.initialize(std::move(owned));
    context.setFullRedraw(false);
    RenderTarget target;
    target.create(nullptr, context);
    setSize(target, 400, 300, 1.5F);
    Node root;
    std::vector<RectNode*> tiles;
    for (int i = 0; i < 48; ++i) {
      auto tile = std::make_unique<RectNode>();
      tile->setPosition(static_cast<float>(i % 8) * 50.0F + 10.0F, static_cast<float>(i / 8) * 50.0F + 10.0F);
      tile->setSize(30.0F, 30.0F);
      tile->setStyle(filled(rgba(0.2F, 0.6F, 0.3F, 1.0F)));
      tiles.push_back(tile.get());
      root.addChild(std::move(tile));
    }
    TEST_CHECK(context.renderScene(target, &root) == SceneFrame::Presented);
    TEST_CHECK(context.renderScene(target, &root) == SceneFrame::Unchanged);
    tiles[20]->setStyle(filled(rgba(0.9F, 0.6F, 0.3F, 1.0F)));
    TEST_CHECK(context.renderScene(target, &root) == SceneFrame::Presented);
    // The tile is 45 pixels wide and its quad reaches 4.5 past it on each side.
    TEST_CHECK(WindowlessBackend::window(target).changedPixels() <= 56 * 56);
    root.removeChild(tiles[3]);
    TEST_CHECK(context.renderScene(target, &root) == SceneFrame::Presented);
    TEST_CHECK(context.renderScene(target, &root) == SceneFrame::Unchanged);
    target.destroy();
  }
} // namespace

int main(int argc, char** argv) {
  std::string reason;
  const auto gl = test::GlTestContext::create(1, 1, false, reason);
  if (!gl) {
    std::println("skipped: {}", reason);
    return test::kSkipExitCode;
  }
  regionsKeepWhatWasAdded();
  smallChangesStaySmall();
  unknownPaintRedrawsEverything();
  moreTextsThanTheCacheHolds();
  changedTexturesAreDrawnAgain();
  droppedTexturesAreDeleted();
  batchesOfCharactersAreDrawnInPart();
  sharedAtlasChangesAreDrawn();
  forgottenBuffersAreDrawnWhole();
  framesThatCannotBeDrawnAreSkipped();
  partsLeaveNoClip();
  cornersThatAreNoNumbersCoverTheClip();
  partsAreJoinedWhenThatIsLessWork();
  const auto argument = [&](int index, int fallback) {
    return index < argc ? static_cast<int>(std::strtol(argv[index], nullptr, 10)) : fallback;
  };
  randomScenesMatchFullRedraws(argument(1, 6), argument(2, 400));
  std::println("frame redraw checks passed");
}
