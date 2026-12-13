"""VR stereo replay: capture a few real frames on the console with everything VIVR's eye pass read (vrcap.inc), then run
that pass (native/m3b3/vrstereo.comp) on the PC - lavapipe in Docker - as often as needed, with any edit to it, and look
at the eye pair and its holes. README.md next to this file has the whole workflow.

  python3 -I native/tools/replay/replay.py capture <name>   arm /data/vivr/ps5-fg-vr-capture, wait, fetch, prepare
  python3 -I native/tools/replay/replay.py build            docker image (once) + shaders + host from the live sources
  python3 -I native/tools/replay/replay.py run <name> [--block k] [--comp f] [--flags hex] [--not hex] [--set f=v] ...
  python3 -I native/tools/replay/replay.py check <name>     the last block replayed as on the console, against the
                                                            console's own eye texture (a generated-pairs capture:
                                                            every pair)
  python3 -I native/tools/replay/replay.py capture <name> --gen   one block's generated pairs and its real pair
  python3 -I native/tools/replay/replay.py pairs <name> --crop x,y,w,h   those pairs replayed: PNGs, a strip sheet
                                                            of the crop, the bar / pale / gap numbers per pair
  python3 -I native/tools/replay/replay.py list             captured and synthetic sets
  python3 -I native/tools/replay/replay.py selftest-start <name>   the start history's round trip, no console needed

A capture with the start history (vrcap.inc vrcap_hist: ps5-vrcap-hist.bin, "hist" in the index) is prepared into
start.* beside in/: run and check then replay its first block from the console's history fill, depth steadying and
outer colours as they were, and each next block from the last one's replay (score.py too: the history fill).

Sets live in native/m3b3/runs/vr-<name>/ (gitignored). The console is reached over its FTP server (PS5_FTP_PORT or
"ftp_port" in native/tools/local.json, default 2120); its address is PS5_HOST or "host" there.
REPLAY_NATIVE=1 runs on this PC without Docker (glslangValidator, spirv-val, g++, the Vulkan headers and loader, and
lavapipe named by VK_DRIVER_FILES).
"""
import argparse
import fcntl
import ftplib
import hashlib
import io
import os
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import localcfg  # noqa: E402

import numpy as np  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
RUNS = os.path.join(REPO, "native", "m3b3", "runs")
VIVR = "/data/vivr"
SWITCH = f"{VIVR}/ps5-fg-vr-capture"  # vrcap.inc VRCAP_FLAG
GEN_SWITCH = f"{VIVR}/ps5-fg-vrcap-gen"  # vrcap.inc VRCAP_GEN_FLAG: one block's generated pairs and its real pair
VR_LOG = f"{VIVR}/ps5-vr.txt"
W4, H4 = 3840, 2160
HDR_WORDS = 64  # vrcap.comp
HIST_FILE = "ps5-vrcap-hist.bin"  # the start history (vrcap.inc vrcap_hist)
HIST_MODE, HIST_FILL, HIST_STAB = 16, 32, 64  # its parts (the index's "hist", vrcap.comp pc.parts)
OUTER_WORDS = 256  # vr.inc VR_OUTER_WORDS
IMAGE = "vivr-replay"
BUILD = "native/tools/replay/build"
NATIVE = os.environ.get("REPLAY_NATIVE") == "1"

# vr.inc vr_stereo_push, word by word (vrstereo.comp's push constants)
VR_FIELDS = (["seq", "slot", "rw", "rh", "sx", "sy", "near_z", "k", "cap", "flags", "phase", "tw"] +
             [f"fov{i}" for i in range(6)] + [f"rot{i}" for i in range(9)] + ["sharp", "white", "stab", "tg", "eye_geom"])
VR_FLOATS = {"sx", "sy", "near_z", "k", "cap", "tw", "sharp", "white", "tg"} | {f"fov{i}" for i in range(6)} | \
    {f"rot{i}" for i in range(9)}
# mvfg.inc fg_push_c (mvfg_classic.comp's)
PREP_FIELDS = (["seq", "ntimes", "t0", "t1", "t", "half_", "hud_mask", "stale", "rw", "rh", "dw", "dh", "sx", "sy",
                "near_z", "stab"] + [f"q_ab{i}" for i in range(4)] + [f"q_prev{i}" for i in range(4)] + ["tan0", "tan1"])
PREP_FLOATS = {"t0", "t1", "t", "sx", "sy", "near_z", "tan0", "tan1"} | {f"q_ab{i}" for i in range(4)} | \
    {f"q_prev{i}" for i in range(4)}


def f2w(x):
    return struct.unpack("<I", struct.pack("<f", float(x)))[0]


def w2f(w):
    return struct.unpack("<f", struct.pack("<I", int(w)))[0]


def decode(words, fields, floats):
    return {k: (w2f(w) if k in floats else int(w)) for k, w in zip(fields, words)}


def encode(d, fields, floats):
    return [f2w(d[k]) if k in floats else int(d[k]) & 0xffffffff for k in fields]


def geometry(vr):
    """the eye geometry packed in eye_geom: eye width, height, guard band, texture width"""
    g = vr["eye_geom"]
    ew, eh, gw = (g & 0x3ff) * 32, ((g >> 10) & 0x3ff) * 8, ((g >> 20) & 0x7f) * 32
    return ew, eh, gw, 2 * ew + 3 * gw


# ---------------------------------------------------------------- console (FTP)
class Console:
    """the console's FTP server: read, size, put, delete"""

    def __init__(self):
        self.host = localcfg.require_host(None)
        self.port = int(localcfg.value("ftp_port") or 2120)

    def _ftp(self):
        f = ftplib.FTP()
        f.connect(self.host, self.port, timeout=30)
        f.login()
        f.voidcmd("TYPE I")
        return f

    def size(self, path):
        with self._ftp() as f:
            try:
                return f.size(path) or 0
            except ftplib.error_perm:
                return 0

    def read(self, path, offset=0):
        buf = io.BytesIO()
        with self._ftp() as f:
            try:
                f.retrbinary("RETR " + path, buf.write, rest=offset or None)
            except ftplib.error_perm:
                return ""
        return buf.getvalue().decode("utf-8", "replace")

    def download(self, src, dest):
        with self._ftp() as f, open(dest, "wb") as out:
            f.retrbinary("RETR " + src, out.write, blocksize=1 << 20)

    def put(self, path, text=""):
        with self._ftp() as f:
            f.storbinary("STOR " + path, io.BytesIO(text.encode()))

    def delete(self, path):
        with self._ftp() as f:
            try:
                f.delete(path)
            except ftplib.error_perm:
                try:
                    f.rmd(path)  # a switch made as a folder (the menu's are)
                except ftplib.error_perm:
                    pass


# ---------------------------------------------------------------- sets
def run_dir(name):
    return os.path.join(RUNS, "vr-" + name)


def parse_index(text):
    """ps5-vrcap-index.txt (vrcap.inc vrcap_save) -> (geometry line, blocks)"""
    lines = [ln for ln in text.splitlines() if ln.strip()]
    if not lines or not lines[0].startswith("vrcap "):
        sys.exit("not a VR capture index (vrcap.inc)")
    head = lines[0].split()
    geo = dict(zip(head[2::2], map(int, head[3::2])))
    blocks = []
    for ln in lines[1:]:
        meta, ph, vr, prep = [p.split() for p in ln.split("|")]
        b = dict(zip(meta[1::2], meta[2::2]))
        b["i"] = int(meta[0])
        for k in ("seq", "ring", "rw", "rh", "classic", "eye"):
            b[k] = int(b[k])
        b["gen"] = int(b.get("gen", -1))  # a generated-pairs capture: the pair's generated image, -1 the real pair
        b["tex"] = tuple(map(int, b["tex"].split("x")))
        b["fovea"], b["hud"] = int(b["fovea"], 16), int(b["hud"], 16)
        b["phase0"], b["phase1"] = int(ph[1], 16), int(ph[3], 16)
        b["vr"] = decode([int(x, 16) for x in vr[1:]], VR_FIELDS, VR_FLOATS)
        b["prep"] = decode([int(x, 16) for x in prep[1:]], PREP_FIELDS, PREP_FLOATS)
        blocks.append(b)
    return geo, blocks


