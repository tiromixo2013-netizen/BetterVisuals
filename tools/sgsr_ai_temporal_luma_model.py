"""
SGSR AI temporal-luma network definition (training/export scaffold).

This is a trainable architecture definition, NOT a pretrained model.
No weights are bundled. The graph deliberately uses Conv2d + ReLU + residual
adds + PixelShuffle so it can be mapped operator-by-operator to a V66 UDO.
The temporal input is motion-warped previous luma plus a confidence mask;
the host must supply validated tensors. Never feed sprite-position history
as if it were a dense motion field.
"""
from __future__ import annotations

import argparse
from pathlib import Path

import torch
from torch import nn


class ResidualBlock(nn.Module):
    def __init__(self, channels: int = 24):
        super().__init__()
        self.conv1 = nn.Conv2d(channels, channels, 3, padding=1, bias=True)
        self.conv2 = nn.Conv2d(channels, channels, 3, padding=1, bias=True)
        self.act = nn.ReLU(inplace=False)

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return x + self.conv2(self.act(self.conv1(x)))


class SGSRAITemporalLuma(nn.Module):
    """2x luma SR; inputs are current Y, motion-warped previous Y, confidence."""

    def __init__(self, channels: int = 24, blocks: int = 4, scale: int = 2):
        super().__init__()
        if scale != 2:
            raise ValueError("Initial HVX graph supports scale=2 only")
        self.scale = scale
        self.stem = nn.Conv2d(3, channels, 3, padding=1, bias=True)
        self.blocks = nn.Sequential(*[ResidualBlock(channels) for _ in range(blocks)])
        self.fuse = nn.Conv2d(channels, channels, 3, padding=1, bias=True)
        self.reconstruct = nn.Conv2d(channels, scale * scale, 3, padding=1, bias=True)
        self.shuffle = nn.PixelShuffle(scale)

    def forward(self, current_y: torch.Tensor,
                warped_previous_y: torch.Tensor,
                motion_confidence: torch.Tensor) -> torch.Tensor:
        # Confidence gates history before feature extraction. A zero confidence
        # makes the network's temporal input identical to spatial current-only input.
        confidence = motion_confidence.clamp(0.0, 1.0)
        temporal_y = current_y + confidence * (warped_previous_y - current_y)
        x = torch.cat((current_y, temporal_y, confidence), dim=1)
        features = self.stem(x)
        features = features + self.fuse(self.blocks(features))
        residual = self.shuffle(self.reconstruct(features))
        baseline = torch.nn.functional.interpolate(
            current_y, scale_factor=self.scale, mode="bilinear", align_corners=False
        )
        return (baseline + residual).clamp(0.0, 1.0)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", default="sgsr_ai_temporal_luma_x2.onnx")
    parser.add_argument("--height", type=int, default=180)
    parser.add_argument("--width", type=int, default=320)
    args = parser.parse_args()

    model = SGSRAITemporalLuma().eval()
    current = torch.rand(1, 1, args.height, args.width)
    previous = torch.rand_like(current)
    confidence = torch.ones_like(current)
    torch.onnx.export(
        model,
        (current, previous, confidence),
        args.output,
        input_names=["current_y", "warped_previous_y", "motion_confidence"],
        output_names=["upscaled_y"],
        opset_version=13,
        dynamic_axes={
            "current_y": {0: "batch", 2: "height", 3: "width"},
            "warped_previous_y": {0: "batch", 2: "height", 3: "width"},
            "motion_confidence": {0: "batch", 2: "height", 3: "width"},
            "upscaled_y": {0: "batch", 2: "out_height", 3: "out_width"},
        },
    )
    print(f"Exported untrained graph to {Path(args.output)}")
    print("WARNING: train/fine-tune and quantize with representative data before use.")


if __name__ == "__main__":
    main()
