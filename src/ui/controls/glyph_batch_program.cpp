#include "ui/controls/glyph_batch_program.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <stdexcept>

namespace {
  struct Attribute {
    const char* name;
    GLint size;
    GLenum type;
    GLboolean normalized;
    std::size_t offset;
  };

  constexpr std::array<Attribute, GlyphBatchProgram::kAttributes> kAttributeTable{{
      {"a_position", 2, GL_FLOAT, GL_FALSE, offsetof(GlyphVertex, x)},
      {"a_place", 2, GL_FLOAT, GL_FALSE, offsetof(GlyphVertex, u)},
      {"a_color", 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(GlyphVertex, color)},
  }};

  constexpr char kVertexShader[] = R"(
precision highp float;

attribute vec2 a_position;
attribute vec2 a_place;
attribute vec4 a_color;
uniform vec2 u_surface_size;
uniform mat3 u_transform;
varying vec2 v_place;
varying vec4 v_color;

void main() {
    vec2 pixel = (u_transform * vec3(a_position, 1.0)).xy / u_surface_size;
    gl_Position = vec4(pixel.x * 2.0 - 1.0, 1.0 - pixel.y * 2.0, 0.0, 1.0);
    v_place = a_place;
    v_color = a_color;
}
)";

  constexpr char kFragmentShader[] = R"(
precision highp float;

uniform sampler2D u_texture;
uniform float u_opacity;
varying vec2 v_place;
varying vec4 v_color;

void main() {
    gl_FragColor = texture2D(u_texture, v_place) * v_color * u_opacity;
}
)";

  // What a draw changes, as it was before: the program, the buffer, the attribute arrays used, and the texture of
  // the unit that is active.
  class SavedState {
  public:
    explicit SavedState(const std::array<GLint, GlyphBatchProgram::kAttributes>& locations) : m_locations(locations) {
      glGetIntegerv(GL_CURRENT_PROGRAM, &m_program);
      glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_buffer);
      glGetIntegerv(GL_ACTIVE_TEXTURE, &m_unit);
      glActiveTexture(GL_TEXTURE0);
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_texture);
      for (std::size_t i = 0; i < m_arrays.size(); ++i) {
        const auto location = static_cast<GLuint>(m_locations[i]);
        auto& a = m_arrays[i];
        glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.enabled);
        glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
        glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
        glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a.normalized);
        glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
        glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buffer);
        glGetVertexAttribPointerv(location, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a.pointer);
      }
    }
    ~SavedState() {
      for (std::size_t i = 0; i < m_arrays.size(); ++i) {
        const auto location = static_cast<GLuint>(m_locations[i]);
        const auto& a = m_arrays[i];
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(a.buffer));
        glVertexAttribPointer(
            location, a.size, static_cast<GLenum>(a.type), static_cast<GLboolean>(a.normalized), a.stride, a.pointer
        );
        if (a.enabled != 0) {
          glEnableVertexAttribArray(location);
        } else {
          glDisableVertexAttribArray(location);
        }
      }
      glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(m_texture));
      glActiveTexture(static_cast<GLenum>(m_unit));
      glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(m_buffer));
      glUseProgram(static_cast<GLuint>(m_program));
    }
    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;

  private:
    struct Array {
      GLint enabled = 0;
      GLint size = 4;
      GLint type = GL_FLOAT;
      GLint normalized = 0;
      GLint stride = 0;
      GLint buffer = 0;
      void* pointer = nullptr;
    };
    std::array<GLint, GlyphBatchProgram::kAttributes> m_locations;
    std::array<Array, GlyphBatchProgram::kAttributes> m_arrays{};
    GLint m_program = 0;
    GLint m_buffer = 0;
    GLint m_unit = GL_TEXTURE0;
    GLint m_texture = 0;
  };

  std::uint64_t nextSerial() {
    static std::atomic<std::uint64_t> serial{0};
    return ++serial;
  }
} // namespace

GlyphBatchProgram::GlyphBatchProgram() : m_serial(nextSerial()) { m_attributes.fill(-1); }