def eye_rgb(words, ten_bit):
    """eye texture words -> 8-bit RGB: 2:10:10:10 (vrstereo.comp flags bit 2) or RGBA8"""
    if ten_bit:
        return np.stack([(((words >> s) & 1023) * (255.0 / 1023.0) + 0.5).astype(np.uint8) for s in (0, 10, 20)], -1)
    return np.stack([((words >> s) & 255).astype(np.uint8) for s in (0, 8, 16)], -1)


def split_eyes(tex, vr):
    """an eye texture (eye_h x tex_w) -> left, right (the guard bands left out)"""
    ew, eh, gw, tw = geometry(vr)
    t = tex.reshape(eh, tw, *tex.shape[1:]) if tex.ndim == 1 else tex
    return t[:, gw:gw + ew], t[:, 2 * gw + ew:2 * gw + 2 * ew]


_PQ = (2610 / 16384, 2523 / 4096 * 128, 3424 / 4096, 2413 / 4096 * 32, 2392 / 4096 * 32)
_M2020 = np.array([[1.6605, -0.5876, -0.0728], [-0.1246, 1.1329, -0.0083], [-0.0182, -0.1006, 1.1187]], np.float32)


def frame_rgb(words, hdr):
    """4K frame words -> 8-bit sRGB for viewing (upstream's replay.py to_rgb: 10-bit PQ BT.2020 tone-mapped)"""
    if not hdr:
        return np.stack([((words >> s) & 255).astype(np.uint8) for s in (0, 8, 16)], -1)
    m1, m2, c1, c2, c3 = _PQ
    e = np.stack([((words >> s) & 1023).astype(np.float32) / 1023.0 for s in (0, 10, 20)], -1)
    p = np.power(e, 1 / m2)
    lin = np.clip((10000.0 * np.power(np.maximum(p - c1, 0) / (c2 - c3 * p), 1 / m1)) @ _M2020.T, 0, None) / 203.0
    lin = lin / (1.0 + lin / 4.0) * 1.25
    s = np.where(lin <= 0.0031308, 12.92 * lin, 1.055 * np.power(np.clip(lin, 0, 1), 1 / 2.4) - 0.055)
    return (np.clip(s, 0, 1) * 255 + 0.5).astype(np.uint8)


def block_dirs(d):
    """a prepared set's blocks: in/<k>/ folders, in order"""
    base = os.path.join(d, "in")
    if not os.path.isdir(base):
        return []
    return [os.path.join(base, k) for k in sorted(os.listdir(base), key=int) if k.isdigit()]


def read_push(bd):
    """a block's console.txt (prepare / synth.py) -> its settings"""
    t = {}
    for ln in open(os.path.join(bd, "console.txt")).read().splitlines():
        k, *v = ln.split()
        t[k] = v
    b = {"rw": int(t["rw"][0]), "rh": int(t["rh"][0]), "src": tuple(map(int, t["src"])), "fovea": int(t["fovea"][0], 16),
         "hud": int(t["hud"][0], 16), "phase0": int(t["phase0"][0], 16), "phase1": int(t["phase1"][0], 16),
         "vr": decode([int(x, 16) for x in t["vr"]], VR_FIELDS, VR_FLOATS),
         "prep": decode([int(x, 16) for x in t["prep"]], PREP_FIELDS, PREP_FLOATS),
         "hdr": int(t["hdr"][0]), "seq": int(t["seq"][0]), "gen": int(t["gen"][0]) if "gen" in t else -1}
    return b


def write_push(path, b, prep, hist=None, extra=None):
    """the host's push.txt for one replay of a block; hist (with phase1 bit 2): the last block's history prefix
    relative to the repository, or "-" (none); extra: more lines (--ui's "frame" and "ui")"""
    with open(path, "w") as f:
        f.write(f"rw {b['rw']} rh {b['rh']}\nsrc {b['src'][0]} {b['src'][1]}\n")
        f.write("vr " + " ".join(f"{w:08x}" for w in encode(b["vr"], VR_FIELDS, VR_FLOATS)) + "\n")
        f.write(f"phase0 {b['phase0']:08x}\nphase1 {b['phase1']:08x}\nfovea {b['fovea']:08x}\nhud {b['hud']:08x}\n")
        f.write("prep " + ("1 " + " ".join(f"{w:08x}" for w in encode(b["prep"], PREP_FIELDS, PREP_FLOATS)) if prep
                           else "0") + "\n")
        if hist:
            f.write(f"hist {hist}\n")
        for ln in extra or []:
            f.write(ln + "\n")


def write_console_txt(bd, b, hdr):
    with open(os.path.join(bd, "console.txt"), "w") as f:
        f.write(f"seq {b['seq']}\nrw {b['rw']}\nrh {b['rh']}\nsrc {b['tex'][0]} {b['tex'][1]}\nhdr {hdr}\n")
        f.write(f"fovea {b['fovea']:08x}\nhud {b['hud']:08x}\nphase0 {b['phase0']:08x}\nphase1 {b['phase1']:08x}\n")
        f.write("vr " + " ".join(f"{w:08x}" for w in encode(b["vr"], VR_FIELDS, VR_FLOATS)) + "\n")
        f.write("prep " + " ".join(f"{w:08x}" for w in encode(b["prep"], PREP_FIELDS, PREP_FLOATS)) + "\n")
        if b.get("gen", -1) >= 0:
            f.write(f"gen {b['gen']}\n")


def link(src, dest):
    """dest -> src, a relative link (a generated pair's folder shares its block's real frame, depth and snapshot)"""
    if os.path.lexists(dest):
        os.remove(dest)
    os.symlink(os.path.relpath(src, os.path.dirname(dest)), dest)


def console_eye(d, bd):
    """the console's eye texture of block folder bd: its own (a generated-pairs capture), or the set's (the last
    block's); None without one"""
    own = os.path.join(bd, "console-eye.words")
    if os.path.exists(own):
        return own
    top = os.path.join(d, "console-eye.words")
    return top if os.path.exists(top) and bd == block_dirs(d)[-1] else None


def pair_name(b):
    """a block's pair in words: the real one, or a generated one with its content time"""
    return "real" if b["vr"]["tg"] >= 1.0 else f"gen t={b['vr']['tg']:.3f}"


