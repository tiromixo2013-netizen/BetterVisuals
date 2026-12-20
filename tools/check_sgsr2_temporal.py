#!/usr/bin/env python3
"""Static regression checks for SGSR2 temporal input capture and safe fallback."""
from pathlib import Path

main = Path("src/main.cpp").read_text(encoding="utf-8")
depth = Path("src/render/DepthProxyRenderer.cpp").read_text(encoding="utf-8")
history = Path("src/render/DepthProxyHistory.cpp").read_text(encoding="utf-8")

assert "g_motionVectorSidecar.render(g_motionVectorHistory" in main
assert "g_depthProxyRenderer.render(g_depthProxyHistory" in main
assert "motion_valid={} depth_valid={}" in main
assert "bool const hasGeometry = history.appendGpuData(m_vertices, m_spans, hasGeometricDepth);" in depth
assert "float const z = v.vertices.x * mvp[2]" in history
assert "usesGeometricDepth = (maxDepth - minDepth) > 1e-5f;" in history
assert "vertex.depth + orderBias" in history
assert "return m_isGeometricDepth;" in Path("src/render/DepthProxyRenderer.hpp").read_text(encoding="utf-8")
assert "Empty scene captured as far-depth fallback" in depth
assert "glClearDepthf(1.f)" in depth
assert "if (m_quads.empty()) return false;" in history

print("SGSR2 engine-Z depth capture, painter-order fallback, diagnostics and far-depth checks passed (static only).")
