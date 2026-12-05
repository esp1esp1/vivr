"""Collect the ps5-fg logs from the console (FTP, read-only) into a zip next to this script, to send back with your
report. It takes the text logs in /data/vivr (ps5-*.txt), the prebuilt driver's debug logs from /data's root, and
lists the settings; nothing on the console is changed.

usage: python collect_logs.py <console-ip> [--port 2121]
"""
import ftplib, io, os, sys, time, zipfile

if len(sys.argv) < 2:
    sys.exit(__doc__)
host = sys.argv[1]
port = int(sys.argv[sys.argv.index("--port") + 1]) if "--port" in sys.argv else 2121
f = ftplib.FTP()
f.connect(host, port, timeout=20)
f.login()
f.set_pasv(True)
def listing(path):
    lines = []
    try:
        f.retrlines("LIST " + path, lines.append)
    except ftplib.all_errors:
        return []
    return [(l[0], l.split()[-1]) for l in lines if l.strip()]

entries = listing("/data/vivr")
flags = sorted(n[len("ps5-fg-"):] for t, n in entries if t == "d" and n.startswith("ps5-fg-"))
logs = [("/data/vivr/" + n, n) for t, n in entries if t != "d" and n.startswith("ps5-") and n.endswith(".txt")]
# the prebuilt Vulkan driver writes its own debug logs to /data's root, not /data/vivr
root = {n for t, n in listing("/data") if t != "d"}
for n in ("ps5-lsfg-agc.txt", "ps5-lsfg-dbg.txt", "ps5-isa.txt", "ps5-isa-all.txt", "ps5-devmem.txt", "ps5-hang.txt"):
    if n in root:
        logs.append(("/data/" + n, n))
here = os.path.dirname(os.path.abspath(__file__))
zpath = os.path.join(here, "ps5-fg-logs-%s.zip" % time.strftime("%Y%m%d-%H%M%S"))
with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("settings.txt", "settings: " + (" ".join(flags) or "(none)") + "\n")
    for path, n in logs:
        b = io.BytesIO()
        try:
            f.retrbinary("RETR " + path, b.write)
        except ftplib.all_errors as e:
            print("skipped", n, e)
            continue
        if b.tell() > 20 * 1024 * 1024:
            print("skipped", n, "(over 20 MB)")
            continue
        z.writestr(n, b.getvalue())
        print("got", n, b.tell(), "bytes")
    sent = os.path.join(here, "logs")
    if os.path.isdir(sent):
        for n in sorted(os.listdir(sent)):
            z.write(os.path.join(sent, n), "pc-" + n)
f.quit()
print("saved", zpath)