def prepare(d):
    """the fetched ps5-vrcap-* files -> in/<k>/ (frame.words, dil.bin, stabz.bin, snap.bin, console.txt), frame-<k>.png,
    and the console's eye pair of the last block (console-eye.words, console-L.png, console-R.png).
    A generated-pairs capture (vrcap.inc VRCAP_GEN_FLAG: the index's "gen 1") is one block: its generated pairs, then
    its real pair. A generated pair's folder has gen.words and gendil.bin (the generated image and the generator's
    level 0 its eye pass read: replay_vrstereo takes them for the pair), its own stabz.bin and console-eye.words, and
    links to the real pair's frame.words, dil.bin and snap.bin (the block's: the history pass and --prep read them)"""
    geo, blocks = parse_index(open(os.path.join(d, "ps5-vrcap-index.txt")).read())
    real = [b for b in blocks if b["gen"] < 0]
    if geo.get("gen") and (len(real) != 1 or real[0] is not blocks[-1]):
        sys.exit("a generated-pairs capture without its real pair last (vrcap.inc vrcap_save)")
    for b in blocks[::-1] if geo.get("gen") else blocks:  # the real pair first: the generated ones link to it
        rw, rh, rn = b["rw"], b["rh"], b["rw"] * b["rh"]
        w = np.fromfile(os.path.join(d, f"ps5-vrcap-{b['i']}.bin"), np.uint32)
        if w.size != HDR_WORDS + W4 * H4 + rn * 5:
            sys.exit(f"block {b['i']}: {w.size} words, expected {HDR_WORDS + W4 * H4 + rn * 5} (render {rw}x{rh})")
        if w[0] != (b["seq"] & 0xffffffff):
            sys.exit(f"block {b['i']}: its dispatch did not run (header seq {w[0]}, block {b['seq']})")
        bd = os.path.join(d, "in", str(b["i"]))
        os.makedirs(bd, exist_ok=True)
        o = HDR_WORDS
        frame = w[o:o + W4 * H4]
        o += W4 * H4
        gen = b["gen"] >= 0
        frame.tofile(os.path.join(bd, "gen.words" if gen else "frame.words"))
        w[o:o + 2 * rn].tofile(os.path.join(bd, "gendil.bin" if gen else "dil.bin"))
        w[o + 2 * rn:o + 3 * rn].tofile(os.path.join(bd, "stabz.bin"))
        if gen:
            for f in ("frame.words", "dil.bin", "snap.bin"):
                link(os.path.join(d, "in", str(real[0]["i"]), f), os.path.join(bd, f))
        else:
            w[o + 3 * rn:o + 5 * rn].tofile(os.path.join(bd, "snap.bin"))
        hdr = b["vr"]["flags"] & 1
        write_console_txt(bd, b, hdr)
        Image.fromarray(frame_rgb(frame.reshape(H4, W4), hdr)).save(os.path.join(d, f"frame-{b['i']}.png"))
        if gen and b["eye"]:
            ew, eh, gw, tw = geometry(b["vr"])
            eye = np.fromfile(os.path.join(d, f"ps5-vrcap-eye-{b['i']}.bin"), np.uint32)
            if eye.size != eh * tw:
                sys.exit(f"pair {b['i']}: its eye texture has {eye.size} words, expected {eh * tw}")
            eye.tofile(os.path.join(bd, "console-eye.words"))
            rgb = eye_rgb(eye.reshape(eh, tw), b["vr"]["flags"] & 4)
            for side, img in zip("LR", split_eyes(rgb, b["vr"])):
                Image.fromarray(img).save(os.path.join(d, f"console-{b['i']}-{side}.png"))
    last = blocks[-1]
    ew, eh, gw, tw = geometry(last["vr"])
    eye = np.fromfile(os.path.join(d, "ps5-vrcap-eye.bin"), np.uint32)
    if eye.size == eh * tw:
        eye.tofile(os.path.join(d, "console-eye.words"))
        rgb = eye_rgb(eye.reshape(eh, tw), last["vr"]["flags"] & 4)
        for side, img in zip("LR", split_eyes(rgb, last["vr"])):
            Image.fromarray(img).save(os.path.join(d, f"console-{side}.png"))
    write_start(d, geo, blocks)
    b0 = blocks[0]
    if geo.get("gen"):
        print(f"generated-pairs capture: block {last['seq']}, pairs " +
              ", ".join(f"{b['i']} = {pair_name(b)}{'' if b['eye'] else ' (no console eye texture)'}" for b in blocks))
    print(f"prepared {d}: blocks {[b['seq'] for b in blocks]}, render {b0['rw']}x{b0['rh']}, eyes {ew}x{eh}, "
          f"hdr {b0['vr']['flags'] & 1}, frame image {b0['tex'][0]}x{b0['tex'][1]}")


def repo_rel(p):
    """a path relative to the repository, as the host's push.txt takes it"""
    return os.path.relpath(os.path.abspath(p), REPO).replace(os.sep, "/")


def write_start(d, geo, blocks):
    """ps5-vrcap-hist.bin (vrcap.inc vrcap_hist: what the capture's first block's passes read from the blocks before
    it) -> start.outer (256 words: the last pair's outer fill colours), with the depth steadying's start.stabhist
    (rw x rh rg32f, the history PASS 1 read), with the history fill's start.hist (rw x 2 rh rg32ui: both halves) and
    start.hstate (its 16 state words), and start.txt (the block's seq, the parts, the history pass's calm hold /
    stored guess bits). A capture without it (an older one, or the copy missed): no start.*, as before"""
    for f in ("start.txt", "start.outer", "start.stabhist", "start.hist", "start.hstate"):
        if os.path.exists(os.path.join(d, f)):
            os.remove(os.path.join(d, f))
    parts = geo.get("hist", 0)
    if not parts & HIST_MODE:
        return
    first = blocks[-1] if geo.get("gen") else blocks[0]  # a generated-pairs capture is one block
    rw, rh, rn = first["rw"], first["rh"], first["rw"] * first["rh"]
    w = np.fromfile(os.path.join(d, HIST_FILE), np.uint32)
    want = HDR_WORDS + OUTER_WORDS + (6 * rn if parts & HIST_FILL else 2 * rn if parts & HIST_STAB else 0)
    if w.size != want:
        sys.exit(f"{HIST_FILE}: {w.size} words, expected {want} (render {rw}x{rh}, parts {parts})")
    if (w[0], w[1], w[2], w[3]) != (first["seq"] & 0xffffffff, rw, rh, parts):
        sys.exit(f"{HIST_FILE}: header seq {w[0]} {w[1]}x{w[2]} parts {w[3]}, the capture's first block "
                 f"{first['seq']} {rw}x{rh} parts {parts}")
    o = HDR_WORDS
    w[o:o + OUTER_WORDS].tofile(os.path.join(d, "start.outer"))
    o += OUTER_WORDS
    if parts & HIST_STAB:
        w[o:o + 2 * rn].tofile(os.path.join(d, "start.stabhist"))
    if parts & HIST_FILL:
        w[16:32].tofile(os.path.join(d, "start.hstate"))
        w[o + 2 * rn:o + 6 * rn].tofile(os.path.join(d, "start.hist"))
    flags = geo.get("hist_flags", 0)
    with open(os.path.join(d, "start.txt"), "w") as f:
        f.write(f"seq {first['seq']}\nparts {parts}\nflags {flags}\n")
    print(f"start history of block {first['seq']}: the history fill's " +
          (f"(calm hold {'on' if flags & 128 else 'off'})" if parts & HIST_FILL else "not (off, or starting again)") +
          f", the depth steadying's {'too' if parts & HIST_STAB else 'not'}, the outer fill's colours")


def read_start(d):
    """prepare's start.txt -> {seq, parts, flags, prefix} (the console's history before the capture's first block), or
    None"""
    p = os.path.join(d, "start.txt")
    if not os.path.exists(p):
        return None
    t = dict(ln.split(None, 1) for ln in open(p).read().splitlines() if ln.strip())
    return {"seq": int(t["seq"]), "parts": int(t["parts"]), "flags": int(t["flags"]), "prefix": os.path.join(d, "start")}


def chain_plan(d, blocks, sel, uses):
    """the blocks to replay for the selected ones, in the set's order, and the start (read_start): with a start, a
    selected block whose replay uses a history (uses(bd): the history fill on, or --prep) needs the real blocks from
    the capture's first one up to it, replayed in turn as the console ran them. Without a start: sel, as before"""
    st = read_start(d)
    if not st or not any(uses(bd) for bd in sel):
        return sel, None
    seq = {bd: read_push(bd)["seq"] for bd in blocks}
    top = max(seq[bd] for bd in sel)
    need = set(sel) | {bd for bd in blocks if read_push(bd)["gen"] < 0 and st["seq"] <= seq[bd] < top}
    return [bd for bd in blocks if bd in need], st


