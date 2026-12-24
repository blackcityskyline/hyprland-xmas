#!/usr/bin/env python3
"""Render every reference wallpaper, so that a change to the rules is judged on all of them.

usage: preview.py REFERENCES_DIR OUT_DIR [--model segformer.onnx]
"""
import argparse
from pathlib import Path

from PIL import Image, ImageDraw

from analyze import H, W, analyze, ensure_model
from render import render
from rules import build


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("refs")
    ap.add_argument("out")
    ap.add_argument("--model", help="ADE20K segmentation model (ONNX); default: cached/local SegFormer-b0")
    ap.add_argument("--no-model", action="store_true", help="run depth-only without the segmentation model")
    a = ap.parse_args()
    model = None if a.no_model else (a.model or ensure_model())
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    folders = sorted(d for d in Path(a.refs).iterdir() if (d / "skwd/drawing.png").is_file())
    finals = []
    for d in folders:
        layers = analyze(d, model)
        snow = build(layers)
        rate = (snow["rate"] * 255).astype("uint8")
        Image.fromarray(rate).save(out / f"{d.name}-rate.png")
        stages = [render(layers, snow, v) for v in (0.35, 0.9)]
        strip = Image.new("RGB", (W, H * 2 + 8))
        for i, s in enumerate(stages):
            strip.paste(s, (0, i * (H + 8)))
        strip.save(out / f"{d.name}.png")
        finals.append((d.name, stages[1]))
        print(d.name, f"covered {(snow['rate'] > 0.2).mean():.0%}", flush=True)
    for page in range(0, len(finals), 8):
        sheet = Image.new("RGB", (2 * 640, 4 * 360))
        draw = ImageDraw.Draw(sheet)
        for i, (name, im) in enumerate(finals[page:page + 8]):
            xy = ((i % 2) * 640, (i // 2) * 360)
            sheet.paste(im.resize((640, 360), Image.Resampling.LANCZOS), xy)
            draw.rectangle((xy[0], xy[1], xy[0] + 8 + 7 * len(name), xy[1] + 16), fill=(0, 0, 0))
            draw.text((xy[0] + 4, xy[1] + 3), name, fill=(255, 255, 0))
        sheet.save(out / f"sheet{page // 8 + 1}.png")


if __name__ == "__main__":
    main()
