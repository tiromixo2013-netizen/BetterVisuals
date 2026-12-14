#!/usr/bin/env python3
"""Host-side tests for the Arm ASR quoted-include expander."""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from expand_includes import ShaderPrepareError, expand_file


class ExpandIncludesTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.includes = self.root / "includes"
        self.includes.mkdir()

    def tearDown(self) -> None:
        self.temp.cleanup()

    def write(self, relative: str, content: str) -> Path:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def test_recursive_expansion_is_deterministic(self) -> None:
        leaf = self.write("includes/leaf.glsl", "const int LEAF = 7;\n")
        self.write("includes/common.glsl", '#include "leaf.glsl"\nconst int COMMON = LEAF;\n')
        root = self.write(
            "main.glsl",
            '#version 450\n#extension GL_GOOGLE_include_directive : require\n'
            '#include "common.glsl"\nvoid main() {}\n',
        )
        first = expand_file(root, [self.includes])
        second = expand_file(root, [self.includes])
        self.assertEqual(first, second)
        self.assertNotIn("GL_GOOGLE_include_directive", first)
        self.assertIn("const int LEAF = 7;", first)
        self.assertIn("const int COMMON = LEAF;", first)
        self.assertIn("#version 450", first)

    def test_missing_include_fails_closed(self) -> None:
        root = self.write("main.glsl", '#include "missing.glsl"\n')
        with self.assertRaisesRegex(ShaderPrepareError, "include not found"):
            expand_file(root, [self.includes])

    def test_include_cycle_fails_closed(self) -> None:
        a = self.write("a.glsl", '#include "b.glsl"\n')
        self.write("b.glsl", '#include "a.glsl"\n')
        with self.assertRaisesRegex(ShaderPrepareError, "cycle detected"):
            expand_file(a, [])

    def test_non_literal_include_fails_closed(self) -> None:
        root = self.write("main.glsl", "#include <shared.glsl>\n")
        with self.assertRaisesRegex(ShaderPrepareError, "unsupported include syntax"):
            expand_file(root, [])

    def test_local_include_is_resolved_relative_to_parent(self) -> None:
        root = self.write("nested/main.glsl", '#include "part.glsl"\n')
        self.write("nested/part.glsl", "const int LOCAL = 1;\n")
        self.assertIn("const int LOCAL = 1;", expand_file(root, []))


if __name__ == "__main__":
    unittest.main()
