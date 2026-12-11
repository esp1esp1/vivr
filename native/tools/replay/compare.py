#!/usr/bin/env python3
"""A / B videos of two replay variants of one set, for a slider viewer.

  python3 -I native/tools/replay/compare.py <set> --a <variant> --b <variant> [--name N] [--eye L|R] [--crop x,y,w,h]
                                            [--zoom N] [--fps 30] [--seconds 10] [--out DIR]

A variant is score.py's, without the name: <vrstereo.comp | tree>[:<flags-or hex>[:<flags-not hex>[:<phase1-or hex>
[:<band>]]]] (e.g. tree:8 = holes mirror the background; tree:0:0:104 = CONE-XL + the history fill). Every block of
the set is replayed with both, as score.py does (the history fill chained from block to block), one eye kept.

Written to <set>/out/cmp-<name>/ (or --out):
  A.mp4, B.mp4       lossless H.265, the blocks played forward and back (0 1 2 1 0 ...) so the loop has no jump
  sbs.mp4, diff.mp4  A | B at half size, and |A - B| x 8: for any player
  change.png         per variant, how much each pixel changes from block to block (mean |k - (k-1)| x 4, no motion
                     taken out: with a moving camera read it as A against B, not as a number), A | B
  <name>.compare.json  the project file of ANR's viewer (apex-compute/ANR renderer --compare --project FILE; an
                     external tool, optional: needs a real GPU, on this PC the NVIDIA one - README "Compare")
  provenance.json    the set, both variants, the shaders' and the inputs' sha256: two videos provably of the same inputs

Needs ffmpeg on this PC. REPLAY_GPU=1 (replay.py) makes the replays faster; A and B then both come from the GPU.
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import replay  # noqa: E402
import score  # noqa: E402

np, Image = replay.np, replay.Image
COL = "scale=out_color_matrix=bt709:out_range=tv:flags=accurate_rnd+full_chroma_int,format=yuv420p"
TAGS = ["-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "iec61966-2-1", "-color_range", "tv"]


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def render(d, vname, comp, opts, eye, crop, zoom, tmp):
    """every block of the set with one variant -> the kept eye's frames (uint8 RGB), cropped and zoomed"""
    spv = replay.build(comp, quiet=True)
    hist = (int(opts.phase1_or, 16) & 4) != 0
    frames = []
    for k, bd in enumerate(replay.block_dirs(d)):
        b = replay.settings(replay.read_push(bd), opts)
        b["phase1"] = (b["phase1"] & ~0x7f00) | int(opts.phase1_or, 16)  # the variant's fill and edges, as score.py
        b["vr"]["eye_geom"] = (b["vr"]["eye_geom"] & 0x1fffffff) | (opts.band << 29)
        out = os.path.join(tmp, f"{vname}-{k}")
        last = os.path.join(tmp, f"{vname}-{k - 1}") if k else "-"
        replay.replay_block(bd, b, out, spv, prep=not os.path.exists(os.path.join(bd, "dil.bin")), probe=False,
                            hist_prev=last if hist else None)
        L, R, _ = replay.load_eyes(out, b["vr"])
        img = np.ascontiguousarray((L if eye == "L" else R)[..., :3]).astype(np.uint8)
        for ext in (".eye", ".holes", ".push.txt"):
            if os.path.exists(out + ext):
                os.remove(out + ext)
        if crop:
            x, y, w, h = crop
            img = img[y:y + h, x:x + w]
        if zoom > 1:
            img = img.repeat(zoom, 0).repeat(zoom, 1)
        img = img[:img.shape[0] & ~1, :img.shape[1] & ~1]  # 4:2:0 needs even sizes
        frames.append(img)
        print(f"  {vname} block {k}: {img.shape[1]}x{img.shape[0]}", file=sys.stderr)
    return frames


def order(n, count):
    """0 1 .. n-1 n-2 .. 0 1 ..: count indices"""
    seq = list(range(n)) + list(range(n - 2, 0, -1)) if n > 1 else [0]
    return [seq[i % len(seq)] for i in range(count)]