void GlyphBatchProgram::ensureInitialized() {
  if (m_program.isValid()) {
    return;
  }
  m_program.create(kVertexShader, kFragmentShader);
  const GLuint id = m_program.id();
  for (std::size_t i = 0; i < kAttributes; ++i) {
    m_attributes[i] = glGetAttribLocation(id, kAttributeTable[i].name);
  }
  m_surfaceSizeLocation = glGetUniformLocation(id, "u_surface_size");
  m_transformLocation = glGetUniformLocation(id, "u_transform");
  m_opacityLocation = glGetUniformLocation(id, "u_opacity");
  m_textureLocation = glGetUniformLocation(id, "u_texture");
  const bool attributesFound = std::ranges::all_of(m_attributes, [](GLint location) { return location >= 0; });
  if (!attributesFound
      || m_surfaceSizeLocation < 0
      || m_transformLocation < 0
      || m_opacityLocation < 0
      || m_textureLocation < 0) {
    destroy();
    throw std::runtime_error("failed to query glyph batch shader locations");
  }
}

void GlyphBatchProgram::destroy() {
  for (const auto& buffer : m_buffers) {
    if (buffer->m_buffer != 0) {
      glDeleteBuffers(1, &buffer->m_buffer);
    }
    buffer->m_buffer = 0;
    buffer->m_revision = 0;
  }
  m_program.destroy();
  m_attributes.fill(-1);
}

void GlyphBatchProgram::abandon() noexcept {
  for (const auto& buffer : m_buffers) {
    buffer->m_buffer = 0;
    buffer->m_revision = 0;
  }
  m_program.abandon();
}

std::shared_ptr<GlyphBatchBuffer> GlyphBatchProgram::createBuffer() {
  auto buffer = std::make_shared<GlyphBatchBuffer>();
  buffer->m_program = m_serial;
  m_buffers.push_back(buffer);
  return buffer;
}

void GlyphBatchProgram::releaseUnused() {
  std::erase_if(m_buffers, [](const std::shared_ptr<GlyphBatchBuffer>& buffer) {
    if (buffer.use_count() > 1) {
      return false;
    }
    if (buffer->m_buffer != 0) {
      glDeleteBuffers(1, &buffer->m_buffer);
    }
    return true;
  });
}

// Relies on the state RenderContext sets before every node: premultiplied blending, the target's framebuffer and
// viewport, and the node's scissor.
void GlyphBatchProgram::draw(
    GlyphBatchBuffer& buffer, std::span<const GlyphVertex> vertices, std::uint64_t revision, const GlyphBatchDraw& draw
) {
  releaseUnused();
  const bool surfaceValid = std::isfinite(draw.surfaceWidth)
      && std::isfinite(draw.surfaceHeight)
      && draw.surfaceWidth > 0
      && draw.surfaceHeight > 0;
  if (!m_program.isValid()
      || buffer.m_program != m_serial
      || vertices.empty()
      || !draw.texture.valid()
      || !surfaceValid
      || !(draw.opacity > 0)) {
    return;
  }
  const SavedState saved(m_attributes);
  if (buffer.m_buffer == 0) {
    glGenBuffers(1, &buffer.m_buffer);
    buffer.m_revision = 0;
  }
  glBindBuffer(GL_ARRAY_BUFFER, buffer.m_buffer);
  if (buffer.m_revision != revision) {
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size_bytes()), vertices.data(), GL_DYNAMIC_DRAW);
    buffer.m_revision = revision;
    ++m_uploads;
  }
  glUseProgram(m_program.id());
  glUniform2f(m_surfaceSizeLocation, draw.surfaceWidth, draw.surfaceHeight);
  glUniformMatrix3fv(m_transformLocation, 1, GL_FALSE, draw.transform.m.data());
  glUniform1f(m_opacityLocation, std::min(draw.opacity, 1.0F));
  glUniform1i(m_textureLocation, 0);
  glBindTexture(GL_TEXTURE_2D, draw.texture.value());
  for (std::size_t i = 0; i < kAttributes; ++i) {
    const auto location = static_cast<GLuint>(m_attributes[i]);
    const auto& a = kAttributeTable[i];
    glVertexAttribPointer(
        location, a.size, a.type, a.normalized, sizeof(GlyphVertex), reinterpret_cast<const void*>(a.offset)
    );
    glEnableVertexAttribArray(location);
  }
  glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
}
