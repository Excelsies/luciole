#include "ui/controls/glyph_atlas.h"

#include "render/core/texture_manager.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace luciole {
  namespace {
    constexpr int kWhite = 3; // texture pixels along a side of the white place
    constexpr int kGap = 1;   // kept free beside every picture

    // An upright character of one byte in one cell has a place of its own; any other is found by its bytes, its cells
    // and its face.
    bool ascii(std::string_view character, std::uint32_t cells, std::uint8_t face) {
      return character.size() == 1 && static_cast<unsigned char>(character[0]) < 0x80U && cells == 1 && face == 0;
    }

    std::string keyOf(std::string_view character, std::uint32_t cells, std::uint8_t face) {
      std::string key(character);
      key += static_cast<char>(cells);
      key += static_cast<char>(face);
      return key;
    }
  } // namespace

  std::shared_ptr<GlyphAtlas> GlyphAtlas::shared(TextureManager& textures, double textSize, double scale) {
    static std::vector<std::weak_ptr<GlyphAtlas>> atlases; // main thread only; as many as there are fonts in use
    std::erase_if(atlases, [](const auto& atlas) { return atlas.expired(); });
    for (const auto& known : atlases) {
      if (auto atlas = known.lock();
          &atlas->m_textures == &textures && atlas->m_textSize == textSize && atlas->m_scale == scale) {
        return atlas;
      }
    }
    auto atlas = std::make_shared<GlyphAtlas>(textures, textSize, scale);
    atlases.push_back(atlas);
    return atlas;
  }

  GlyphAtlas::GlyphAtlas(TextureManager& textures, double textSize, double scale)
      : m_textures(textures), m_textSize(textSize), m_scale(scale), m_raster(textSize, scale) {
    clear();
  }

  GlyphAtlas::~GlyphAtlas() {
    if (m_texture.valid()) {
      m_textures.unload(m_texture);
    }
    m_voided.emit();
  }

  void GlyphAtlas::clear() {
    m_drawn.fill(false);
    m_others.clear();
    m_count = 0;
    m_shelfX = kWhite + kGap;
    m_shelfY = 0;
    m_shelfHeight = kWhite;
    ++m_generation;
    m_voided.emit();
  }

  std::size_t GlyphAtlas::bytes() const noexcept {
    return m_texture.valid() ? static_cast<std::size_t>(m_size) * static_cast<std::size_t>(m_size) * 4 : 0;
  }

  const GlyphSlot* GlyphAtlas::find(std::string_view character, std::uint32_t cells, std::uint8_t face) const {
    if (ascii(character, cells, face)) {
      const auto at = static_cast<std::size_t>(static_cast<unsigned char>(character[0]));
      return m_drawn[at] ? &m_ascii[at] : nullptr;
    }
    const auto found = m_others.find(keyOf(character, cells, face));
    return found != m_others.end() ? &found->second : nullptr;
  }

  bool GlyphAtlas::ready() {
    if (m_texture.valid() && m_size == m_wanted) {
      return true;
    }
    if (m_texture.valid()) {
      m_textures.unload(m_texture);
    }
    m_texture = {};
    m_size = m_wanted;
    clear();
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(m_size) * static_cast<std::size_t>(m_size) * 4);
    for (int y = 0; y < kWhite; ++y) {
      const auto row = pixels.begin() + (static_cast<std::ptrdiff_t>(y) * m_size * 4);
      std::fill(row, row + (kWhite * 4), std::uint8_t{255});
    }
    m_texture = m_textures.loadFromPixels(pixels.data(), m_size, m_size, TextureDataFormat::Rgba);
    return m_texture.valid();
  }

  bool GlyphAtlas::place(int width, int height, int& x, int& y) {
    if (m_shelfX + width > m_size) {
      m_shelfY += m_shelfHeight + kGap;
      m_shelfX = 0;
      m_shelfHeight = 0;
    }
    if (width > m_size || m_shelfY + height > m_size) {
      return false;
    }
    x = m_shelfX;
    y = m_shelfY;
    m_shelfX += width + kGap;
    m_shelfHeight = std::max(m_shelfHeight, height);
    return true;
  }

  const GlyphSlot*
  GlyphAtlas::add(std::string_view character, std::uint32_t cells, bool mayStartOver, std::uint8_t face) {
    if (!ready()) {
      return nullptr;
    }
    const auto image = m_raster.draw(character, cells, face);
    GlyphSlot slot{
        .left = image.left,
        .top = image.top,
        .width = image.width,
        .height = image.height,
        .colored = image.colored,
    };
    if (image.width > 0) {
      int x = 0;
      int y = 0;
      if (!place(image.width, image.height, x, y)) {
        const int before = m_size;
        if (before == m_most && !mayStartOver) {
          return nullptr;
        }
        m_wanted = std::min(before * 2, m_most);
        clear();
        if (!ready() && before != m_wanted) {
          m_wanted = m_most = before; // the larger one is not to be had
          (void)ready();
        }
        if (!m_texture.valid() || !place(image.width, image.height, x, y)) {
          return nullptr;
        }
      }
      if (!m_textures.updateSubImage(
              m_texture, image.rgba.data(), x, y, image.width, image.height, TextureDataFormat::Rgba
          )) {
        return nullptr;
      }
      const auto side = static_cast<float>(m_size);
      slot.u0 = static_cast<float>(x) / side;
      slot.v0 = static_cast<float>(y) / side;
      slot.u1 = static_cast<float>(x + image.width) / side;
      slot.v1 = static_cast<float>(y + image.height) / side;
    }
    ++m_count;
    if (ascii(character, cells, face)) {
      const auto at = static_cast<std::size_t>(static_cast<unsigned char>(character[0]));
      m_ascii[at] = slot;
      m_drawn[at] = true;
      return &m_ascii[at];
    }
    return &m_others.insert_or_assign(keyOf(character, cells, face), slot).first->second;
  }

  void GlyphAtlas::forget() {
    m_texture = {};
    m_size = 0;
    m_wanted = kSmallest;
    clear();
  }
} // namespace luciole