def chain_inputs(st, b, done, prep):
    """a block's history inputs with a start: (hist prefix or None, extra push.txt lines) - the console's for the
    capture's first block, the last block's replay (done: seq -> its real pair's output prefix) for the next ones"""
    if not st:
        return None, []
    if b["seq"] == st["seq"]:
        src, fill, stab = st["prefix"], st["parts"] & HIST_FILL, st["parts"] & HIST_STAB
    elif b["seq"] - 1 in done:
        src = done[b["seq"] - 1]
        fill, stab = os.path.exists(src + ".hist"), os.path.exists(src + ".stabhist")
    else:
        return None, []
    hist = (src if fill else "-") if b["phase1"] & 4 else None
    return hist, ([f"stabhist {repo_rel(src + '.stabhist')}"] if prep and stab else [])


def calm_note(st):
    """the start's history pass settings against this replay's (REPLAY_CALM, REPLAY_SPRITE): a line when they differ"""
    con = "calm hold" if st["flags"] & 128 else "stored guess" if st["flags"] & 8 else "neither"
    mine = "calm hold" if os.environ.get("REPLAY_CALM") else "stored guess" if os.environ.get("REPLAY_SPRITE") else \
        "neither"
    if con != mine:
        return (f"check: the console's history pass ran with {con}, this replay's with {mine} (REPLAY_CALM / "
                f"REPLAY_SPRITE): the start history is the console's own")
    return None


def cmd_capture(a):
    d = run_dir(a.name)
    os.makedirs(d, exist_ok=True)
    con = Console()
    start = con.size(VR_LOG)
    if a.gen:
        con.put(GEN_SWITCH)  # read at the arm, through the module's switch table (looked at every 0.25 s)
        time.sleep(1)
    con.put(SWITCH, a.parts or "")
    print("armed", time.strftime("%H:%M:%S"), "- waiting for 'vrcap: saved' in", VR_LOG, flush=True)
    try:
        for _ in range(a.wait):
            log = con.read(VR_LOG, start)
            if "vrcap: saved" in log:
                break
            bad = [ln for ln in log.splitlines() if "vrcap:" in ln and ("giving up" in ln or "FAILED" in ln or
                                                                         "no eye pairs" in ln)]
            if bad:
                sys.exit("capture failed: " + bad[-1])
            time.sleep(1)
        else:
            sys.exit(f"no capture in {a.wait} s (a build with vrcap.inc, the game running in VR?)")
    finally:
        con.delete(SWITCH)
        if a.gen:
            con.delete(GEN_SWITCH)
    if a.parts:
        print("\n".join(ln for ln in log.splitlines() if "vrcap:" in ln))
        print(f"bisect capture ({a.parts}) done; not fetched")
        return
    print("saved; fetching", flush=True)
    index = con.read(f"{VIVR}/ps5-vrcap-index.txt")
    open(os.path.join(d, "ps5-vrcap-index.txt"), "w").write(index)
    geo, blocks = parse_index(index)
    for f in [f"ps5-vrcap-{b['i']}.bin" for b in blocks] + ["ps5-vrcap-eye.bin"] + \
            [f"ps5-vrcap-eye-{b['i']}.bin" for b in blocks if b["gen"] >= 0 and b["eye"]] + \
            ([HIST_FILE] if geo.get("hist", 0) & HIST_MODE else []):
        con.download(f"{VIVR}/{f}", os.path.join(d, f))
    prepare(d)


def docker(*cmd, env=None):
    """a command of the replay, in the vivr-replay image - or with REPLAY_NATIVE=1 on this PC, from the repository"""
    if NATIVE:
        return subprocess.run(list(cmd), cwd=REPO, env={**os.environ, "REPLAY_ROOT": REPO, **(env or {})},
                              capture_output=True, text=True)
    e = [x for k, v in (env or {}).items() for x in ("-e", f"{k}={v}")]
    if os.environ.get("REPLAY_GPU") == "1":
        # this PC's NVIDIA GPU instead of lavapipe (docker --gpus all with NVIDIA's container toolkit; 2026-12-11).
        # Faster; lavapipe stays the reference: a GPU run's pictures are not promised bit for bit the same
        # NVIDIA's own manifest names libGLX_nvidia, which gives no Vulkan without X: its EGL library does
        icd = os.path.join(REPO, BUILD, "nvidia_egl_icd.json")
        os.makedirs(os.path.dirname(icd), exist_ok=True)
        with open(icd, "w") as f:
            f.write('{"file_format_version":"1.0.1","ICD":{"library_path":"libEGL_nvidia.so.0","api_version":"1.3.0"}}\n')
        e = ["--gpus", "all", "-e", "NVIDIA_DRIVER_CAPABILITIES=all",
             "-e", f"VK_ICD_FILENAMES=/work/{os.path.relpath(icd, REPO)}", *e]
    return subprocess.run(["docker", "run", "--rm", "--user", f"{os.getuid()}:{os.getgid()}", "-v", f"{REPO}:/work",
                           "-w", "/work", *e, IMAGE, *cmd], capture_output=True, text=True)


def stereo_spv(comp):
    """where vrstereo.comp's SPIR-V is (relative to the repository) and the build's settings for it: the tree's, or
    with comp another one (copied under build/ so the image sees it), compiled into a folder of its own"""
    if not comp:
        return BUILD, {}
    src = open(comp, "rb").read()
    sub = f"{BUILD}/comp-{hashlib.sha256(src).hexdigest()[:8]}"
    os.makedirs(os.path.join(REPO, sub), exist_ok=True)
    open(os.path.join(REPO, sub, "vrstereo.comp"), "wb").write(src)
    return sub, {"VRSTEREO_COMP": f"{sub}/vrstereo.comp", "VRSTEREO_OUT": sub}


def build(comp=None, quiet=False):
    if not NATIVE and subprocess.run(["docker", "image", "inspect", IMAGE], capture_output=True).returncode != 0:
        subprocess.run(["docker", "build", "-t", IMAGE, HERE], check=True)
    sub, env = stereo_spv(comp)
    with open("/tmp/vivr-build.lock", "w") as lock:  # one build at a time across the worktrees (AGENTS.md "Build")
        fcntl.flock(lock, fcntl.LOCK_EX)
        r = docker("bash", "native/tools/replay/build.sh", env=env)
    if r.returncode or not quiet:
        sys.stdout.write(r.stdout + r.stderr)
    if r.returncode:
        sys.exit(r.returncode)
    return sub


def cmd_build(a):
    build(a.comp)


# vrstereo.comp extras(): --set name=value -> (mask, shift) of its bits (outer: levels 1-3 bits 0-1, MAX bit 3)
EXTRAS = {"outer": (0xb, 0), "uifix": (1, 2), "thinsky": (1, 4), "ovfovea": (1, 7),
          "fillnext": (1, 8),
          "thin": (1, 21), "soft": (1, 22)}


