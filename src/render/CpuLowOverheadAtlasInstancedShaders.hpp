#pragma once

namespace bv::render {

// GLES 3.2 test shader for CpuLowOverheadAtlasInstancedStream.
// Attribute order must match the 12 divisor attributes configured by the stream.
inline constexpr char kCpuLowOverheadAtlasInstancedVertexShader[] = R"glsl(#version 320 es
precision highp float;
layout(location = 0) in vec3 aTLPosition;
layout(location = 1) in vec4 aTLColor;
layout(location = 2) in vec2 aTLUV;
layout(location = 3) in vec3 aBLPosition;
layout(location = 4) in vec4 aBLColor;
layout(location = 5) in vec2 aBLUV;
layout(location = 6) in vec3 aTRPosition;
layout(location = 7) in vec4 aTRColor;
layout(location = 8) in vec2 aTRUV;
layout(location = 9) in vec3 aBRPosition;
layout(location = 10) in vec4 aBRColor;
layout(location = 11) in vec2 aBRUV;

uniform mat4 u_MVP;
out vec4 vColor;
out vec2 vUV;

void main() {
    int corner = gl_VertexID;
    vec3 position = corner == 0 ? aTLPosition :
                    corner == 1 ? aBLPosition :
                    corner == 2 ? aTRPosition : aBRPosition;
    vColor = corner == 0 ? aTLColor :
             corner == 1 ? aBLColor :
             corner == 2 ? aTRColor : aBRColor;
    vUV = corner == 0 ? aTLUV :
          corner == 1 ? aBLUV :
          corner == 2 ? aTRUV : aBRUV;
    gl_Position = u_MVP * vec4(position, 1.0);
}
)glsl";

inline constexpr char kCpuLowOverheadAtlasInstancedFragmentShader[] = R"glsl(#version 320 es
precision highp float;
uniform sampler2D u_Texture;
in vec4 vColor;
in vec2 vUV;
layout(location = 0) out vec4 fragColor;
void main() {
    fragColor = texture(u_Texture, vUV) * vColor;
}
)glsl";

} // namespace bv::render