def ffmpeg(*a):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", *a], check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("set")
    p.add_argument("--a", required=True)
    p.add_argument("--b", required=True)
    p.add_argument("--name", default="ab")
    p.add_argument("--eye", choices=("L", "R"), default="L")
    p.add_argument("--crop", help="x,y,w,h in eye px")
    p.add_argument("--zoom", type=int, default=1, help="nearest-neighbour enlargement of the crop")
    p.add_argument("--fps", type=int, default=30)
    p.add_argument("--seconds", type=int, default=10)
    p.add_argument("--out")
    a = p.parse_args()
    if not shutil.which("ffmpeg"):
        sys.exit("compare: ffmpeg is not installed on this PC")
    d = os.path.join(replay.RUNS, "vr-" + a.set)
    blocks = replay.block_dirs(d)
    if not blocks:
        sys.exit(f"compare: no prepared set {a.set} (replay.py list)")
    crop = tuple(int(v) for v in a.crop.split(",")) if a.crop else None
    out = os.path.abspath(a.out or os.path.join(d, "out", "cmp-" + a.name))
    os.makedirs(out, exist_ok=True)
    variants = {s: score.parse_variant(f"{s}={spec}") for s, spec in (("A", a.a), ("B", a.b))}
    idx = order(len(blocks), a.fps * a.seconds)
    with tempfile.TemporaryDirectory(dir=os.path.join(d, "out") if os.path.isdir(os.path.join(d, "out")) else None,
                                     prefix="cmp-tmp-") as tmp:
        frames = {}
        for s, (vname, comp, opts) in variants.items():
            frames[s] = render(d, vname, comp, opts, a.eye, crop, a.zoom, tmp)
            os.makedirs(os.path.join(tmp, s))
            for k, img in enumerate(frames[s]):
                Image.fromarray(img).save(os.path.join(tmp, s, f"src-{k}.png"))
            for i, k in enumerate(idx):
                os.symlink(os.path.join(tmp, s, f"src-{k}.png"), os.path.join(tmp, s, f"{i:05d}.png"))
        fa, fb = (["-framerate", str(a.fps), "-i", os.path.join(tmp, s, "%05d.png")] for s in "AB")
        x265 = ["-c:v", "libx265", "-preset", "fast", "-x265-params",
                f"lossless=1:open-gop=0:keyint={a.fps}:log-level=error", "-tag:v", "hvc1", "-movflags", "+faststart"]
        x264 = ["-c:v", "libx264", "-crf", "12", "-preset", "fast"]
        ffmpeg(*fa, "-vf", COL, *TAGS, *x265, os.path.join(out, "A.mp4"))
        ffmpeg(*fb, "-vf", COL, *TAGS, *x265, os.path.join(out, "B.mp4"))
        ffmpeg(*fa, *fb, "-filter_complex", f"[0][1]hstack,scale=trunc(iw/4)*2:-2:flags=area,{COL}", *TAGS, *x264,
               os.path.join(out, "sbs.mp4"))
        boost = "lutrgb=r='clip(val*8,0,255)':g='clip(val*8,0,255)':b='clip(val*8,0,255)'"
        ffmpeg(*fa, *fb, "-filter_complex", f"[0][1]blend=all_mode=difference,{boost},{COL}", *TAGS, *x264,
               os.path.join(out, "diff.mp4"))
    # how much each pixel changes from block to block, A | B
    maps = []
    for s in "AB":
        f = [x.astype(np.float32).mean(2) for x in frames[s]]
        ch = np.mean([np.abs(f[k] - f[k - 1]) for k in range(1, len(f))], 0) if len(f) > 1 else np.zeros_like(f[0])
        maps.append(np.clip(ch * 4.0, 0, 255).astype(np.uint8))
        print(f"compare: {s} mean change between blocks {ch.mean():.2f} levels", file=sys.stderr)
    Image.fromarray(np.hstack(maps)).save(os.path.join(out, "change.png"))
    dab = np.mean([np.abs(x.astype(np.float32) - y.astype(np.float32)).mean() for x, y in zip(frames["A"], frames["B"])])
    h, w = frames["A"][0].shape[:2]
    project = os.path.join(out, a.name + ".compare.json")
    with open(project, "w") as f:
        json.dump({"version": 1, "title": f"{a.set}: A {a.a} vs B {a.b}", "a": {"path": os.path.join(out, "A.mp4")},
                   "b": {"path": os.path.join(out, "B.mp4")}, "labels": {"a": "A " + a.a, "b": "B " + a.b},
                   "layout": "slider", "divider": 0.5, "offset_frames": 0, "fps": a.fps, "size": [w, h]}, f, indent=1)
    inputs = {os.path.relpath(os.path.join(r, n), d): sha(os.path.join(r, n))
              for bd in blocks for r, _, names in os.walk(bd) for n in sorted(names)}
    tree_comp = os.path.join(replay.REPO, "native", "m3b3", "vrstereo.comp")
    with open(os.path.join(out, "provenance.json"), "w") as f:
        json.dump({"set": a.set, "eye": a.eye, "crop": crop, "zoom": a.zoom, "blocks": len(blocks),
                   "gpu": os.environ.get("REPLAY_GPU") == "1", "mean_abs_a_minus_b": round(float(dab), 4),
                   "variants": {s: {"spec": spec, "comp_sha256": sha(variants[s][1] or tree_comp)}
                                for s, spec in (("A", a.a), ("B", a.b))},
                   "vrhist_comp_sha256": sha(os.path.join(replay.REPO, "native", "m3b3", "vrhist.comp")),
                   "inputs_sha256": inputs}, f, indent=1)
    print(f"compare: {len(blocks)} blocks, {w}x{h}, mean |A - B| {dab:.3f} levels -> {out}")
    print(f"  any player: {os.path.join(out, 'sbs.mp4')}  {os.path.join(out, 'diff.mp4')}")
    print(f"  ANR's viewer (optional): renderer --compare --project {project}")


if __name__ == "__main__":
    main()
