#!/usr/bin/env python3
"""Static regression checks for SGSR2 temporal input capture and safe fallback."""
from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
depth = Path("src/render/DepthProxyRenderer.cpp").read_text(encoding="utf-8")
history = Path("src/render/DepthProxyHistory.cpp").read_text(encoding="utf-8")

assert "g_motionVectorSidecar.render(g_motionVectorHistory" in main
assert "g_depthProxyRenderer.render(g_depthProxyHistory" in main
assert "motion_valid={} depth_valid={}" in main
assert "bool const hasGeometry = history.appendGpuData(vertices, spans);" in depth
assert "Empty scene captured as far-depth fallback" in depth
assert "setDepthClearValue(1.f)" in depth
assert "glClearDepthf(value)" in depth
assert "glClearDepth(static_cast<GLdouble>(value))" in depth
assert "if (m_quads.empty()) return false;" in history

print("SGSR2 temporal capture diagnostics and far-depth fallback checks passed (static only).")
