"""A synthetic VR stereo set with a known answer: near objects in front of a textured far wall, drawn from the centre
camera (what the eye pass gets: the 4K frame, the game-style motion and reversed-Z depth at render size) AND from each
eye's position (what the eyes would really see), for three frames of a sideways walk. A gap fill can then be scored
against the true eye image inside the holes, and the replay's eyes checked against the truth outside them.

  python3 -I native/tools/replay/synth.py make <name> [--eye-scale 1.4] [--render 1728x972] [--step 0.05]
                                                [--frames 3] [--sway <period frames>]
  python3 -I native/tools/replay/replay.py run <name> --block all --tag base
  python3 -I native/tools/replay/synth.py score <name> <tag> [<tag> ...]

The scene (metres; the camera at x = 0.05 k for frame k, looking down -z, y up): a wall at 40 m (smooth waves of 3 m
and 1.2 m and a colour ramp), a pole 12 cm wide at 1.2 m, a box at 2.5 m, and eight twigs 3 cm wide at
5 m. Every surface faces the camera (constant depth), so the centre frame, the depth and the eyes are exact: a pixel's
colour is the surface's at its ray, one sample at the pixel's centre. The push constants are the console's defaults
for eye scale 1.4 (vr.inc), with three changes so that a match with the truth means something: contrast-adaptive
sharpening off (the truth is not sharpened), the window's edge fade off, the head pose fixed (identity). Depth: the
VR generator's PASS 1 makes the dilated and the steadied depth from the snapshot (replay.py runs it for a set without
dil.bin), with no history (the first block of a session).
It is not the game: no TAA jitter, no lighting, no anti-aliased edges.
--frames makes a longer walk (the history fill, docs/vr-gapfill.md, needs frames to build its history); --sway P
makes the camera sway instead, x = step x P / (2 pi) x sin(2 pi k / P) (the same top speed), so both sides of each
object are uncovered in turn. The camera positions go to cams.txt.
--gen T makes each block after the first a generated pair at content time T between frames k - 1 and k (vrstereo.comp
pc.tg = T) from an ideal generator: gen.words and gendil.bin (the frame and its depth and motion to A, drawn from the
camera T of the way from k - 1 to k) beside B's frame and snapshot, which the history pass reads (replay_vrstereo.cpp);
the truth and cams.txt are the generated pair's. For the history fill's age-0 test (batch B8, ps5-fg-vr-fill-next).

  python3 -I native/tools/replay/synth.py gencap <new set> <--gen set> [<--gen set at another T>] [--block k]

gencap checks the generated-pairs capture's round trip on the PC: it writes block k of one or two --gen sets (the same
walk, so the same real frame) as the console's capture files (vrcap.inc with ps5-fg-vrcap-gen: ps5-vrcap-index.txt,
ps5-vrcap-<i>.bin, ps5-vrcap-eye*.bin - the generated pairs in slots 0 and 1, the real pair in slot 2, their eye
textures the replay's own), prepares them as a fetched capture and runs `replay.py check`: every pair must replay to
the same eye words. It tests the PC side (the file layout as replay.py reads it), not the console's code.
Scenes for a fill that keeps something over frames (the stored guess, ps5-fg-vr-fill-sprite): --busy adds a hard
checker (0.7 x 0.9 m) to the wall, so a guess can be wrong; --mover V slides a striped panel along the wall (0.5 m in
front of it, V metres a frame, its motion in the snapshot) behind the pole and the box: the background changes where
a guess was kept; --pole-walk V,STOP moves the pole V metres a frame until frame STOP, then it stands.
"""
import argparse
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import replay  # noqa: E402

Image = replay.Image
W4, H4 = replay.W4, replay.H4
NEAR = 0.05  # metres: reversed-Z depth d = NEAR / z, as the game's (mvfg_classic.comp's convention)
TW = 1.1  # the window's half-width tangent (vr.inc VR_TAN_DEFAULT); th = 0.5625 tw
FOV = (1.842, 0.947, 1.842, 0.947, 1.329, 1.329)  # vr_record_begin: temple, nose per eye, up, down (g_vr_fov)
IPD = 0.063  # VR_IPD_DEFAULT, metres
WALL = 40.0
# fronto-parallel rectangles: (z, x0, x1, y0, y1, kind)
OBJECTS = [(5.0, 0.30 + 0.35 * i - 1.6, 0.33 + 0.35 * i - 1.6, -1.2 + 0.2 * (i % 3), 2.0, "twig") for i in range(8)] + \
          [(2.5, 0.45, 1.25, -0.55, 0.25, "box"), (1.2, -0.06, 0.06, -5.0, 5.0, "pole")]


