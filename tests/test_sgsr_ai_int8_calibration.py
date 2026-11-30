"""Tests for the pretrained FSRCNN-small INT8 calibration input reader."""
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

from tools.sgsr_ai.quantize_fsrcnn_small_x2_int8 import LumaCalibrationReader


class LumaCalibrationReaderTests(unittest.TestCase):
    def test_reads_bt601_y_as_nhwc_float32(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "red.png"
            pixels = np.zeros((12, 16, 3), dtype=np.uint8)
            pixels[..., 0] = 255
            Image.fromarray(pixels, "RGB").save(path)

            reader = LumaCalibrationReader([path], "IteratorGetNext:0")
            sample = reader.get_next()["IteratorGetNext:0"]

            self.assertEqual(sample.shape, (1, 12, 16, 1))
            self.assertEqual(sample.dtype, np.float32)
            self.assertTrue(np.all(sample >= 0.0))
            self.assertTrue(np.all(sample <= 1.0))
            # PIL's YCbCr conversion uses the same BT.601 luma convention
            # used by the upstream OpenCV BGR->YCrCb training/inference path.
            self.assertAlmostEqual(float(sample.mean()), 0.299, delta=0.01)

    def test_reader_rewinds_for_reproducible_validation(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frame.png"
            Image.fromarray(np.full((8, 8, 3), 127, dtype=np.uint8), "RGB").save(path)
            reader = LumaCalibrationReader([path], "input")
            first = reader.get_next()["input"]
            self.assertIsNone(reader.get_next())
            reader.rewind()
            second = reader.get_next()["input"]
            np.testing.assert_array_equal(first, second)


if __name__ == "__main__":
    unittest.main()
