#include "FullscreenQuad.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <cstddef>

using namespace geode::prelude;

namespace {

    struct Vertex {
        GLfloat position[2];
        GLfloat texCoord[2];
    };

    constexpr std::array<Vertex, 4> kVertices = {{
        {{-1.f, -1.f}, {0.f, 0.f}},
        {{1.f, -1.f}, {1.f, 0.f}},
        {{-1.f, 1.f}, {0.f, 1.f}},
        {{1.f, 1.f}, {1.f, 1.f}},
    }};

} // namespace

namespace bv::render {

    bool FullscreenQuad::initialize(std::string_view label) {
        if (m_vbo != 0 && m_vao != 0) {
            return true;
        }

        GLint previousVertexArray = 0;
        GLint previousArrayBuffer = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousVertexArray);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previousArrayBuffer);

        glGenVertexArrays(1, &m_vao);
        glGenBuffers(1, &m_vbo);
        if (m_vbo == 0 || m_vao == 0) {
            log::error("Unable to allocate {} fullscreen quad", label);
            glBindVertexArray(static_cast<GLuint>(previousVertexArray));
            glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousArrayBuffer));
            reset();
            return false;
        }

        glBindVertexArray(m_vao);
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferData(
            GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(kVertices)), kVertices.data(), GL_STATIC_DRAW
        );

        GLint size = 0;
        glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &size);
        if (size != static_cast<GLint>(sizeof(kVertices))) {
            log::error("Unable to upload {} fullscreen quad", label);
            glBindVertexArray(static_cast<GLuint>(previousVertexArray));
            glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousArrayBuffer));
            reset();
            return false;
        }

        glEnableVertexAttribArray(FullscreenQuad::kPositionAttribute);
        glEnableVertexAttribArray(FullscreenQuad::kTexCoordAttribute);
        glVertexAttribPointer(
            FullscreenQuad::kPositionAttribute, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
            reinterpret_cast<void*>(offsetof(Vertex, position))
        );
        glVertexAttribPointer(
            FullscreenQuad::kTexCoordAttribute, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
            reinterpret_cast<void*>(offsetof(Vertex, texCoord))
        );

        glBindVertexArray(static_cast<GLuint>(previousVertexArray));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(previousArrayBuffer));
        return true;
    }

    void FullscreenQuad::bind() const {
        glBindVertexArray(m_vao);
    }

    void FullscreenQuad::draw() {
        glDrawArrays(GL_TRIANGLE_STRIP, 0, static_cast<GLsizei>(kVertices.size()));
    }

    void FullscreenQuad::reset() {
        if (m_vao != 0) {
            glDeleteVertexArrays(1, &m_vao);
            m_vao = 0;
        }
        if (m_vbo != 0) {
            glDeleteBuffers(1, &m_vbo);
            m_vbo = 0;
        }
    }

} // namespace bv::render
