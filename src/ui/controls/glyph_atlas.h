#pragma once

#include "imaging/glyph_raster.h"
#include "render/core/texture_handle.h"
#include "ui/signal.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

class TextureManager;

namespace luciole {
  // Where a character's picture is in the atlas and, in device pixels, where it goes in its cell. A character that
  // draws nothing has no width.
  struct GlyphSlot {
    float u0 = 0;
    float v0 = 0;
    float u1 = 0;
    float v1 = 0;
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    bool colored = false;
  };

  // The characters of one font size in one texture, drawn when first asked for. When the texture is full it starts
  // over, larger while that is possible, and else only for a caller that allows it: every slot given before is then
  // void and generation() is another. A mesh is built again before it is drawn when the generation is not the one it
  // was built with, and onVoided() tells when that happens. The context of the texture manager must be current in every
  // call but the plain reads, and when the last holder lets go.
  class GlyphAtlas {
  public:
    static constexpr int kSmallest = 256; // texture pixels along a side
    static constexpr int kLargest = 2048; // 16 MiB

    // The atlas every view with this font size and scale draws from. It goes with its last holder.
    static std::shared_ptr<GlyphAtlas> shared(TextureManager& textures, double textSize, double scale);

    GlyphAtlas(TextureManager& textures, double textSize, double scale);
    ~GlyphAtlas();
    GlyphAtlas(const GlyphAtlas&) = delete;
    GlyphAtlas& operator=(const GlyphAtlas&) = delete;
    GlyphAtlas(GlyphAtlas&&) = delete;
    GlyphAtlas& operator=(GlyphAtlas&&) = delete;

    const GlyphRaster& raster() const noexcept { return m_raster; }

    // The slot of a character in `cells` cells and a face (GlyphFace bits) if it was drawn; null if not.
    const GlyphSlot* find(std::string_view character, std::uint32_t cells, std::uint8_t face = 0) const;
    // Draws a character that find() does not know. Null when no texture can hold it, or when the largest is full and
    // may not start over.
    const GlyphSlot* add(std::string_view character, std::uint32_t cells, bool mayStartOver, std::uint8_t face = 0);
    // Makes the texture; false when there is none.
    bool ready();

    TextureHandle texture() const noexcept { return m_texture; }
    // The middle of a white place, for a rectangle in one color.
    float white() const noexcept { return m_size > 0 ? 1.5F / static_cast<float>(m_size) : 0.0F; }
    std::uint64_t generation() const noexcept { return m_generation; }
    // Called when every slot given before turns void, also when the atlas goes.
    [[nodiscard]] Signal<>::ScopedConnection onVoided(Signal<>::Callback callback) {
      return m_voided.connect(std::move(callback));
    }
    std::size_t count() const noexcept { return m_count; }
    std::size_t bytes() const noexcept;

    // The texture went with its context.
    void forget();

  private:
    static constexpr std::size_t kAscii = 128;

    void clear();
    // A free place of this size, on the current shelf or a new one; false when the texture is full.
    bool place(int width, int height, int& x, int& y);

    TextureManager& m_textures;
    double m_textSize;
    double m_scale;
    GlyphRaster m_raster;
    TextureHandle m_texture;
    int m_size = 0;
    int m_wanted = kSmallest;
    int m_most = kLargest; // less when the system gave no larger one
    int m_shelfX = 0;
    int m_shelfY = 0;
    int m_shelfHeight = 0;
    std::uint64_t m_generation = 1;
    Signal<> m_voided;
    std::size_t m_count = 0;
    std::array<GlyphSlot, kAscii> m_ascii{};
    std::array<bool, kAscii> m_drawn{};
    std::unordered_map<std::string, GlyphSlot> m_others;
  };
} // namespace luciole
