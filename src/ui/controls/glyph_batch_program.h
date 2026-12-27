#pragma once

#include "render/backend/render_extension.h"
#include "render/core/mat3.h"
#include "render/core/shader_program.h"
#include "render/core/texture_handle.h"

#include <GLES2/gl2.h>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

class GlyphBatchProgram;

// A corner of a triangle: node-local logical pixels, a place in the texture, and a premultiplied color the texture is
// multiplied by.
struct GlyphVertex {
  float x = 0;
  float y = 0;
  float u = 0;
  float v = 0;
  std::array<std::uint8_t, 4> color{};
};

// A vertex buffer of one batch. Only the program that made it fills and deletes the GL buffer, while its context is
// current; dropping the handle frees the buffer on the program's next draw.
class GlyphBatchBuffer {
public:
  std::uint64_t program() const noexcept { return m_program; }

private:
  friend class GlyphBatchProgram;
  std::uint64_t m_program = 0;
  std::uint64_t m_revision = 0; // mesh revision held, 0 for none
  GLuint m_buffer = 0;
};

struct GlyphBatchDraw {
  // Surface size in logical pixels.
  float surfaceWidth = 0;
  float surfaceHeight = 0;
  Mat3 transform = Mat3::identity();
  float opacity = 1;
  TextureId texture;
};

// The GLES2 program that draws triangles from one texture with one glDrawArrays call. The output is premultiplied.
class GlyphBatchProgram final : public RenderExtension {
public:
  static constexpr std::size_t kAttributes = 3;

  GlyphBatchProgram();

  // Compiles and links on first use; throws std::runtime_error with the GL log when that fails.
  void ensureInitialized();
  void destroy() override;
  void abandon() noexcept override;

  [[nodiscard]] std::shared_ptr<GlyphBatchBuffer> createBuffer();

  // Uploads `vertices` when the buffer holds another revision, then draws them. Every piece of GL state it changes is
  // restored. An empty draw, a buffer of another program or a missing texture draws nothing.
  void draw(
      GlyphBatchBuffer& buffer, std::span<const GlyphVertex> vertices, std::uint64_t revision,
      const GlyphBatchDraw& draw
  );

  std::uint64_t serial() const noexcept { return m_serial; }
  // Vertex uploads done so far.
  std::uint64_t uploads() const noexcept { return m_uploads; }

private:
  void releaseUnused();

  std::uint64_t m_serial = 0;
  ShaderProgram m_program;
  std::array<GLint, kAttributes> m_attributes{};
  GLint m_surfaceSizeLocation = -1;
  GLint m_transformLocation = -1;
  GLint m_opacityLocation = -1;
  GLint m_textureLocation = -1;
  std::vector<std::shared_ptr<GlyphBatchBuffer>> m_buffers;
  std::uint64_t m_uploads = 0;
};
