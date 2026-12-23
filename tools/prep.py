#!/usr/bin/env python3
"""Turn a flat wallpaper + foreground mask into snow shelf contours."""
import argparse, hashlib, json, os, sys
from pathlib import Path
import numpy as np
from PIL import Image


def simplify(pts, tol=1.2):
    if len(pts) < 3:
        return pts
    ax, ay = pts[0]
    bx, by = pts[-1]
    dx, dy = bx - ax, by - ay
    den = (dx * dx + dy * dy) ** 0.5
    best, idx = -1.0, 0
    for i in range(1, len(pts) - 1):
        px, py = pts[i]
        d = abs(dx * (ay - py) - (ax - px) * dy) / den if den else ((px - ax) ** 2 + (py - ay) ** 2) ** 0.5
        if d > best:
            best, idx = d, i
    if best <= tol:
        return [pts[0], pts[-1]]
    return simplify(pts[: idx + 1], tol)[:-1] + simplify(pts[idx:], tol)


def shelves(arr, tol=1.2):
    arr = np.asarray(arr, dtype=bool)
    h, w = arr.shape
    seen = np.zeros_like(arr, dtype=bool)
    out = []
    ys, xs = np.nonzero(arr)
    for y0, x0 in zip(ys.tolist(), xs.tolist()):
        if seen[y0, x0]:
            continue
        seen[y0, x0] = True
        stack = [(y0, x0)]
        top = {}
        while stack:
            y, x = stack.pop()
            if x not in top or y < top[x]:
                top[x] = y
            if y > 0 and arr[y - 1, x] and not seen[y - 1, x]:
                seen[y - 1, x] = True; stack.append((y - 1, x))
            if y + 1 < h and arr[y + 1, x] and not seen[y + 1, x]:
                seen[y + 1, x] = True; stack.append((y + 1, x))
            if x > 0 and arr[y, x - 1] and not seen[y, x - 1]:
                seen[y, x - 1] = True; stack.append((y, x - 1))
            if x + 1 < w and arr[y, x + 1] and not seen[y, x + 1]:
                seen[y, x + 1] = True; stack.append((y, x + 1))
        cols = sorted(top)
        run = []
        for x in cols + [None]:
            if x is not None and (not run or x == run[-1] + 1):
                run.append(x)
                continue
            if len(run) >= 4:
                pts = [(x + 0.5, top[x] + 0.5) for x in run]
                pts = simplify(pts, tol)
                if len(pts) >= 2:
                    out.append([(round(x / w, 5), round(y / h, 5)) for x, y in pts])
            run = [x] if x is not None else []
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--mask", help="foreground mask (white = foreground)")
    src.add_argument("--depth", help="depth map (white = near)")
    ap.add_argument("--depth-cutoff", type=float, default=0.5, help="foreground depth threshold 0..1")
    ap.add_argument("--out", help="output json (default ~/.cache/hyprland-xmas/current.json)")
    ap.add_argument("--output", help="monitor name for per-output sidecar entry")
    ap.add_argument("--fit", default="cover", choices=["cover", "fill", "contain", "fit", "stretch", "center"], help="wallpaper fit mode")
    ap.add_argument("--max", type=float, default=18, help="max snow height, logical px")
    ap.add_argument("--threshold", type=int, default=127)
    ap.add_argument("--tol", type=float, default=1.2, help="contour simplification, mask px")
    a = ap.parse_args()

    im = Image.open(a.image)
    w = min(800, im.width)
    h = max(1, round(im.height * w / im.width))
    if a.mask:
        m = Image.open(a.mask).convert("L").resize((w, h), Image.Resampling.LANCZOS)
        small = np.asarray(m) > a.threshold
    else:
        d = Image.open(a.depth).convert("L").resize((w, h), Image.Resampling.LANCZOS)
        small = np.asarray(d) >= max(1, min(255, round(a.depth_cutoff * 255)))
    rows = shelves(small, a.tol)
    shelves_json = [{"max": a.max, "points": r} for r in rows]
    body = {"size": [im.width, im.height], "fit": a.fit, "shelves": shelves_json}

    cache = Path.home() / ".cache/hyprland-xmas"
    cache.mkdir(parents=True, exist_ok=True)
    hsh = hashlib.sha256(Path(a.image).read_bytes()).hexdigest()
    if a.output:
        data = {"outputs": {a.output: body}}
        keyed = cache / f"{hsh[:16]}-{a.output}.json"
    else:
        data = body
        keyed = cache / f"{hsh[:16]}.json"
    keyed.write_text(json.dumps(data, separators=(",", ":")))
    out = Path(os.path.expanduser(a.out)) if a.out else cache / "current.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    if a.output and out.exists():
        try:
            prev = json.loads(out.read_text())
            if isinstance(prev.get("outputs"), dict):
                prev["outputs"][a.output] = body
                out.write_text(json.dumps(prev, separators=(",", ":")))
            else:
                out.write_text(keyed.read_text())
        except Exception:
            out.write_text(keyed.read_text())
    else:
        out.write_text(keyed.read_text())
    print(f"{len(rows)} shelves, {sum(len(r) for r in rows)} points -> {out}")


if __name__ == "__main__":
    main()
