"""Tests for the SGSR-AI spatial training data path (not model quality)."""
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

from tools.sgsr_ai.train_sgsr_ai_temporal_luma import HighResolutionPatches, rgb_to_luma
import torch


class TrainingDataTests(unittest.TestCase):
    def test_luma_uses_bt709_and_preserves_shape(self):
        rgb = torch.tensor([[[[1.0]], [[0.0]], [[0.0]]]])
        y = rgb_to_luma(rgb)
        self.assertEqual(tuple(y.shape), (1, 1, 1, 1))
        self.assertAlmostEqual(float(y.item()), 0.2126, places=4)

    def test_hr_patch_loader_returns_single_channel_patch(self):
        with tempfile.TemporaryDirectory() as directory:
            pixels = np.zeros((48, 64, 3), dtype=np.uint8)
            pixels[:, :, 0] = 255
            Image.fromarray(pixels, "RGB").save(Path(directory) / "red.png")
            sample = HighResolutionPatches(Path(directory), patch=32, samples=1)[0]
            self.assertEqual(tuple(sample.shape), (1, 32, 32))
            self.assertTrue(torch.isfinite(sample).all())
            self.assertGreater(float(sample.mean()), 0.20)


if __name__ == "__main__":
    unittest.main()
