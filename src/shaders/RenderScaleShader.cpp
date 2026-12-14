#include "../render/PostProcessRenderer.hpp"
#include "PostProcessShaders.hpp"

namespace bv::shaders::renderScale {

    constexpr char kFragmentSource[] = R"glsl(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_sharpness;
varying vec2 v_texCoord;

void main() {
    vec2 uv = clamp(v_texCoord, 0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    vec4 center = texture2D(u_texture, uv);
    vec3 north = texture2D(u_texture, uv - vec2(0.0, u_invResolution.y)).rgb;
    vec3 south = texture2D(u_texture, uv + vec2(0.0, u_invResolution.y)).rgb;
    vec3 west = texture2D(u_texture, uv - vec2(u_invResolution.x, 0.0)).rgb;
    vec3 east = texture2D(u_texture, uv + vec2(u_invResolution.x, 0.0)).rgb;
    vec3 detail = center.rgb - 0.25 * (north + south + west + east);
    vec3 sharpened = center.rgb + detail * (0.35 * clamp(u_sharpness, 0.0, 1.0));
    sharpened = clamp(sharpened, vec3(0.0), vec3(center.a));
    gl_FragColor = vec4(sharpened, center.a);
}
)glsl";

} // namespace bv::shaders::renderScale

namespace bv::shaders {

    render::PostProcessShader const kRenderScaleShader{
        "Render Scale",
        kFullscreenVertexSource,
        renderScale::kFragmentSource,
        "u_sharpness",
    };

} // namespace bv::shaders