def settings(b, a):
    """a block's push constants for a replay: the console's, with what the replay cannot reproduce taken out (below),
    then --flags / --not / --set. Without --console: no UI layer bits (it is not captured; the replay's is
    transparent), no HUD boxes, no banner / panel (flags bits 1, 6; phase0 bit 6; phase1 bits 4, 7; stab bit 1), no
    history fill (phase1 bits 2, 3: it needs the blocks before; score.py's phase1-or 4 runs it over the set),
    the console's gap fill back to the default blur (flags bit 3 mirror, phase1 bits 8-14 fill and edges, bit 15 HDR's
    kept: a variant's bits are OR'd onto these; Gap AA / Gap rows off, eye_geom bits 27-28, --set gapaa=1/2/3 puts them
    on), the head pose fixed (rot = identity, no roll: stab bits 16-31, no aiming eye: stab
    bits 2-7) and foveation off (fovea word 0) unless --fovea."""
    b = {**b, "vr": dict(b["vr"]), "prep": dict(b["prep"])}
    vr, captured_fovea = b["vr"], b["fovea"]
    if not a.console:
        vr["flags"] &= ~(2 | 8 | 64)
        b["phase0"] &= ~64
        b["phase1"] &= ~(4 | 8 | 16 | 128 | 0x7f00)
        vr["eye_geom"] &= ~0x18000000
        vr["stab"] &= 0xff01  # keeps bit 0 (steadied depth) and 8-15 (HUD pull, unused without bit 1)
        for i in range(9):
            vr[f"rot{i}"] = 1.0 if i % 4 == 0 else 0.0
        b["fovea"], b["hud"] = 0, 0
    if a.fovea is not None:
        b["fovea"] = captured_fovea if a.fovea == "console" else int(a.fovea, 16)
    vr["flags"] = (vr["flags"] | int(a.flags, 16)) & ~int(a.not_flags, 16)
    for s in a.set or []:
        k, v = s.split("=", 1)
        if k in ("phase0", "phase1", "fovea", "hud"):
            b[k] = int(v, 0)
        elif k == "proj":  # the projection's pk: fov2 = fov0 x pk (vrstereo.comp win_th), as vr_record_begin sets it
            vr["fov2"] = w2f(f2w(vr["fov0"] * float(v)))
        elif k in EXTRAS:  # vrstereo.comp extras(): XOR'd into fov3's low bits (outer 0-1 and 3 as one level)
            x = f2w(vr["fov3"]) ^ f2w(vr["fov1"])
            lv = int(v, 0)
            if k == "outer":
                lv = lv & 3 | (8 if lv & 4 else 0)
            mask, shift = EXTRAS[k]
            x = x & ~(mask << shift) | (lv & mask) << shift
            vr["fov3"] = w2f(f2w(vr["fov1"]) ^ x)
        elif k in ("fill", "edges"):  # the gap fill (phase1 bits 8-10) and its edges' width (bits 11-14)
            sh, mask = (8, 7) if k == "fill" else (11, 15)
            b["phase1"] = (b["phase1"] & ~(mask << sh)) | ((int(v, 0) & mask) << sh)
        elif k == "band":  # the gap band's width, 0-7 eye px (eye_geom bits 29-31)
            vr["eye_geom"] = (vr["eye_geom"] & 0x1fffffff) | ((int(v, 0) & 7) << 29)
        elif k == "gapaa":  # vrgapaa.comp: 1 Gap AA, 2 Gap rows, 3 both (eye_geom bits 27-28)
            vr["eye_geom"] = (vr["eye_geom"] & ~0x18000000) | ((int(v, 0) & 3) << 27)
        elif k in vr:
            vr[k] = float(v) if k in VR_FLOATS else int(v, 0)
        elif k.startswith("prep.") and k[5:] in b["prep"]:
            b["prep"][k[5:]] = float(v) if k[5:] in PREP_FLOATS else int(v, 0)
        else:
            sys.exit(f"--set {k}: not a push constant ({', '.join(VR_FIELDS)}, phase0, phase1, fovea, hud, prep.<field>)")
    return b


def replay_block(bd, b, out, spv, prep=False, probe=True, threads=None, hist_prev=None, extra=None):
    """one replay of a block: <out>.eye (+ .holes with the probe; + .dil .stabz with prep). The stderr lines.
    hist_prev (with phase1 bit 2, the history fill): the last block's replay prefix (its .hist, .hstate), or "-"
    (none)"""
    rel = lambda p: os.path.relpath(p, REPO).replace(os.sep, "/")  # noqa: E731
    push = out + ".push.txt"
    hist = (hist_prev if hist_prev == "-" else rel(hist_prev)) if hist_prev else None
    write_push(push, b, prep, hist, extra)
    env = {"LP_NUM_THREADS": str(threads)} if threads else {}
    env.update({k: v for k, v in os.environ.items() if k.startswith("REPLAY_") and k != "REPLAY_NATIVE"})  # the host's
    r = docker(f"{BUILD}/replay_vrstereo", rel(bd), rel(push), spv, rel(out), *(["probe"] if probe else []), env=env)
    if r.returncode:
        sys.exit(f"replay_vrstereo failed:\n{r.stdout}{r.stderr}")
    return r.stderr


def load_eyes(out, vr):
    """a replay's eye texture -> (left, right) RGB, and its hole words (eye_h x 2 eye_w) or None"""
    ew, eh, gw, tw = geometry(vr)
    tex = np.fromfile(out + ".eye", np.uint32).reshape(eh, tw)
    L, R = split_eyes(eye_rgb(tex, vr["flags"] & 4), vr)
    holes = np.fromfile(out + ".holes", np.uint32).reshape(eh, 2 * ew) if os.path.exists(out + ".holes") else None
    return L, R, holes


