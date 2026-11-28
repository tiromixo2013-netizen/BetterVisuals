#!/usr/bin/env python3
"""Static checks for the independent Geometry Dash camera smoothing hook."""

from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
manifest = Path("mod.json").read_text(encoding="utf-8")

hook = main.split("void updateCamera(float dt)", 1)[1].split("void visit()", 1)[0]
for token in (
    "g_cameraSmoothMotionEnabled.load(std::memory_order_relaxed)",
    "GJBaseGameLayer::get()",
    "m_gameState.m_cameraPosition",
    "std::exp(-std::max(dt, 0.f) * 18.f)",
    "GJBaseGameLayer::updateCamera(dt)",
):
    assert token in hook, f"missing camera smoothing stage: {token}"

assert "m_gameState.m_cameraPosition = target;" in hook
assert '"camera-smooth-motion"' in manifest
assert "Independent of FPS Smooth Motion and frame generation" in manifest
print("Camera Smooth Motion source checks passed (static only).")
