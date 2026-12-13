#!/usr/bin/env python3
"""Static contract checks for the approximate sprite motion history path."""

from pathlib import Path

header = Path("src/render/MotionVectorHistory.hpp").read_text(encoding="utf-8")
source = Path("src/render/MotionVectorHistory.cpp").read_text(encoding="utf-8")
sidecar = Path("src/render/MotionVectorSidecar.cpp").read_text(encoding="utf-8")
sgsr2 = Path("src/render/Sgsr2Renderer.cpp").read_text(encoding="utf-8")
sgsr2_shader = Path("src/render/Sgsr2Shaders.hpp").read_text(encoding="utf-8")
main = Path("src/main.cpp").read_text(encoding="utf-8")
depth = Path("src/render/DepthProxyHistory.cpp").read_text(encoding="utf-8")

checks = {
    "per-sprite clip-space history": "recordScreen(cocos2d::CCSprite* sprite, float const* modelViewProjection)" in header,
    "atlas slot capture": "getTextureAtlas()" in source and "getAtlasIndex()" in source and "getQuads()" in source,
    "clip-space W rejection": "w <= 1e-6f" in source,
    "finite clip coordinate checks": "std::isfinite(x)" in source and "std::isfinite(w)" in source,
    "current-minus-previous convention": "out.currentCorners[i].x - out.previousCorners[i].x" in source,
    "conservative confidence levels": "0.15f" in source and "0.35f" in source and "0.65f" in source,
    "triangle-aligned capacity guard": "written + indices.size() > capacity" in source,
    "bounded sidecar upload": "safeVertexCapacity" in sidecar and "writeGpuVertices(mapped, safeVertexCapacity)" in sidecar,
    "sidecar preserves confidence channel": "clamp(v_confidence, 0.0, 1.0)" in sidecar,
    "SGSR2 velocity pass preserves confidence": "vec4(encoded, 0.0, rawMotion.a)" in sgsr2,
    "SGSR2 temporal clip confidence uses proxy confidence": "depthclip * motionConfidence" in sgsr2_shader and "clamp(EncodedVelocity.a, 0.0, 1.0)" in sgsr2_shader,
    "frame history starts and ends": "g_motionVectorHistory.beginFrame()" in main and "g_motionVectorHistory.endFrame()" in main,
    "proxy depth explicitly painter-order": "Later painter-order sprites are nearer" in depth,
    "no physical depth inferred from zOrder": "zOrder is not physical depth" in source,
}
for name, ok in checks.items():
    if not ok:
        raise SystemExit(f"FAIL: {name}")
    print(f"PASS: {name}")

if "glReadPixels" in source or "glReadPixels" in sidecar:
    raise SystemExit("FAIL: motion history must not add a CPU readback")
print("PASS: no CPU readback in motion history/sidecar")
