import tempfile
import unittest
from pathlib import Path

from expand_shader_includes import IncludeExpansionError, expand


class IncludeExpansionTests(unittest.TestCase):
    def test_nested_includes_expand(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "shared").mkdir()
            (root / "main.glsl").write_text(
                '#version 450\n#include "shared/a.glsl"\nvoid main() {}\n',
                encoding="utf-8",
            )
            (root / "shared/a.glsl").write_text(
                '#include "b.glsl"\nfloat a = b;\n', encoding="utf-8"
            )
            (root / "shared/b.glsl").write_text(
                "const float b = 1.0;\n", encoding="utf-8"
            )
            result = expand(root / "main.glsl", [root])
            self.assertIn("const float b = 1.0;", result)
            self.assertNotIn('#include', result)
            self.assertIn("#version 450", result)

    def test_pragma_once_prevents_duplicate_expansion(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "once.glsl").write_text(
                "#pragma once\nconst int sharedValue = 1;\n", encoding="utf-8"
            )
            (root / "main.glsl").write_text(
                '#include "once.glsl"\n#include "once.glsl"\n', encoding="utf-8"
            )
            result = expand(root / "main.glsl", [root])
            self.assertEqual(result.count("const int sharedValue"), 1)

    def test_cycle_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "a.glsl").write_text('#include "b.glsl"\n', encoding="utf-8")
            (root / "b.glsl").write_text('#include "a.glsl"\n', encoding="utf-8")
            with self.assertRaises(IncludeExpansionError):
                expand(root / "a.glsl", [root])


if __name__ == "__main__":
    unittest.main()
