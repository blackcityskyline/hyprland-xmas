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


def snap_run(run, top, grad, radius):
    H = grad.shape[0]
    ys = []
    for x in run:
        y0 = top[x]
        lo, hi = max(1, y0 - radius), min(H - 1, y0 + 3)
        if y0 < 0 or hi <= lo:
            ys.append(float(y0)); continue
        yy = np.arange(lo, hi + 1)
        score = grad[lo:hi + 1, x] - 0.001 * np.maximum(0, y0 - yy)
        j = int(np.argmax(score))
        ys.append(float(lo + j if score[j] > 0.08 else y0))
    a = np.array(ys)
    med = np.array([np.median(a[max(0, i - 3):min(len(a), i + 4)]) for i in range(len(a))])
    k = 2
    return np.array([med[max(0, i - k):min(len(a), i + k + 1)].mean() for i in range(len(med))])

def shelves(arr, tol=1.2, grad=None):
    arr = np.asarray(arr, dtype=bool)
    h, w = arr.shape
    active, chains = [], []
    step_tol = max(2, round(h * 0.012))
    for x in range(w):
        ys = []
        if arr[0, x]:
            ys.append(0)
        col = arr[:, x]
        ys.extend((np.where(col[1:] & ~col[:-1])[0] + 1).tolist())
        used = set()
        nxt = []
        for ch in active:
            ly = ch[-1][1]
            bj, bd = -1, step_tol + 1
            for j, y in enumerate(ys):
                if j not in used and abs(y - ly) < bd:
                    bd, bj = abs(y - ly), j
            if bj >= 0:
                used.add(bj)
                ch.append((x, ys[bj]))
                nxt.append(ch)
            else:
                chains.append(ch)
        for j, y in enumerate(ys):
            if j not in used:
                nxt.append([(x, y)])
        active = nxt
    chains.extend(active)
    out = []
    for ch in chains:
        if len(ch) < 4 or ch[-1][0] - ch[0][0] < 4:
            continue
        if grad is not None:
            xs = [p[0] for p in ch]
            top = {x: y for x, y in ch}
            ys = snap_run(xs, top, grad, max(8, round(h * .05)))
            ch = list(zip(xs, [round(float(y), 1) for y in ys]))
        pts = simplify([(x + 0.5, y + 0.5) for x, y in ch], tol)
        if len(pts) >= 2:
            out.append([(round(x / w, 5), round(y / h, 5)) for x, y in pts])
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
    ap.add_argument("--no-snap", action="store_true", help="do not snap contours to image edges")
    ap.add_argument("--spots", help="json list of snow spots [x,y,r,w]")
    ap.add_argument("--field", help="json snow coverage field")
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
    grad = None
    if not a.no_snap:
        rgb = np.asarray(im.resize((w, h), Image.Resampling.LANCZOS).convert("RGB"), dtype=np.float32) / 255.0
        grad = np.zeros((h, w), dtype=np.float32)
        grad[1:] = np.linalg.norm(rgb[1:] - rgb[:-1], axis=2)
    rows = shelves(small, a.tol, grad)
    shelves_json = [{"max": a.max, "points": r} for r in rows]
    body = {"size": [im.width, im.height], "fit": a.fit, "shelves": shelves_json}
    if a.spots:
        body["spots"] = json.loads(Path(a.spots).read_text())
    if a.field:
        body["snow_field"] = json.loads(Path(a.field).read_text())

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
