from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GENERATOR = ROOT / "tools/arm_asr_gles/generate_shader_sources.py"


class GenerateShaderSourcesTests(unittest.TestCase):
    def test_generates_all_pinned_entrypoints_with_no_includes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "ArmAsrGlesShaderSources.generated.hpp"
            result = subprocess.run(
                [sys.executable, str(GENERATOR), "--repo-root", str(ROOT),
                 "--output", str(output)],
                cwd=ROOT, text=True, capture_output=True, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            source = output.read_text(encoding="utf-8")
            for symbol in (
                "kDepthClip", "kReconstructPreviousDepth", "kLock",
                "kAccumulate", "kRcas", "kLuminancePyramid",
                "kGenerateReactive", "kFullscreenVertex",
            ):
                self.assertIn(f"inline constexpr char {symbol}[]", source)
            self.assertNotRegex(source, r"(?m)^\s*#\s*include\b")
            self.assertIn("Pinned upstream revision", source)
            self.assertIn("void main", source)


if __name__ == "__main__":
    unittest.main()
