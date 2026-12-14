#!/usr/bin/env python3
"""Train the SGSR-AI 2x luma student from high-resolution RGB images.

This first reproducible trainer is intentionally SPATIAL-ONLY: it supplies
previous_y=current_y and confidence=0.0, so no fake motion vectors or temporal
benefit are learned/claimed. It produces FP32 checkpoint + ONNX. INT8 export
is a separate device-calibrated step and must not be guessed from this file.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import random
import sys
from pathlib import Path

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image
from torch.utils.data import DataLoader, Dataset

try:
    from tools.sgsr_ai_temporal_luma_model import SGSRAITemporalLuma
except ModuleNotFoundError:  # direct script invocation: python tools/sgsr_ai/train_...
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from sgsr_ai_temporal_luma_model import SGSRAITemporalLuma


IMAGE_EXTENSIONS = {".png", ".jpg", ".jpeg", ".webp", ".bmp"}


def rgb_to_luma(rgb: torch.Tensor) -> torch.Tensor:
    # RGB is [0,1], full-range BT.709 luma.
    return (0.2126 * rgb[:, 0:1] + 0.7152 * rgb[:, 1:2] + 0.0722 * rgb[:, 2:3]).clamp(0, 1)


class HighResolutionPatches(Dataset):
    def __init__(self, root: Path, patch: int, samples: int):
        self.files = sorted(p for p in root.rglob("*") if p.suffix.lower() in IMAGE_EXTENSIONS)
        if not self.files:
            raise RuntimeError(f"No supported images found under {root}")
        self.patch = patch
        self.samples = samples

    def __len__(self):
        return self.samples

    def __getitem__(self, index):
        del index
        for _ in range(12):
            path = random.choice(self.files)
            try:
                with Image.open(path) as image:
                    image = image.convert("RGB")
                    width, height = image.size
                    if width < self.patch or height < self.patch:
                        continue
                    left = random.randrange(width - self.patch + 1)
                    top = random.randrange(height - self.patch + 1)
                    image = image.crop((left, top, left + self.patch, top + self.patch))
                    array = np.asarray(image, dtype=np.float32).copy() / 255.0
                    if random.random() < 0.5:
                        array = array[:, ::-1].copy()
                    if random.random() < 0.5:
                        array = array[::-1].copy()
                    rgb = torch.from_numpy(array).permute(2, 0, 1).contiguous().unsqueeze(0)
                    return rgb_to_luma(rgb).squeeze(0)
            except (OSError, ValueError):
                continue
        raise RuntimeError("Could not sample a valid high-resolution patch")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--dataset", type=Path, required=True,
                        help="Folder of HR RGB images (e.g. DIV2K train HR)")
    parser.add_argument("--output-dir", type=Path, default=Path("build/sgsr-ai-trained"))
    parser.add_argument("--steps", type=int, default=20000)
    parser.add_argument("--batch-size", type=int, default=16)
    parser.add_argument("--patch", type=int, default=96,
                        help="HR crop size; must be even")
    parser.add_argument("--channels", type=int, default=24)
    parser.add_argument("--blocks", type=int, default=4)
    parser.add_argument("--lr", type=float, default=2e-4)
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--device", default="cuda" if torch.cuda.is_available() else "cpu")
    args = parser.parse_args()

    if args.steps < 1 or args.batch_size < 1 or args.patch < 16 or args.patch % 2:
        parser.error("steps/batch-size must be positive; patch must be even and >=16")
    random.seed(args.seed)
    np.random.seed(args.seed)
    torch.manual_seed(args.seed)
    device = torch.device(args.device)
    args.output_dir.mkdir(parents=True, exist_ok=True)

    dataset = HighResolutionPatches(args.dataset, args.patch, max(args.steps * args.batch_size, 1))
    loader = DataLoader(dataset, batch_size=args.batch_size, shuffle=False,
                        num_workers=0, drop_last=True)
    model = SGSRAITemporalLuma(channels=args.channels, blocks=args.blocks, scale=2).to(device)
    optimizer = torch.optim.AdamW(model.parameters(), lr=args.lr)
    model.train()
    running = 0.0
    running_count = 0
    iterator = iter(loader)

    for step in range(1, args.steps + 1):
        try:
            target_y = next(iterator).to(device)
        except StopIteration:
            iterator = iter(loader)
            target_y = next(iterator).to(device)
        low_y = F.interpolate(target_y, scale_factor=0.5, mode="bicubic",
                              align_corners=False).clamp(0, 1)
        # Safe spatial training: no fabricated optical flow and no temporal reuse.
        previous_y = low_y
        confidence = torch.zeros_like(low_y)
        prediction = model(low_y, previous_y, confidence)
        l1 = F.l1_loss(prediction, target_y)
        # Small edge term preserves game UI/text contours without oversharpening.
        pred_dx = prediction[..., :, 1:] - prediction[..., :, :-1]
        pred_dy = prediction[..., 1:, :] - prediction[..., :-1, :]
        target_dx = target_y[..., :, 1:] - target_y[..., :, :-1]
        target_dy = target_y[..., 1:, :] - target_y[..., :-1, :]
        edge = F.l1_loss(pred_dx, target_dx) + F.l1_loss(pred_dy, target_dy)
        loss = l1 + 0.10 * edge
        optimizer.zero_grad(set_to_none=True)
        loss.backward()
        torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
        optimizer.step()
        running += float(loss.detach())
        running_count += 1
        if step % 100 == 0 or step == args.steps:
            print(f"step={step}/{args.steps} loss={running / running_count:.6f}")
            running = 0.0
            running_count = 0

    model.eval()
    checkpoint = args.output_dir / "sgsr_ai_luma_x2_fp32.pt"
    torch.save({
        "model": model.state_dict(),
        "architecture": {"channels": args.channels, "blocks": args.blocks, "scale": 2},
        "training": {"steps": args.steps, "batch_size": args.batch_size,
                     "patch": args.patch, "seed": args.seed, "loss": "L1 + 0.10 edge L1"},
        "temporal_training": "disabled: previous=current, confidence=0",
        "dataset_root": str(args.dataset),
    }, checkpoint)

    height = width = args.patch // 2
    sample = torch.zeros(1, 1, height, width, device=device)
    confidence = torch.zeros_like(sample)
    onnx_path = args.output_dir / "sgsr_ai_luma_x2_fp32.onnx"
    torch.onnx.export(
        model, (sample, sample, confidence), str(onnx_path),
        input_names=["current_y", "warped_previous_y", "motion_confidence"],
        output_names=["upscaled_y"], opset_version=13,
        dynamic_axes={
            "current_y": {0: "batch", 2: "height", 3: "width"},
            "warped_previous_y": {0: "batch", 2: "height", 3: "width"},
            "motion_confidence": {0: "batch", 2: "height", 3: "width"},
            "upscaled_y": {0: "batch", 2: "out_height", 3: "out_width"},
        },
        dynamo=False,
    )
    manifest = {
        "model": "SGSR-AI luma x2",
        "checkpoint": checkpoint.name,
        "checkpoint_sha256": sha256(checkpoint),
        "onnx": onnx_path.name,
        "onnx_sha256": sha256(onnx_path),
        "quantization": "FP32; INT8 requires representative calibration on target runtime",
        "scale": 2,
        "input": "full-range BT.709 luma [0,1]",
        "output": "full-range BT.709 luma [0,1]",
        "temporal": "disabled during training; do not enable until real dense motion/confidence exists",
        "training_steps": args.steps,
        "dataset": str(args.dataset),
    }
    (args.output_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