def hole_sheet(L, R, holes):
    """both eyes side by side, the hole pixels in red over the picture dimmed"""
    img = np.concatenate([L, R], 1).astype(np.uint16)
    m = holes != 0
    img[m] = (img[m] // 3 + np.array([170, 0, 0])).clip(0, 255)
    return img.astype(np.uint8)


def cmd_run(a):
    d = run_dir(a.name)
    blocks = block_dirs(d)
    if not blocks:
        sys.exit(f"{d}: no prepared blocks (replay.py capture, or synth.py make)")
    sel = blocks if a.block == "all" else [blocks[int(a.block) if a.block else -1]]
    spv = build(a.comp, quiet=True) if not a.no_build else stereo_spv(a.comp)[0]
    tag = a.tag or "base"
    os.makedirs(os.path.join(d, "out"), exist_ok=True)
    uses = lambda bd: a.prep or settings(read_push(bd), a)["phase1"] & 4  # noqa: E731
    plan, st = chain_plan(d, blocks, sel, uses)
    if st and calm_note(st):
        print(calm_note(st))
    done = {}
    for bd in plan:
        k = os.path.basename(bd)
        b = settings(read_push(bd), a)
        prep = a.prep or not os.path.exists(os.path.join(bd, "dil.bin"))
        out = os.path.join(d, "out", f"{tag}-{k}")
        t0 = time.time()
        extra = ui_layer(bd, out, a.ui, b["vr"]["flags"] & 1) if a.ui else None
        if a.outer:
            extra = (extra or []) + ["outer " + os.path.relpath(os.path.abspath(a.outer), REPO).replace(os.sep, "/")]
        hist, more = chain_inputs(st, b, done, prep)
        if st:
            extra = (extra or []) + more
            if b["gen"] < 0:
                done[b["seq"]] = out
        sys.stdout.write(replay_block(bd, b, out, spv, prep=prep, hist_prev=hist, extra=extra))
        L, R, holes = load_eyes(out, b["vr"])
        Image.fromarray(L).save(out + "-L.png")
        Image.fromarray(R).save(out + "-R.png")
        if holes is not None:
            sheet = hole_sheet(L, R, holes)
            Image.fromarray(sheet).resize((sheet.shape[1] // 2, sheet.shape[0] // 2), Image.LANCZOS).save(
                out + "-holes.png")
        if a.crop:
            x0, y0, w, h = map(int, a.crop.split(","))
            Image.fromarray(np.concatenate([L[y0:y0 + h, x0:x0 + w], R[y0:y0 + h, x0:x0 + w]], 1)).save(out + "-crop.png")
        if prep and os.path.exists(os.path.join(bd, "dil.bin")):
            compare_prep(bd, out, b, bool(more) if st else False)
        print(f"block {k}: replayed in {time.time() - t0:.0f} s -> {out}-L.png, -R.png, -holes.png", flush=True)


def ui_layer(bd, out, png, hdr):
    """--ui: a 3840x2160 RGBA PNG (straight alpha) as the game's UI layer (premultiplied RGBA8, <out>.ui.words), and
    the block's frame with it blended in as the game does (<out>.frame.words; SDR captures only) - push.txt lines"""
    if hdr:
        sys.exit("--ui: an SDR capture only (the HDR frame's UI blend is not modelled)")
    rel = lambda p: os.path.relpath(p, REPO).replace(os.sep, "/")  # noqa: E731
    def load(path):
        u = np.asarray(Image.open(path).convert("RGBA"), np.float32) / 255.0
        if u.shape[:2] != (H4, W4):
            sys.exit(f"--ui: {path} is {u.shape[1]}x{u.shape[0]}, not {W4}x{H4}")
        return np.concatenate([u[..., :3] * u[..., 3:], u[..., 3:]], -1)
    # LAYER[:FRAME]: the frame can get another UI than the layer (a generated frame's: the generator's warped UI)
    lp, _, fp = png.partition(":")
    pm = load(lp)
    pf = load(fp) if fp else pm
    pm8 = (pm * 255.0 + 0.5).astype(np.uint8)
    fr = np.fromfile(os.path.join(bd, "frame.words"), np.uint32)[:W4 * H4].reshape(H4, W4)
    rgb = np.stack([((fr >> s) & 255) for s in (0, 8, 16, 24)], -1).astype(np.float32) / 255.0
    rgb[..., :3] = rgb[..., :3] * (1.0 - pf[..., 3:]) + pf[..., :3]
    f8 = (rgb * 255.0 + 0.5).astype(np.uint32)
    (f8[..., 0] | f8[..., 1] << 8 | f8[..., 2] << 16 | f8[..., 3] << 24).astype(np.uint32).tofile(out + ".frame.words")
    w = pm8.astype(np.uint32)
    (w[..., 0] | w[..., 1] << 8 | w[..., 2] << 16 | w[..., 3] << 24).astype(np.uint32).tofile(out + ".ui.words")
    return [f"frame {rel(out + '.frame.words')}", f"ui {rel(out + '.ui.words')}"]


def compare_prep(bd, out, b, from_start=False):
    """--prep on a console set: PASS 1's dilated depth against the captured one (history-free: exact), its steadied
    depth too (the console's had the last block's history; the replay's none - equal only where no depth step is -
    or, from_start, the console's start history or the replay of the block before from it)"""
    n = b["rw"] * b["rh"]
    for f, what in ((".dil", "dilated depth + motion"), (".stabz", "steadied depth")):
        cap = np.fromfile(os.path.join(bd, "dil.bin" if f == ".dil" else "stabz.bin"), np.uint32)
        mine = np.fromfile(out + f, np.uint32)
        same = np.mean(cap == mine) * 100
        print(f"prep: {what}: {same:.3f} % of the words as captured ({n} texels)" +
              (", its history chained from the console's start (start.stabhist)" if from_start and f == ".stabz"
               else ""))


def cmd_check(a):
    """the blocks with a console eye texture (the last one; every pair of a generated-pairs capture) replayed with the
    console's push constants"""
    d = run_dir(a.name)
    sel = [bd for bd in block_dirs(d) if console_eye(d, bd)]
    if not sel:
        sys.exit("no console eye texture in this set")
    a.console, a.flags, a.not_flags, a.set, a.fovea = True, "0", "0", [], None
    spv = build(None, quiet=True)
    os.makedirs(os.path.join(d, "out"), exist_ok=True)
    plan, st = chain_plan(d, block_dirs(d), sel, lambda bd: settings(read_push(bd), a)["phase1"] & 4)
    if st and calm_note(st):
        print(calm_note(st))
    done = {}
    for bd in plan:
        b = settings(read_push(bd), a)
        k = os.path.basename(bd)
        out = os.path.join(d, "out", ("check" if len(sel) == 1 else f"check-{k}") if bd in sel else f"check-chain-{k}")
        hist, _ = chain_inputs(st, b, done, False)
        if st and b["gen"] < 0:
            done[b["seq"]] = out
        sys.stdout.write(replay_block(bd, b, out, spv, probe=False, hist_prev=hist))
        if bd not in sel:
            print(f"check: block {k} replayed for the history the next block starts from")
            continue
        vr = b["vr"]
        ew, eh, gw, tw = geometry(vr)
        mine = np.fromfile(out + ".eye", np.uint32).reshape(eh, tw)
        theirs = np.fromfile(console_eye(d, bd), np.uint32).reshape(eh, tw)
        ml, mr = split_eyes(eye_rgb(mine, vr["flags"] & 4), vr)
        tl, tr = split_eyes(eye_rgb(theirs, vr["flags"] & 4), vr)
        m, t = np.concatenate([ml, mr], 1).astype(np.int16), np.concatenate([tl, tr], 1).astype(np.int16)
        diff = np.abs(m - t).max(-1)
        words = np.mean(np.concatenate(split_eyes(mine, vr), 1) == np.concatenate(split_eyes(theirs, vr), 1)) * 100
        print(f"check: block {k} ({pair_name(b)}): {words:.2f} % of the eye words as the console's; off by more than 2 "
              f"levels {np.mean(diff > 2) * 100:.3f} %, more than 16 {np.mean(diff > 16) * 100:.3f} %, mean "
              f"{diff.mean():.3f}")
        ui = [n for bit, n in ((b["phase0"] & 64, "UI over the world"), (vr["stab"] & 2, "HUD pulled in"),
                               (vr["flags"] & 64, "banner / menu panel")) if bit]
        if ui:
            print("check: on the console " + ", ".join(ui) + " - the game's UI layer, the banner and the panel are not "
                  "captured, so their pixels differ")
        if b["phase1"] & 4 and hist and hist != "-":
            print(f"check: the history fill was on - the replay's history started from the console's before block "
                  f"{st['seq']} (start.hist), each block after it from the replay of the one before")
        elif b["phase1"] & 4 and hist == "-":
            print("check: the history fill was on - its pass started again at this block on the console too (no "
                  "history fill in the start), as the replay's")
        elif b["phase1"] & 4:
            print("check: the history fill was on - the replay's history starts from nothing at this block, so the "
                  "gap pixels it filled on the console differ")
        Image.fromarray((np.clip(diff * 8, 0, 255)).astype(np.uint8)).save(out + "-diff.png")
        print("wrote", out + "-diff.png (8 x the largest channel's difference)")


# ---------------------------------------------------------------- one block's pairs side by side (generated + real)
def luma(rgb):
    return rgb.astype(np.float32) @ np.array([0.299, 0.587, 0.114], np.float32)


def beside(mask, n):
    """per pixel: is a mask pixel within n px to its right / to its left on the row (the pixel itself not counted)"""
    c = np.cumsum(np.pad(mask.astype(np.int32), ((0, 0), (n + 1, n)))[:, :], 1)
    w = mask.shape[1]
    here = c[:, n + 1:n + 1 + w]                      # sum up to and with x
    right = c[:, 2 * n + 1:2 * n + 1 + w] - here      # (x, x + n]
    left = c[:, n:n + w] - c[:, 0:w]                  # [x - n, x)
    return right > 0, left > 0


def bar_stats(img, holes, near):
    """a thin bright bar in a crop (eye px): where it is, how much pale remains lie beside it, and where the gap mask
    (holes: the replay's hole pixels of the same crop, or None) sits against it.
    Levels are luma 0..255: lo the crop's median (the background), hi its 99.5th percentile (the bar); a bar pixel is
    over lo + 0.6 (hi - lo), a pale one between lo + 0.2 (hi - lo) and that. "Beside" = within `near` px of a bar
    pixel on the same row, left (the bar is to its right) or right of it"""
    lum = luma(img)
    lo, hi = float(np.median(lum)), float(np.percentile(lum, 99.5))
    span = hi - lo
    if span < 16:
        return {"lo": lo, "hi": hi, "bar": None}
    bar = lum >= lo + 0.6 * span
    pale = (lum >= lo + 0.2 * span) & ~bar
    xs = np.arange(lum.shape[1], dtype=np.float32)[None, :]
    rows = bar.any(1)
    bar_right, bar_left = beside(bar, near)  # a bar pixel to the right of this one / to its left
    zl, zr = bar_right & ~bar, bar_left & ~bar  # the zones left / right of the bar
    pct = lambda m, z: float(m[z].mean() * 100) if z.any() else 0.0  # noqa: E731
    st = {"lo": lo, "hi": hi, "bar": float((xs * bar).sum() / bar.sum()), "width": float(bar.sum() / max(rows.sum(), 1)),
          "rows": float(rows.mean() * 100), "pale_l": pct(pale, zl), "pale_r": pct(pale, zr),
          "pale": pct(pale, zl | zr)}
    if holes is not None:
        h = holes != 0
        st.update(gap=float(h.mean() * 100), gap_l=pct(h, zl), gap_r=pct(h, zr), gap_bar=pct(h, bar))
        hx = (xs * h).sum(1)[rows & h.any(1)] / np.maximum(h.sum(1)[rows & h.any(1)], 1)
        bx = (xs * bar).sum(1)[rows & h.any(1)] / np.maximum(bar.sum(1)[rows & h.any(1)], 1)
        st["gap_dx"] = float((hx - bx).mean()) if hx.size else None
    return st


def stats_line(st):
    if st["bar"] is None:
        return f"no bar found (luma {st['lo']:.0f} .. {st['hi']:.0f} in the crop)"
    s = (f"bar x {st['bar']:7.2f} (width {st['width']:.1f} px, in {st['rows']:.0f} % of rows; luma {st['hi']:.0f} over "
         f"{st['lo']:.0f}); pale beside it {st['pale']:5.1f} % (left {st['pale_l']:5.1f}, right {st['pale_r']:5.1f})")
    if "gap" in st:
        dx = "-" if st["gap_dx"] is None else f"{st['gap_dx']:+.1f}"
        s += (f"; gaps {st['gap']:.1f} % of the crop: left of the bar {st['gap_l']:.1f} %, right {st['gap_r']:.1f} %, on "
              f"it {st['gap_bar']:.1f} %, their centre {dx} px from the bar's")
    return s


def strip_sheet(cols, rows, zoom):
    """a sheet: one column per pair (cols: its title), one row per kind (rows: (label, [crop per pair or None]));
    crops zoomed by whole pixels"""
    h, w = next(c for _, cs in rows for c in cs if c is not None).shape[:2]
    cw, ch, pad, top = w * zoom, h * zoom, 6, 14
    sheet = Image.new("RGB", (len(cols) * (cw + pad) + pad, len(rows) * (ch + top + pad) + pad), (24, 24, 24))
    dr = ImageDraw.Draw(sheet)
    for r, (label, cs) in enumerate(rows):
        for c, crop in enumerate(cs):
            x, y = pad + c * (cw + pad), pad + r * (ch + top + pad)
            dr.text((x, y), f"{cols[c]}: {label}" if crop is not None else f"{cols[c]}: no {label}", fill=(230, 230, 230))
            if crop is not None:
                sheet.paste(Image.fromarray(crop).resize((cw, ch), Image.NEAREST), (x, y + top))
    return sheet


def cmd_pairs(a):
    """every block of a set (a generated-pairs capture: the block's generated pairs, then its real pair) replayed;
    per-pair PNGs, and with --crop a strip sheet of the crop per eye (the console's eye image, the replay, the
    replay's gap mask) and the thin-bar numbers (bar_stats)"""
    d = run_dir(a.name)
    blocks = block_dirs(d)
    if not blocks:
        sys.exit(f"{d}: no prepared blocks (replay.py capture --gen)")
    spv = build(a.comp, quiet=True) if not a.no_build else stereo_spv(a.comp)[0]
    tag = a.tag or "pairs"
    os.makedirs(os.path.join(d, "out"), exist_ok=True)
    crop = tuple(map(int, a.crop.split(","))) if a.crop else None
    eyes = "LR" if a.eye == "both" else a.eye
    names, shots, text = [], [], []
    for bd in blocks:
        k = os.path.basename(bd)
        b = settings(read_push(bd), a)
        out = os.path.join(d, "out", f"{tag}-{k}")
        sys.stdout.write(replay_block(bd, b, out, spv, prep=not os.path.exists(os.path.join(bd, "dil.bin"))))
        L, R, holes = load_eyes(out, b["vr"])
        ew = L.shape[1]
        Image.fromarray(L).save(out + "-L.png")
        Image.fromarray(R).save(out + "-R.png")
        mask = hole_sheet(L, R, holes)
        Image.fromarray(mask).save(out + "-holes.png")
        con = console_eye(d, bd)
        cl = cr = None
        if con:
            ct = np.fromfile(con, np.uint32).reshape(L.shape[0], -1)
            cl, cr = split_eyes(eye_rgb(ct, b["vr"]["flags"] & 4), b["vr"])
        names.append(f"{k} {pair_name(b)}")
        shots.append({"L": (cl, L, mask[:, :ew], holes[:, :ew]), "R": (cr, R, mask[:, ew:], holes[:, ew:])})
        print(f"pair {k} ({pair_name(b)}): {out}-L.png, -R.png, -holes.png", flush=True)
    if not crop:
        return
    x0, y0, w, h = crop
    cut = lambda im: None if im is None else im[y0:y0 + h, x0:x0 + w]  # noqa: E731
    zoom = a.zoom or max(1, 384 // max(w, 1))
    for e in eyes:
        rows = [("console", [cut(s[e][0]) for s in shots]), ("replay", [cut(s[e][1]) for s in shots]),
                ("replay, gaps red", [cut(s[e][2]) for s in shots])]
        rows = [r for r in rows if any(c is not None for c in r[1])]
        path = os.path.join(d, "out", f"{tag}-strip-{e}.png")
        strip_sheet(names, rows, zoom).save(path)
        print("wrote", path)
        for name, s in zip(names, shots):
            for what, im in (("console", s[e][0]), ("replay", s[e][1])):
                if im is not None:
                    text.append(f"{e} {name:<16} {what:<7}: " + stats_line(bar_stats(cut(im), cut(s[e][3]), a.near)))
    head = (f"crop {x0},{y0} {w}x{h} eye px; bar = luma over lo + 0.6 (hi - lo), pale = between lo + 0.2 (hi - lo) and "
            f"that, beside = within {a.near} px on the row; gaps = the replay's hole pixels")
    open(os.path.join(d, "out", f"{tag}-bar.txt"), "w").write("\n".join([head] + text) + "\n")
    print("\n".join([head] + text))


def cmd_selftest_start(a):
    """the start history's round trip with no console: the set's first real block replayed with the history fill and
    --prep from nothing, its outputs packed as vrcap.inc saves ps5-vrcap-hist.bin (header, outer colours, the depth
    steadying's, the history fill's) and prepared back by write_start; the next block replayed from that start must
    equal it replayed from the first one's replay word for word (.eye .hist .hstate .dil .stabz .stabhist .outer),
    and differ from it replayed from nothing"""
    d = run_dir(a.name)
    a.console, a.flags, a.not_flags, a.set, a.fovea = True, "0", "0", [], None
    real = [bd for bd in block_dirs(d) if read_push(bd)["gen"] < 0]
    pair = next(((p, q) for p, q in zip(real, real[1:]) if read_push(q)["seq"] == read_push(p)["seq"] + 1), None)
    if not pair or not os.path.exists(os.path.join(pair[0], "snap.bin")):
        sys.exit(f"{d}: needs two consecutive real blocks with their snapshots (a console capture)")
    spv = build(None, quiet=True)
    t = os.path.join(d, "out", "selftest-start")
    os.makedirs(t, exist_ok=True)
    b0, b1 = (settings(read_push(bd), a) for bd in pair)
    b0["phase1"] |= 4
    b1["phase1"] |= 4
    o0 = os.path.join(t, "first")
    sys.stdout.write(replay_block(pair[0], b0, o0, spv, prep=True, probe=False, hist_prev="-"))
    rw, rh, rn = b1["rw"], b1["rh"], b1["rw"] * b1["rh"]
    w = np.zeros(HDR_WORDS + OUTER_WORDS + 6 * rn, np.uint32)
    parts = HIST_MODE | HIST_FILL | HIST_STAB
    w[:4] = (b1["seq"] & 0xffffffff, rw, rh, parts)
    w[16:32] = np.fromfile(o0 + ".hstate", np.uint32)
    o = HDR_WORDS
    w[o:o + OUTER_WORDS] = np.fromfile(o0 + ".outer", np.uint32)
    o += OUTER_WORDS
    w[o:o + 2 * rn] = np.fromfile(o0 + ".stabhist", np.uint32)
    w[o + 2 * rn:] = np.fromfile(o0 + ".hist", np.uint32)
    w.tofile(os.path.join(t, HIST_FILE))
    write_start(t, {"hist": parts, "hist_flags": 0, "gen": 0}, [{"seq": b1["seq"], "rw": rw, "rh": rh}])
    st = read_start(t)
    runs = {}
    for name, src in (("from-start", st["prefix"]), ("from-replay", o0), ("from-nothing", None)):
        out = os.path.join(t, name)
        extra = [f"stabhist {repo_rel(src + '.stabhist')}", f"outer {repo_rel(src + '.outer')}"] if src else []
        sys.stdout.write(replay_block(pair[1], b1, out, spv, prep=True, probe=False, hist_prev=src or "-",
                                      extra=extra))
        runs[name] = out
    ok = True
    for ext in (".eye", ".hist", ".hstate", ".dil", ".stabz", ".stabhist", ".outer"):
        x, y = (np.fromfile(runs[n] + ext, np.uint32) for n in ("from-start", "from-replay"))
        z = np.fromfile(runs["from-nothing"] + ext, np.uint32)
        same = x.size == y.size and bool(np.all(x == y))
        ok &= same
        print(f"selftest-start: {ext[1:]}: from the start {'IDENTICAL to' if same else 'DIFFERS from'} the replay "
              f"chain; {np.mean(x != z) * 100 if x.size == z.size else 100.0:.3f} % of its words differ from a start "
              "from nothing")
    print("selftest-start: " + ("PASS" if ok else "FAIL"))
    if not ok:
        sys.exit(1)


def cmd_list(a):
    if not os.path.isdir(RUNS):
        return
    for n in sorted(os.listdir(RUNS)):
        if n.startswith("vr-"):
            bl = block_dirs(os.path.join(RUNS, n))
            if bl:
                b = read_push(bl[0])
                print(f"{n[3:]}: {len(bl)} blocks, render {b['rw']}x{b['rh']}, eyes {geometry(b['vr'])[0]}x"
                      f"{geometry(b['vr'])[1]}, hdr {b['hdr']}")
            else:
                print(f"{n[3:]}: (not prepared)")


def add_settings(p):
    p.add_argument("--comp", help="this vrstereo.comp instead of the tree's (another branch's shader, same sets)")
    p.add_argument("--flags", default="0", help="hex, OR'd into the push constants' flags (8 = holes mirror the "
                   "background instead of blurring it)")
    p.add_argument("--not", dest="not_flags", default="0", help="hex, cleared from flags")
    p.add_argument("--set", action="append", help="<field>=<value>: any push constant (replay.VR_FIELDS), phase0, "
                   "phase1, fovea, hud, gapaa (1 Gap AA, 2 Gap rows, 3 both), proj (pk: the projection's taller frame), "
                   "outer (1 DIM, 2 MORE, 3 STRONG, 4 MAX), soft (1: the outer fill's soft look), uifix (1: the HUD at its own shape), fill / edges / band (the "
                   "gap fill, its edges' width, the gap band's: one field of the captured word), thin (1: thin objects "
                   "kept from the band and edges), or prep.<field>; ints take 0x..")
    p.add_argument("--fovea", help="the fovea word: 'console' (the capture's), or hex (default 0: off)")
    p.add_argument("--console", action="store_true", help="the console's push constants as they were (UI bits, head "
                   "pose, foveation); the UI layer itself stays transparent")


ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
sp = ap.add_subparsers(dest="cmd", required=True)
p = sp.add_parser("capture")
p.add_argument("name")
p.add_argument("--wait", type=int, default=90, help="seconds to wait for the console (default 90)")
p.add_argument("--gen", action="store_true", help="one block's generated pairs and its real pair instead of 3 real "
               "frames' pairs (makes and removes /data/vivr/ps5-fg-vrcap-gen; vrcap.inc)")
p.add_argument("--parts", help="bisect: what the console copies - frame, depth, snap, eye (comma-separated), or "
               "nodispatch; logged, not fetched (vrcap.inc)")
p.set_defaults(fn=cmd_capture)
p = sp.add_parser("build")
p.add_argument("--comp")
p.set_defaults(fn=cmd_build)
p = sp.add_parser("run")
p.add_argument("name")
p.add_argument("--block", help="block index, or 'all' (default: the last)")
p.add_argument("--tag", help="output name (default base)")
p.add_argument("--crop", help="x0,y0,w,h in eye px: a full-size L | R crop")
p.add_argument("--prep", action="store_true", help="make the depth with the VR generator's PASS 1 from the snapshot "
               "(and compare it with the captured one) instead of using the captured depth")
p.add_argument("--no-build", action="store_true", help="skip recompiling")
p.add_argument("--outer", help="FILE: the outer fill's colours before the pair (an earlier replay's <out>.outer; "
                                "default: none, the pair starts from its own)")
p.add_argument("--stereo", action="store_true", help="accepted for upstream's command line: every run here is stereo")
p.add_argument("--ui", help="LAYER[:FRAME]: a 3840x2160 RGBA PNG as the game's UI layer, also blended into the frame (SDR sets; FRAME: another UI for the frame, a generated frame's): "
               "with --set proj=<pk> --set uifix=1, the HUD at its own shape")
add_settings(p)
p.set_defaults(fn=cmd_run)
p = sp.add_parser("check")
p.add_argument("name")
p.set_defaults(fn=cmd_check)
p = sp.add_parser("pairs", help="a set's blocks side by side (a generated-pairs capture: generated, generated, real)")
p.add_argument("name")
p.add_argument("--tag", help="output name (default pairs)")
p.add_argument("--crop", help="x0,y0,w,h in eye px (each eye's own image): the strip sheet and the bar numbers")
p.add_argument("--eye", choices=["L", "R", "both"], default="both", help="the strip sheet's eye (default both)")
p.add_argument("--zoom", type=int, help="the sheet's zoom, whole pixels (default: the crop about 384 px wide)")
p.add_argument("--near", type=int, default=12, help="'beside the bar' in eye px (default 12)")
p.add_argument("--no-build", action="store_true", help="skip recompiling")
add_settings(p)
p.set_defaults(fn=cmd_pairs)
p = sp.add_parser("prepare")
p.add_argument("name")
p.set_defaults(fn=lambda a: prepare(run_dir(a.name)))
p = sp.add_parser("list")
p.set_defaults(fn=cmd_list)
p = sp.add_parser("selftest-start", help="the start history's round trip (two consecutive real blocks of a capture)")
p.add_argument("name")
p.set_defaults(fn=cmd_selftest_start)
if __name__ == "__main__":  # score.py and synth.py import the rest
    a = ap.parse_args()
    a.fn(a)