BUSY = False  # --busy
GAIN = {}  # --flash: frame -> the light's gain
PANEL = (-2.5, -1.0)  # --mover: the panel's x at frame 0, metres
SHIFT = {}  # kind -> (frame k -> metres the object has moved along x): --mover, --pole-walk


def shift(kind, k):
    return SHIFT[kind](k) if kind in SHIFT else 0.0


def colour(kind, X, Y):
    """a surface's colour (float RGB 0..1) at world x, y"""
    if kind == "wall":
        # smooth (no edges): at 40 m a 1.2 m period is ~29 eye px, so the frame's resampling stays close to the truth
        g = 0.4 + 0.25 * np.sin(X * 2 * np.pi / 3.0) * np.sin(Y * 2 * np.pi / 3.0) + 0.15 * np.sin(X * 2 * np.pi / 1.2)
        if BUSY:
            g = g + 0.18 * np.sign(np.sin(X * 2 * np.pi / 0.7)) * np.sign(np.sin(Y * 2 * np.pi / 0.9))
        return np.stack([g * (0.7 + 0.3 * np.clip(X / 20 + 0.5, 0, 1)), g * 0.9, g * (1.0 - 0.3 * np.clip(Y / 10 + 0.5, 0, 1))], -1)
    if kind == "box":
        t = 0.5 + 0.5 * np.sin(X * 2 * np.pi / 0.2) * np.sin(Y * 2 * np.pi / 0.2)
        return np.stack([0.85 * np.ones_like(X), 0.35 + 0.3 * t, 0.1 + 0.1 * t], -1)
    if kind == "panel":
        # stripes with --busy; plain otherwise: a fresh guess is then right and a kept one wrong while it passes
        t = (np.sin(X * 2 * np.pi / 0.6) > 0).astype(np.float32) if BUSY else np.ones_like(X)
        return np.stack([0.9 * np.ones_like(X), 0.15 + 0.75 * t, 0.1 + 0.8 * t], -1)
    if kind == "pole":
        return np.stack([0.15 + 0.1 * np.sin(Y * 8) ** 2, 0.2 * np.ones_like(X), 0.75 * np.ones_like(X)], -1)
    return np.stack([0.1 * np.ones_like(X), 0.55 + 0.2 * np.sin(Y * 6), 0.15 * np.ones_like(X)], -1)  # twig


def trace(ox, tx, ty, k=0, vel=None):
    """rays from (ox, 0, 0) with tangents tx (right), ty (up) at frame k: their colour and depth z. vel (an array as
    z): filled with the metres the surface hit moved along x since frame k - 1"""
    z = np.full(tx.shape, WALL, np.float32)
    rgb = colour("wall", ox + WALL * tx, WALL * ty)
    for oz, x0, x1, y0, y1, kind in sorted(OBJECTS, key=lambda o: -o[0]):  # far to near: the nearest wins
        dx = shift(kind, k)
        X, Y = ox + oz * tx - dx, oz * ty  # in the object's own frame
        hit = (X >= x0) & (X < x1) & (Y >= y0) & (Y < y1)
        rgb[hit] = colour(kind, X[hit], Y[hit])
        z[hit] = oz
        if vel is not None:
            vel[hit] = dx - shift(kind, k - 1) if k > 0 else 0.0
    return rgb * GAIN.get(k, 1.0), z


def window_tangents(fx, fy):
    """4K frame positions -> the window's tangents (x right, y up)"""
    th = TW * 0.5625
    return (fx / (0.5 * W4) - 1.0) * TW, -(fy / (0.5 * H4) - 1.0) * th


def eye_rays(e, ew, eh):
    """eye e's pixel centres -> head-frame tangents (vrstereo.comp main, no lens matching)"""
    left, right = (FOV[0], FOV[1]) if e == 0 else (FOV[3], FOV[2])
    top, bottom = FOV[4], FOV[5]
    ox, oy = np.meshgrid((np.arange(ew) + 0.5) / ew, (np.arange(eh) + 0.5) / eh)
    return (-left + ox * (left + right)).astype(np.float32), (top - oy * (top + bottom)).astype(np.float32)


