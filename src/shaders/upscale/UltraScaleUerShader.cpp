#include "../../render/PostProcessRenderer.hpp"
#include "../PostProcessShaders.hpp"

namespace bv::shaders::ultra_scale_uer {

    // UltraScale UER: 3x3 directional bilateral reconstruction for 2D scenes.
    // Directional gradients select the local edge tangent. Bilateral weights
    // preserve nearby colors while reducing cross-edge blending.
    constexpr char kFragmentSource[] = R"glsl(
#ifdef GL_ES
precision mediump float;
#endif
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_sharpness;
varying vec2 v_texCoord;

float luma(vec3 c) {
    return dot(c, vec3(0.299, 0.587, 0.114));
}

void main() {
    vec2 px = u_invResolution;
    vec4 c = texture2D(u_texture, v_texCoord);
    vec4 n = texture2D(u_texture, v_texCoord + vec2(0.0, -px.y));
    vec4 s = texture2D(u_texture, v_texCoord + vec2(0.0,  px.y));
    vec4 w = texture2D(u_texture, v_texCoord + vec2(-px.x, 0.0));
    vec4 e = texture2D(u_texture, v_texCoord + vec2( px.x, 0.0));
    vec4 nw = texture2D(u_texture, v_texCoord + vec2(-px.x, -px.y));
    vec4 ne = texture2D(u_texture, v_texCoord + vec2( px.x, -px.y));
    vec4 sw = texture2D(u_texture, v_texCoord + vec2(-px.x,  px.y));
    vec4 se = texture2D(u_texture, v_texCoord + vec2( px.x,  px.y));

    float gx = abs(luma(e.rgb) - luma(w.rgb));
    float gy = abs(luma(s.rgb) - luma(n.rgb));
    float g1 = abs(luma(se.rgb) - luma(nw.rgb));
    float g2 = abs(luma(sw.rgb) - luma(ne.rgb));

    vec3 a, b, da, db;
    if (gx <= gy && gx <= g1 && gx <= g2) {
        a = w.rgb; b = e.rgb; da = nw.rgb; db = se.rgb;
    } else if (gy <= g1 && gy <= g2) {
        a = n.rgb; b = s.rgb; da = ne.rgb; db = sw.rgb;
    } else if (g1 <= g2) {
        a = nw.rgb; b = se.rgb; da = n.rgb; db = s.rgb;
    } else {
        a = ne.rgb; b = sw.rgb; da = n.rgb; db = s.rgb;
    }

    float lc = luma(c.rgb);
    float wa = exp(-abs(luma(a) - lc) * 18.0);
    float wb = exp(-abs(luma(b) - lc) * 18.0);
    float wd0 = exp(-abs(luma(da) - lc) * 24.0) * 0.35;
    float wd1 = exp(-abs(luma(db) - lc) * 24.0) * 0.35;
    vec3 bilateral = (c.rgb + wa * a + wb * b + wd0 * da + wd1 * db) /
        (1.0 + wa + wb + wd0 + wd1);

    vec3 lo = min(c.rgb, min(min(n.rgb, s.rgb), min(min(w.rgb, e.rgb), min(min(nw.rgb, ne.rgb), min(sw.rgb, se.rgb)))));
    vec3 hi = max(c.rgb, max(max(n.rgb, s.rgb), max(max(w.rgb, e.rgb), max(max(nw.rgb, ne.rgb), max(sw.rgb, se.rgb)))));
    bilateral = clamp(bilateral, lo, hi);
    float edge = smoothstep(0.008, 0.12, max(max(gx, gy), max(g1, g2)));
    float sharp = clamp(u_sharpness, 0.0, 1.0);
    vec3 sharpened = bilateral + (bilateral - c.rgb) * (0.18 * edge * sharp);
    vec4 fallback = texture2D(u_texture, v_texCoord);
    vec3 result = mix(fallback.rgb, clamp(sharpened, lo, hi), edge * sharp);
    float alpha = fallback.a;
    result = min(result, vec3(alpha));
    gl_FragColor = vec4(result, alpha);
}
)glsl";

} // namespace bv::shaders::ultra_scale_uer

namespace bv::shaders {
    render::PostProcessShader const kUltraScaleUerShader{
        "UltraScale UER (3x3 Directional Bilateral)",
        kFullscreenVertexSource,
        ultra_scale_uer::kFragmentSource,
        "u_sharpness",
    };
} // namespace bv::shaders
