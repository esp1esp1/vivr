"""One-time console setup for the ps5-fg tester builds, over the console's FTP server:
  - copies YOUR Lossless.dll (Lossless Scaling 3.2.2.0, from your Steam copy) to /data/vivr/ps5-lsfg/Lossless.dll
    (checked here first: other versions are refused - the payload checks it again),
    sets the settings the 40->120 build expects (folders in /data/vivr): ps5-fg-mvfg (its own motion-vector frame
    generation; without it the 120 build runs Lossless Scaling), ps5-fg-nosuspend (a driver speed switch),
    ps5-fg-flow75 (Lossless Scaling's quality setting). The 30->60 build ignores them.

usage: python setup_console.py <console-ip> <path to Lossless.dll> [--port 2121]
       python setup_console.py <console-ip> --flags list | set NAME | clear NAME
       python setup_console.py <console-ip> --uninstall     (removes /data/vivr/ and any legacy /data/ps5-* of ours)
"""
import ftplib, io, sys

DLL_SIZE, DLL_FNV = 7521280, 0xF472BFAC9B8E3813
FLAGS = ["mvfg", "nosuspend", "flow75"]
VIVR = "/data/vivr"   # everything this project keeps on the console lives here now

args = [x for x in sys.argv[1:]]
port = 2121
if "--port" in args:
    i = args.index("--port"); port = int(args[i + 1]); del args[i:i + 2]
if len(args) < 2:
    sys.exit(__doc__)
host = args[0]

def fnv(d):
    h = 0xCBF29CE484222325
    for b in d:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h

def connect():
    f = ftplib.FTP()
    f.connect(host, port, timeout=20)
    f.login()
    f.set_pasv(True)
    return f

def data_entries(f, path=VIVR):
    lines = []
    try:
        f.retrlines("LIST " + path, lines.append)
    except ftplib.error_perm:
        return []
    return [(l[0], l.split()[-1]) for l in lines if l.strip()]

def mkd(f, path):
    try:
        f.sendcmd("MKD " + path)   # tolerate "already exists"
    except ftplib.error_perm:
        pass

def rm_rf(f, path):
    for t, n in data_entries(f, path):
        child = path + "/" + n
        if t == "d":
            rm_rf(f, child)
        else:
            try:
                f.delete(child)
            except ftplib.error_perm:
                pass
    try:
        f.sendcmd("RMD " + path)
    except ftplib.error_perm:
        return
    print("removed", path)

if args[1] == "--flags":
    f = connect()
    present = sorted(n for t, n in data_entries(f) if t == "d" and n.startswith("ps5-fg-"))
    if len(args) < 3 or args[2] == "list":
        print("settings:", " ".join(p[len("ps5-fg-"):] for p in present) or "(none)")
    elif args[2] in ("set", "clear") and len(args) > 3:
        name = "ps5-fg-" + args[3]
        if args[2] == "set":
            if name in present:
                print(name + ": already set")
            else:
                mkd(f, VIVR)
                mkd(f, VIVR + "/" + name)
                print(name + ": set")
        else:
            print(f.sendcmd("RMD " + VIVR + "/" + name) if name in present else name + ": was not set")
    else:
        sys.exit(__doc__)
    f.quit()
    sys.exit(0)

if args[1] == "--uninstall":
    f = connect()
    rm_rf(f, VIVR)                           # everything of ours, under /data/vivr
    for t, n in data_entries(f, "/data"):    # legacy leftovers from before the move
        if not n.startswith("ps5-"):
            continue
        path = "/data/" + n
        if t == "d":
            rm_rf(f, path)
        else:
            try:
                f.delete(path); print("removed", path)
            except ftplib.error_perm:
                pass
    f.quit()
    sys.exit(0)

dll = open(args[1], "rb").read()
if len(dll) != DLL_SIZE or fnv(dll) != DLL_FNV:
    sys.exit("This Lossless.dll (%d bytes, id %016x) is not Lossless Scaling 3.2.2.0's (%d bytes, id %016x). "
             "Only that version is supported." % (len(dll), fnv(dll), DLL_SIZE, DLL_FNV))
print("Lossless.dll: Lossless Scaling 3.2.2.0 - OK")
f = connect()
mkd(f, VIVR)                           # create /data/vivr (tolerate already-exists)
names = [n for t, n in data_entries(f)]
if "ps5-lsfg" not in names:
    mkd(f, VIVR + "/ps5-lsfg")
f.storbinary("STOR " + VIVR + "/ps5-lsfg/Lossless.dll", io.BytesIO(dll))
print("copied to " + VIVR + "/ps5-lsfg/Lossless.dll")
for fl in FLAGS:
    n = "ps5-fg-" + fl
    print(n + ": already set" if n in names else (mkd(f, VIVR + "/" + n), n + ": set")[1])
f.quit()
print("done - see README.md for how to start it")