def pack_half2(x, y):
    hx = x.astype(np.float16).view(np.uint16).astype(np.uint32)
    hy = y.astype(np.float16).view(np.uint16).astype(np.uint32)
    return hx | (hy << 16)


def halton(i, b):
    f, r = 1.0, 0.0
    while i > 0:
        f /= b
        r += f * (i % b)
        i //= b
    return r


def eye_geom(scale):
    """vr.inc vr_compute_eye_geom"""
    ew = int(1920 * scale / 32 + 0.5) * 32
    eh = int(2160 * scale / 8 + 0.5) * 8
    gw = int(384 * scale / 32 + 0.5) * 32
    if (2 * ew + 3 * gw) % 64:
        gw += 32
    return ew, eh, gw


def cmd_make(a):
    global BUSY
    d = replay.run_dir(a.name)
    BUSY = a.busy
    if a.mover:
        OBJECTS.append((WALL - 0.5, *PANEL, -3.0, 3.0, "panel"))
        SHIFT["panel"] = lambda k: a.mover * k
    if a.flash:
        GAIN.update({k: 0.6 for k in range(a.flash)})
    if a.pole_walk:
        v, stop = a.pole_walk.split(",")
        SHIFT["pole"] = lambda k: float(v) * min(k, int(stop))
    rw, rh = map(int, a.render.split("x"))
    ew, eh, gw = eye_geom(a.eye_scale)
    sx, sy = W4 / rw, H4 / rh
    th = TW * 0.5625
    fx, fy = np.meshgrid(np.arange(W4) + 0.5, np.arange(H4) + 0.5)
    tx4, ty4 = window_tangents(fx.astype(np.float32), fy.astype(np.float32))
    rx, ry = np.meshgrid((np.arange(rw) + 0.5) * sx, (np.arange(rh) + 0.5) * sy)
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, "step.txt"), "w").write(f"{a.step}\n")
    open(os.path.join(d, "scene.txt"), "w").write(f"{int(a.busy)} {a.mover} {a.pole_walk or '-'}\n")
    cams = [a.step * a.sway / (2 * np.pi) * np.sin(2 * np.pi * k / a.sway) if a.sway else a.step * k
            for k in range(a.frames)]
    # the camera each block's pair is seen from: B's, or with --gen the generated pair's, T of the way from k - 1
    pair_cams = [cams[k] if not a.gen or k == 0 else cams[k - 1] + a.gen * (cams[k] - cams[k - 1])
                 for k in range(a.frames)]
    open(os.path.join(d, "cams.txt"), "w").write("".join(f"{c:.9f}\n" for c in pair_cams))
    txr, tyr = window_tangents(rx.astype(np.float32), ry.astype(np.float32))
    for k in range(a.frames):
        cx = cams[k]
        bd = os.path.join(d, "in", str(k))
        os.makedirs(bd, exist_ok=True)
        rgb, _ = trace(cx, tx4, ty4, k)
        q = (np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint32)
        (q[..., 0] | (q[..., 1] << 8) | (q[..., 2] << 16) | np.uint32(255 << 24)).astype(np.uint32).tofile(
            os.path.join(bd, "frame.words"))
        Image.fromarray(q.astype(np.uint8)).save(os.path.join(d, f"frame-{k}.png"))
        # the snapshot (render size): depth near / z, motion to the previous frame (the camera was dx to the left:
        # a point at depth z sat dx / z further right in tangent), in render px
        vel = np.zeros(txr.shape, np.float32)
        # --jitter: the depth and motion sampled a sub-texel off (a Halton 2, 3 point a frame, +-0.5 render px, as
        # the game's projection jitter moves its depth's steps); the colour frame stays where it is
        jx, jy = ((halton(k + 1, 2) - 0.5) * sx, (halton(k + 1, 3) - 0.5) * sy) if a.jitter else (0.0, 0.0)
        txj, tyj = window_tangents((rx + jx).astype(np.float32), (ry + jy).astype(np.float32))
        _, zr = trace(cx, txj, tyj, k, vel)
        mvx = ((cx - cams[k - 1] - vel) / zr) / TW * (0.5 * W4) / sx if k > 0 else np.zeros_like(zr)
        snap = np.empty((rh, rw, 2), np.uint32)
        snap[..., 0] = pack_half2(mvx.astype(np.float32), np.zeros_like(zr))
        snap[..., 1] = (NEAR / zr).astype(np.float32).view(np.uint32)
        snap.tofile(os.path.join(bd, "snap.bin"))
        gen = a.gen and k > 0
        if gen and SHIFT:
            sys.exit("--gen with --mover / --pole-walk: not made (the generated pair's objects are not moved)")
        if gen:  # the generated pair's frame, and its level 0: motion to A (the whole frame's, as dep.xy), depth, valid
            ct = pair_cams[k]
            rgb, _ = trace(ct, tx4, ty4)
            q = (np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint32)
            (q[..., 0] | (q[..., 1] << 8) | (q[..., 2] << 16) | np.uint32(255 << 24)).astype(np.uint32).tofile(
                os.path.join(bd, "gen.words"))
            _, zt = trace(ct, txr, tyr)
            mvt = ((cx - cams[k - 1]) / zt) / TW * (0.5 * W4) / sx
            np.stack([mvt, np.zeros_like(zt), NEAR / zt, np.ones_like(zt)], -1).astype(np.float16).tofile(
                os.path.join(bd, "gendil.bin"))
            cx = ct  # the truth below: from the generated pair's camera
        # the truth: each eye from its own position, at the window's tangents (the head looking straight at it)
        truth, inside = [], []
        for e in range(2):
            ex, ey = eye_rays(e, ew, eh)
            img, _ = trace(cx + (-0.5 if e == 0 else 0.5) * IPD, ex, ey, k)
            ok = (np.abs(ex) < TW) & (np.abs(ey) < th)
            img[~ok] = 0
            truth.append((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8))
            inside.append(ok)
        np.save(os.path.join(d, f"truth-{k}.npy"), np.concatenate(truth, 1))
        np.save(os.path.join(d, f"inside-{k}.npy"), np.concatenate(inside, 1))
        for side, img in zip("LR", truth):
            Image.fromarray(img).save(os.path.join(d, f"truth-{k}-{side}.png"))
        tag = 1 + k
        vr = {f: 0 for f in replay.VR_FIELDS}
        vr.update(seq=100 + k, rw=rw, rh=rh, sx=sx, sy=sy, near_z=NEAR, k=(ew // 2) / TW * IPD, cap=160.0 * ew / 1920,
                  flags=4 | 16, tw=TW, sharp=0.0, white=200.0, stab=1, tg=a.gen if gen else 1.0,
                  eye_geom=(ew // 32) | ((eh // 8) << 10) | ((gw // 32) << 20))
        for i, v in enumerate(FOV):
            vr[f"fov{i}"] = v
        for i in range(9):
            vr[f"rot{i}"] = 1.0 if i % 4 == 0 else 0.0
        prep = {f: 0 for f in replay.PREP_FIELDS}
        prep.update(seq=100 + k, ntimes=1, t0=0.5, rw=rw, rh=rh, sx=sx, sy=sy, near_z=NEAR, stab=1 | (64 << 8),
                    tan1=th, tan0=th * rw / rh)
        b = {"seq": 100 + k, "rw": rw, "rh": rh, "tex": (W4, H4), "fovea": 0, "hud": 0, "phase0": tag << 16,
             "phase1": 1 | (tag << 16), "vr": vr, "prep": prep}
        replay.write_console_txt(bd, b, 0)
        print(f"frame {k}: camera x {cx:.3f} m{' (a generated pair)' if gen else ''}", flush=True)
    print(f"made {d}: render {rw}x{rh}, eyes {ew}x{eh}; replay it: replay.py run {a.name} --block all --tag base")


def load_scene(d):
    """the set's scene (scene.txt, cmd_make) for the true holes of a set made with --mover / --pole-walk"""
    global BUSY
    path = os.path.join(d, "scene.txt")
    if SHIFT or not os.path.exists(path):
        return
    busy, mover, walk = open(path).read().split()
    BUSY = busy == "1"
    if float(mover):
        OBJECTS.append((WALL - 0.5, *PANEL, -3.0, 3.0, "panel"))
        SHIFT["panel"] = lambda k: float(mover) * k
    if walk != "-":
        v, stop = walk.split(",")
        SHIFT["pole"] = lambda k: float(v) * min(k, int(stop))


def luma(img):
    return img.astype(np.float32) @ np.array([0.299, 0.587, 0.114], np.float32)


def disoccluded(d, k):
    """eye pixels whose true surface the centre camera does not see (the true holes): a surface point hidden behind a
    nearer one from the centre"""
    path = os.path.join(d, f"disocc-{k}.npy")
    if os.path.exists(path):
        return np.load(path)
    b = replay.read_push(os.path.join(d, "in", str(k)))
    ew, eh, _, _ = replay.geometry(b["vr"])
    load_scene(d)
    cams = os.path.join(d, "cams.txt")
    cx = (float(open(cams).read().split()[k]) if os.path.exists(cams)
          else float(open(os.path.join(d, "step.txt")).read()) * k)
    out = []
    for e in range(2):
        ex, ey = eye_rays(e, ew, eh)
        ox = cx + (-0.5 if e == 0 else 0.5) * IPD
        _, z = trace(ox, ex, ey, k)
        X, Y = ox + z * ex, z * ey
        _, zc = trace(cx, (X - cx) / z, Y / z, k)  # what the centre camera sees along the ray to that point
        out.append(zc < z - 1e-3)
    m = np.concatenate(out, 1)
    np.save(path, m)
    return m


def score(d, tag, k):
    """one replayed block against the truth: (inside the holes, the true holes, elsewhere in the window), each the
    mean absolute luma error and the share over 24 levels"""
    b = replay.read_push(os.path.join(d, "in", str(k)))
    L, R, holes = replay.load_eyes(os.path.join(d, "out", f"{tag}-{k}"), b["vr"])
    got = luma(np.concatenate([L, R], 1))
    truth = luma(np.load(os.path.join(d, f"truth-{k}.npy")))
    inside = np.load(os.path.join(d, f"inside-{k}.npy"))
    err = np.abs(got - truth)
    hole = holes != 0 if holes is not None else np.zeros_like(inside)
    true_hole = disoccluded(d, k) & inside
    rest = inside & ~hole & ~true_hole
    res = {}
    for name, m in (("holes", hole & inside), ("true holes", true_hole), ("rest", rest)):
        res[name] = (float(err[m].mean()) if m.any() else 0.0, float((err[m] > 24).mean() * 100) if m.any() else 0.0,
                     int(m.sum()))
    return res, err, hole


def cmd_score(a):
    d = replay.run_dir(a.name)
    for tag in a.tags:
        for k in range(len(replay.block_dirs(d))):
            if not os.path.exists(os.path.join(d, "out", f"{tag}-{k}.eye")):
                continue
            res, err, hole = score(d, tag, k)
            print(f"{tag} block {k}: " + " | ".join(f"{n}: mean {m:.2f}, >24 {p:.2f} % ({c} px)"
                                                    for n, (m, p, c) in res.items()), flush=True)
            img = np.clip(err * 4, 0, 255).astype(np.uint8)
            Image.fromarray(img).resize((img.shape[1] // 2, img.shape[0] // 2), Image.BILINEAR).save(
                os.path.join(d, "out", f"err-{tag}-{k}.png"))


def cmd_gencap(a):
    d = replay.run_dir(a.name)
    os.makedirs(os.path.join(d, "out"), exist_ok=True)
    spv = replay.build(None, quiet=True)
    lines, pairs = [], []
    srcs = [os.path.join(replay.run_dir(s), "in", str(a.block)) for s in a.sets]
    for bd in srcs:
        if not os.path.exists(os.path.join(bd, "gen.words")):
            sys.exit(f"{bd}: not a generated pair's block (synth.py make --gen, a block after the first)")
    # the real pair: the first set's block without its generated frame, at tg = 1
    real = os.path.join(d, "real-in")
    os.makedirs(real, exist_ok=True)
    rb = replay.read_push(srcs[0])
    rb["vr"]["tg"], rb["tex"] = 1.0, rb["src"]
    for f in ("frame.words", "snap.bin"):
        replay.link(os.path.join(srcs[0], f), os.path.join(real, f))
    replay.write_console_txt(real, rb, rb["hdr"])
    for slot, bd, gen in [(i, bd, i) for i, bd in enumerate(srcs)] + [(2, real, -1)]:
        b = replay.read_push(bd)
        rw, rh, rn = b["rw"], b["rh"], b["rw"] * b["rh"]
        out = os.path.join(d, "out", f"made-{slot}")
        replay.replay_block(bd, b, out, spv, prep=True, probe=False)  # the "console": its eye texture and depth
        words = lambda p: np.fromfile(p, np.uint32)  # noqa: E731
        head = np.zeros(replay.HDR_WORDS, np.uint32)
        head[:5] = [b["seq"] & 0xffffffff, b["src"][0], b["src"][1], b["fovea"], b["hud"]]
        parts = [head, words(os.path.join(bd, "gen.words" if gen >= 0 else "frame.words")),
                 words(os.path.join(bd, "gendil.bin")) if gen >= 0 else words(out + ".dil"), words(out + ".stabz"),
                 np.full(2 * rn, 0xdeadbeef, np.uint32) if gen >= 0 else words(os.path.join(bd, "snap.bin"))]
        blob = np.concatenate(parts)
        assert blob.size == replay.HDR_WORDS + W4 * H4 + 5 * rn, blob.size
        blob.tofile(os.path.join(d, f"ps5-vrcap-{slot}.bin"))
        os.replace(out + ".eye", os.path.join(d, f"ps5-vrcap-eye-{slot}.bin" if gen >= 0 else "ps5-vrcap-eye.bin"))
        hexw = lambda ws: " ".join(f"{w:08x}" for w in ws)  # noqa: E731
        lines.append(f"{slot} seq {b['seq']} ring {max(gen, 0)} rw {rw} rh {rh} classic 1 tex {b['src'][0]}x{b['src'][1]} "
                     f"fovea {b['fovea']:08x} hud {b['hud']:08x} eye 1 gen {gen} | phase0 {b['phase0']:08x} phase1 "
                     f"{b['phase1']:08x} | vr {hexw(replay.encode(b['vr'], replay.VR_FIELDS, replay.VR_FLOATS))} | prep "
                     f"{hexw(replay.encode(b['prep'], replay.PREP_FIELDS, replay.PREP_FLOATS))}")
        pairs.append(b)
    ew, eh, gw, tw = replay.geometry(pairs[0]["vr"])
    open(os.path.join(d, "ps5-vrcap-index.txt"), "w").write(
        f"vrcap 1 blocks {len(lines)} hdr_words {replay.HDR_WORDS} eye_w {ew} eye_h {eh} guard {gw} tex_w {tw} gen 1\n" +
        "\n".join(lines) + "\n")
    replay.prepare(d)
    replay.cmd_check(argparse.Namespace(name=a.name))
    bad = 0
    for bd in replay.block_dirs(d):
        k = os.path.basename(bd)
        mine = np.fromfile(os.path.join(d, "out", f"check-{k}.eye"), np.uint32)
        theirs = np.fromfile(replay.console_eye(d, bd), np.uint32)
        same = mine.size == theirs.size and bool((mine == theirs).all())
        bad += not same
        print(f"round trip, pair {k} ({replay.pair_name(replay.read_push(bd))}): "
              f"{'the same eye words' if same else 'DIFFERENT'}")
    sys.exit(1 if bad else 0)


ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
sp = ap.add_subparsers(dest="cmd", required=True)
p = sp.add_parser("make")
p.add_argument("name")
p.add_argument("--eye-scale", type=float, default=1.4, help="vr.inc VR_EYE_SCALE_DEFAULT")
p.add_argument("--render", default="1728x972", help="the render size (PSSR 45 %% on a Pro: 1728x972)")
p.add_argument("--step", type=float, default=0.05, help="metres the camera moves right each frame")
p.add_argument("--frames", type=int, default=3, help="frames (blocks)")
p.add_argument("--sway", type=float, default=0, help="sway with this period (frames) instead of walking")
p.add_argument("--gen", type=float, default=0, help="blocks after the first: a generated pair at this t (0 < t < 1)")
p.add_argument("--flash", type=int, default=0, help="the light at 0.6 before this frame, full from it on")
p.add_argument("--jitter", action="store_true", help="the depth sampled +-0.5 render px off, another point a frame")
p.add_argument("--busy", action="store_true", help="a hard checker on the wall")
p.add_argument("--mover", type=float, default=0, help="a striped panel sliding along the wall, metres a frame")
p.add_argument("--pole-walk", help="V,STOP: the pole moves V metres a frame until frame STOP")
p.set_defaults(fn=cmd_make)
p = sp.add_parser("score")
p.add_argument("name")
p.add_argument("tags", nargs="+")
p.set_defaults(fn=cmd_score)
p = sp.add_parser("gencap", help="the generated-pairs capture's round trip (the module docstring)")
p.add_argument("name")
p.add_argument("sets", nargs="+", help="one or two --gen sets of the same walk (two: slots 0 and 1)")
p.add_argument("--block", type=int, default=1, help="their block (default 1)")
p.set_defaults(fn=cmd_gencap)
if __name__ == "__main__":
    a = ap.parse_args()
    a.fn(a)
