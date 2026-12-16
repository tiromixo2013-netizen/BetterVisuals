#!/usr/bin/env python3
"""Host tests for the strict GLES 3.2 source-dialect validator."""
from __future__ import annotations

import unittest

from validate_es_shader import ShaderValidationError, validate_es_shader


VALID = """#version 320 es
precision highp float;
precision highp int;
void main() { gl_Position = vec4(0.0); }
"""


class ValidateEsShaderTests(unittest.TestCase):
    def test_accepts_minimal_es_320_shader(self) -> None:
        validate_es_shader(VALID)

    def test_rejects_desktop_glsl_version(self) -> None:
        with self.assertRaisesRegex(ShaderValidationError, "version 320 es"):
            validate_es_shader(VALID.replace("#version 320 es", "#version 450"))

    def test_rejects_vulkan_descriptor_sets(self) -> None:
        source = VALID.replace("void main", "layout(set = 1, binding = 0) uniform sampler2D t;\\nvoid main")
        with self.assertRaisesRegex(ShaderValidationError, "descriptor-set"):
            validate_es_shader(source)

    def test_rejects_vulkan_vertex_index(self) -> None:
        with self.assertRaisesRegex(ShaderValidationError, "gl_VertexIndex"):
            validate_es_shader(VALID.replace("gl_Position", "gl_VertexIndex"))

    def test_requires_precision_and_entry_point(self) -> None:
        with self.assertRaisesRegex(ShaderValidationError, "float precision"):
            validate_es_shader(VALID.replace("precision highp float;\\n", ""))


if __name__ == "__main__":
    unittest.main()
