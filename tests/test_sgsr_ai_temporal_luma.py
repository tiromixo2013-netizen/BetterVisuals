"""Host-side contract tests for the SGSR AI temporal-luma scaffold.

Run with:
    python -m unittest tests.test_sgsr_ai_temporal_luma

These tests validate tensor shapes and temporal gating only. They do not
validate training quality, ONNX export, INT8 quantization, HVX, or Android.
"""
import unittest

import torch

from tools.sgsr_ai_temporal_luma_model import SGSRAITemporalLuma


class TemporalLumaContractTests(unittest.TestCase):
    def setUp(self):
        torch.manual_seed(7)
        self.model = SGSRAITemporalLuma(channels=8, blocks=2).eval()
        self.current = torch.rand(1, 1, 12, 20)
        self.previous = torch.rand_like(self.current)

    def test_output_is_exactly_two_times_input(self):
        confidence = torch.ones_like(self.current)
        with torch.no_grad():
            output = self.model(self.current, self.previous, confidence)
        self.assertEqual(tuple(output.shape), (1, 1, 24, 40))
        self.assertTrue(torch.isfinite(output).all())
        self.assertGreaterEqual(float(output.min()), 0.0)
        self.assertLessEqual(float(output.max()), 1.0)

    def test_zero_confidence_makes_previous_frame_irrelevant(self):
        zero_confidence = torch.zeros_like(self.current)
        unrelated_previous = torch.rand_like(self.current)
        with torch.no_grad():
            first = self.model(self.current, self.previous, zero_confidence)
            second = self.model(self.current, unrelated_previous, zero_confidence)
        torch.testing.assert_close(first, second, rtol=0.0, atol=0.0)

    def test_invalid_scale_is_rejected(self):
        with self.assertRaises(ValueError):
            SGSRAITemporalLuma(scale=3)

    def test_training_graph_has_finite_gradients(self):
        model = SGSRAITemporalLuma(channels=8, blocks=1).train()
        current = self.current.clone().requires_grad_(True)
        previous = self.previous.clone().requires_grad_(True)
        confidence = torch.full_like(current, 0.5)
        output = model(current, previous, confidence)
        output.mean().backward()
        self.assertIsNotNone(current.grad)
        self.assertTrue(torch.isfinite(current.grad).all())
        self.assertTrue(all(p.grad is None or torch.isfinite(p.grad).all()
                            for p in model.parameters()))


if __name__ == "__main__":
    unittest.main()
