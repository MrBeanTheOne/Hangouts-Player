"""Checks a player against PLAYER.md with nothing to see or hear: its parent is a window that's never shown, its
game an endless loop of ours, its sound goes nowhere.   python test/quiet.py [dolphin|stand-in] [only these, such as basics shared]"""
import _winapi, ctypes as C, gc, json, mmap, os, queue, shutil, socket, struct, subprocess, sys, tempfile, threading, time, winreg
from ctypes import wintypes as W

import psutil

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WHICH = sys.argv[1] if len(sys.argv) > 1 else "dolphin"
EXE = os.path.join(ROOT, "out", WHICH, f"hangouts-player-{WHICH}.exe")
CONVERT = os.path.join(ROOT, "build", "test", "convert.exe")  # test/build.cmd makes it
HERE = tempfile.mkdtemp(prefix="player-")
DATA, GAMES = os.path.join(HERE, "data ü"), os.path.join(HERE, "games é")
CWD = os.path.join(HERE, "started here")  # every player is, and none leaves anything there
os.mkdir(CWD)
LOOP = os.path.join(GAMES, "loop.dol" if WHICH == "dolphin" else "loop.standin")
SHOWS = os.path.join(GAMES, "shows.dol") if WHICH == "dolphin" else LOOP

u = C.WinDLL("user32")
PROC = C.WINFUNCTYPE(C.c_ssize_t, W.HWND, W.UINT, W.WPARAM, W.LPARAM)
u.DefWindowProcW.restype, u.DefWindowProcW.argtypes = C.c_ssize_t, [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
u.CreateWindowExW.restype = W.HWND
u.CreateWindowExW.argtypes = [W.DWORD, W.LPCWSTR, W.LPCWSTR, W.DWORD] + [C.c_int] * 4 + [W.HWND, W.HMENU, W.HINSTANCE, W.LPVOID]
u.SendMessageTimeoutW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM, W.UINT, W.UINT, C.POINTER(C.c_size_t)]
u.PostMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
u.GetWindowLongW.argtypes = [W.HWND, C.c_int]
u.GetWindowRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
u.SetThreadDpiAwarenessContext.argtypes = [C.c_void_p]
EACH = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
failed = 0


class WNDCLASS(C.Structure):
    _fields_ = [("style", W.UINT), ("proc", PROC), ("a", C.c_int), ("b", C.c_int), ("inst", W.HINSTANCE), ("icon", W.HICON),
                ("cursor", W.HANDLE), ("brush", W.HBRUSH), ("menu", W.LPCWSTR), ("name", W.LPCWSTR)]


class Parent:
    """A top-level window that's never shown, on a thread that pumps."""
    all = []  # they stay: the windows share the first one's procedure, and without it every player waits for its parent for ever

    def __init__(self):
        self.all.append(self)
        # (WM_APP: busy for that many ms, answering nothing)
        self.proc = PROC(lambda h, m, w, l: time.sleep(w / 1000) or 0 if m == 0x8000 else u.DefWindowProcW(h, m, w, l))
        ready = threading.Event()

        def run():
            u.SetThreadDpiAwarenessContext(C.c_void_p(-4))
            wc = WNDCLASS(proc=self.proc, name="QuietParent")
            u.RegisterClassW(C.byref(wc))
            self.hwnd = u.CreateWindowExW(0, "QuietParent", "", 0x00CF0000, 0, 0, 1280, 760, None, None, None, None)
            ready.set()
            msg = W.MSG()
            while u.GetMessageW(C.byref(msg), None, 0, 0) > 0:
                u.DispatchMessageW(C.byref(msg))
        threading.Thread(target=run, daemon=True).start()
        ready.wait()

    def answers(self, ms=500):
        return bool(u.SendMessageTimeoutW(self.hwnd, 0, 0, 0, 2, ms, C.byref(C.c_size_t())))

    def busy(self, ms):
        u.PostMessageW(W.HWND(self.hwnd), 0x8000, W.WPARAM(ms), W.LPARAM(0))

    def shown(self):
        """Whether the player's window would be seen, if this one were."""
        return [bool(u.GetWindowLongW(W.HWND(h), -16) & 0x10000000) for h in self.children()] == [True]

    def children(self):
        out = []
        u.EnumChildWindows(W.HWND(self.hwnd), EACH(lambda h, _: out.append(h) or True), 0)
        return out


class Player:
    pids = []

    def __init__(self, *args, data=DATA, sets=(), env=None, exe=EXE):
        self.t0 = time.time()
        self.p = subprocess.Popen([exe, args[0], "--data", data, *map(str, args[1:]), "--silent", *[x for s in sets for x in ("--set", s)]],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8", env={**os.environ, **(env or {})}, cwd=CWD)
        self.pids.append(self.p.pid)
        self.q, self.seen = queue.Queue(), []
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for line in self.p.stdout:
            self.q.put(json.loads(line))
        self.q.put({"ev": "eof"})

    def tell(self, cmd, **more):
        self.p.stdin.write(json.dumps({"cmd": cmd, **more}) + "\n")
        self.p.stdin.flush()

    def until(self, ev, secs=15, **has):
        end = time.time() + secs
        while (left := end - time.time()) > 0:
            try:
                e = self.q.get(timeout=left)
            except queue.Empty:
                break
            self.seen.append(e)
            if e["ev"] == ev and all(e.get(k) == v for k, v in has.items()):
                return e
            if e["ev"] == "eof":
                break
        raise AssertionError(f"no '{ev}'; it said {[e for e in self.seen if e['ev'] != 'alive']}, exit {self.p.poll()}")

    def end(self):
        self.tell("stop")
        self.until("ended")
        return self.p.wait(12)


def play(parent, game=LOOP, **more):
    return Player("play", "--parent", parent.hwnd, "--game", game, **more)


def rect(hwnd):
    u.SetThreadDpiAwarenessContext(C.c_void_p(-4))  # real pixels, whatever the screens are set to
    r = W.RECT()
    u.GetWindowRect(W.HWND(hwnd), C.byref(r))
    return r.right - r.left, r.bottom - r.top


def registry():
    out = []
    for path in (r"Software\Dolphin Emulator", r"Software\Classes\discord-455712169795780630"):
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as k:
                n, v, _ = winreg.QueryInfoKey(k)
                out.append((path, [winreg.EnumKey(k, i) for i in range(n)], [winreg.EnumValue(k, i) for i in range(v)]))
        except FileNotFoundError:
            out.append((path, None))
    return out


def check(name, ok, *notes):
    global failed
    failed += not ok
    print(("ok   " if ok else "FAIL ") + name, *notes, flush=True)


def make_games():
    os.makedirs(os.path.join(GAMES, "deeper"))
    if WHICH == "stand-in":
        for name in ("loop", "crash", "freeze", "broken", "over", "slow", "gone", "apart", "deeper/wide"):
            open(os.path.join(GAMES, name + ".standin"), "w").close()
        return
    # One instruction that branches to itself, at 0x80003100. Header as in Dolphin's DolReader.h.
    code = struct.pack(">I", 0x48000000).ljust(32, b"\0")
    header = struct.pack(">57I", *([0x100] + [0] * 17), *([0x80003100] + [0] * 17), *([len(code)] + [0] * 17), 0, 0, 0x80003100)
    open(LOOP, "wb").write(header.ljust(0x100, b"\0") + code)
    # one that shows something: it tells the console's video output how many lines, and where in memory they lie, then stays there
    code = struct.pack(">7I", 0x3C60CC00, 0x38A00F06, 0xB0A32000, 0x3C800010, 0x9083201C, 0x90832024, 0x48000000).ljust(32, b"\0")
    open(SHOWS, "wb").write(header.ljust(0x100, b"\0") + code)
    # files that only look like games
    for i, (name, size) in enumerate((("empty.iso", 0), ("short.iso", 100), ("noise.iso", 3_000_000), ("noise.rvz", 200_000), ("noise.gcz", 200_000),
                                      ("noise.wbfs", 200_000), ("noise.ciso", 200_000), ("noise.wia", 200_000), ("deeper/noise.gcm", 200_000))):
        open(os.path.join(GAMES, name), "wb").write(__import__("random").Random(i).randbytes(size))
    # the right first bytes, then noise
    for name, magic in (("half.rvz", b"RVZ\x01"), ("half.wia", b"WIA\x01"), ("half.gcz", b"\x01\xc0\x0b\xb1"), ("half.ciso", b"CISO"), ("half.wbfs", b"WBFS")):
        open(os.path.join(GAMES, name), "wb").write(magic + __import__("random").Random(name).randbytes(100_000))


    # a Wii disc that says it has four billion parts: Dolphin's reader doesn't come back from it
    endless = bytearray(b"\xff" * 0x60000)
    endless[0:6], endless[0x18:0x1C] = b"XXXE01", struct.pack(">I", 0x5D1C9EA3)
    endless[0x40000:0x40008] = struct.pack(">II", 0xFFFFFFFF, 0x40020 >> 2)
    open(os.path.join(GAMES, "endless.iso"), "wb").write(endless)


def wii_program(port):
    """A Wii program that connects to a port of this PC, and then switches the console off."""
    lis, ori, li = (lambda r, v: 0x3C000000 | r << 21 | v), (lambda r, v: 0x60000000 | r << 21 | r << 16 | v), (lambda r, v: 0x38000000 | r << 21 | v)
    stw, lwz = (lambda r, d, a: 0x90000000 | r << 21 | a << 16 | d), (lambda r, d, a: 0x80000000 | r << 21 | a << 16 | d)
    base, size = 0x80010000, 0x400
    # What it asks the console's system for, 0x20 bytes each: command, answer, file, then its own.
    ask = lambda n: base + 0x200 + 0x20 * n
    texts, args = base + 0x300, base + 0x340
    words = lambda *w: struct.pack(f">{len(w)}I", *w)
    phys = lambda a: a & 0x3FFFFFFF
    asks = [words(1, 0, 0, phys(texts), 0),                         # open /dev/net/ip/top
            words(6, 0, 0, 15, phys(args), 12, 0, 0),               # a socket: internet, stream
            words(6, 0, 0, 4, phys(args) + 0x10, 0x24, 0, 0),       # connect it
            words(1, 0, 0, phys(texts) + 0x20, 0),                  # open /dev/stm/immediate
            words(6, 0, 0, 0x2003, phys(args) + 0x40, 32, phys(args) + 0x60, 32)]  # switch off
    # whose answer goes where before the next one
    then = {0: (ask(1) + 8, ask(2) + 8), 1: (args + 0x10,), 3: (ask(4) + 8,)}
    code = [lis(31, 0xCD00)]
    for n in range(len(asks)):
        code += [lis(3, phys(ask(n)) >> 16), ori(3, ask(n) & 0xFFFF), stw(3, 0, 31), li(4, 1), stw(4, 4, 31),
                 lis(5, ask(n) >> 16), ori(5, ask(n) & 0xFFFF),
                 li(4, 6), stw(4, 4, 31), lis(4, 0x4000), stw(4, 0x30, 31), lwz(6, 0, 5), 0x2C060008, 0x4082FFE8]  # until it's answered
        code.append(lwz(6, 4, 5))
        for to in then.get(n, ()):
            code += [lis(7, to >> 16), ori(7, to & 0xFFFF), stw(6, 0, 7)]
    code += [0x48000000, 0x7C73FBA6]  # stay here; and (never reached) what Dolphin knows a Wii program by
    image = bytearray(size)
    image[0:len(code) * 4] = words(*code)
    for n, a in enumerate(asks):
        image[ask(n) - base:ask(n) - base + len(a)] = a
    for at, text in (0, b"/dev/net/ip/top"), (0x20, b"/dev/stm/immediate"):
        image[0x300 + at:0x300 + at + len(text)] = text
    image[0x340:0x34C], image[0x350:0x360] = words(2, 1, 0), words(0, 1, 0x08020000 | port, 0x7F000001)
    header = struct.pack(">57I", *([0x100] + [0] * 17), *([base] + [0] * 17), *([size] + [0] * 17), 0, 0, base)
    return header.ljust(0x100, b"\0") + image


def network(parent):
    """No game gets to the network. That this one went all the way shows in its end: it switches the console off."""
    if WHICH != "dolphin":
        return
    with socket.create_server(("127.0.0.1", 0)) as port:
        game = os.path.join(HERE, "network.dol")
        open(game, "wb").write(wii_program(port.getsockname()[1]))
        p = play(parent, game=game, data=DATA + "7")
        p.until("ended", 20)
        port.settimeout(0.5)
        try:
            port.accept()[0].close()
            came = True
        except TimeoutError:
            came = False
    check("a game doesn't get to the network", not came and p.p.wait(12) == 0)


def lending(parent):
    """The picture for a share is there for whoever is told its name, and the last one stays while paused."""
    p = play(parent, game=SHOWS, data=DATA + "8")
    p.tell("bounds", x=0, y=0, w=640, h=480)
    p.until("started")
    said = [e for e in p.seen if e["ev"] == "lends"] or [p.until("lends")]
    with mmap.mmap(-1, 20, tagname="Local\\" + said[0]["name"]) as shared:
        look = lambda: struct.unpack("<5I", shared[:20])
        p.until("alive"), p.until("alive")
        version, generation, w, h, count = look()
        check("lends its picture", version == 1 and generation > 0 and w > 0 and h > 0 and count > 0, look())
        converted = subprocess.run([CONVERT, said[0]["name"]], capture_output=True, text=True).stdout.split("\n")
        check("one the graphics card can convert for a share", converted[1].startswith("brightness") and float(converted[1].split()[1]) > 20, converted)
        if WHICH == "dolphin":  # its texture is 640 x 240
            shape = [(e["w"], e["h"]) for e in p.seen if e["ev"] == "shape"][-1]
            check("in the shape it's shown in, not as it's stored", (w, h) == shape != (640, 240), f"{w} x {h}")
        time.sleep(1)
        # (a picture that stands still, as the one of our test game for Dolphin, comes once)
        check("each new one", WHICH == "dolphin" or look()[4] - count > 45, look()[4] - count)
        p.tell("pause"), p.until("paused"), time.sleep(0.2)
        count = look()[4]
        time.sleep(0.5)
        check("and the last one stays while paused", look()[4] == count > 0)
    p.end()


def rights(pid):
    """How much a program may change: 0x2000 as people do, 0x1000 next to nothing."""
    k, a = C.WinDLL("kernel32", use_last_error=True), C.WinDLL("advapi32", use_last_error=True)
    k.OpenProcess.restype, k.OpenProcess.argtypes, k.CloseHandle.argtypes = W.HANDLE, [W.DWORD, W.BOOL, W.DWORD], [W.HANDLE]
    a.OpenProcessToken.argtypes = [W.HANDLE, W.DWORD, C.POINTER(W.HANDLE)]
    a.GetTokenInformation.argtypes = [W.HANDLE, C.c_int, C.c_void_p, W.DWORD, C.POINTER(W.DWORD)]
    process, token, got = k.OpenProcess(0x1000, False, pid), W.HANDLE(), W.DWORD()
    label = (C.c_uint32 * 32)()
    ok = a.OpenProcessToken(process, 8, C.byref(token)) and a.GetTokenInformation(token, 25, label, C.sizeof(label), C.byref(got))
    k.CloseHandle(token), k.CloseHandle(process)
    return label[got.value // 4 - 1] if ok else None  # the last number of the id at its end


def basics(parent):
    a = play(parent)
    hello = a.until("hello")
    check("says hello first", len(a.seen) == 1 and hello["protocol"] == 1 and hello["player"] == WHICH, hello)
    a.tell("bounds", x=0, y=44, w=1280, h=716)
    a.until("started")
    check("starts", True, f"{(time.time() - a.t0) * 1000:.0f} ms")
    s = [a.until("alive") for _ in range(4)][-1]
    check("runs at full speed", 97 < s.get("speed", 0) < 103, s)
    kids = parent.children()
    check("one window, where it's told", len(kids) == 1 and rect(kids[0]) == (1280, 716), kids and rect(kids[0]))
    check("the picture is there", parent.shown())
    a.tell("show", on=False), time.sleep(0.2)
    away = parent.shown()
    a.tell("show", on=True), time.sleep(0.2)
    check("away and back while it runs", not away and parent.shown())
    a.tell("pause"), a.until("paused"), time.sleep(0.2)
    away = parent.shown()
    a.tell("show", on=True), time.sleep(0.2)
    check("away when paused, and back as a still picture", not away and parent.shown())
    a.tell("resume"), a.tell("show", on=False), a.until("resumed"), time.sleep(0.2)
    check("the last word counts", not parent.shown())
    a.tell("show", on=True), a.tell("pause"), a.until("paused")
    check("says it's alive while paused", "speed" not in [a.until("alive") for _ in range(2)][-1])
    if "saves" in hello["can"]:
        a.tell("load", slot=2)
        check("an empty slot can't be loaded", a.until("loaded") == {"ev": "loaded", "slot": 2, "ok": False})
        a.tell("save", slot=1)
        saves = a.until("saved")
        slots = [e for e in a.seen if e["ev"] == "saves"][-1]["slots"]
        check("saves while paused", saves["ok"] and [x["slot"] for x in slots] == [1] and abs(slots[0]["at"] - time.time()) < 5, slots)
        a.tell("load", slot=1)
        check("loads the very moment it's at", a.until("loaded")["ok"])
        a.tell("resume"), a.until("resumed"), time.sleep(0.3), a.tell("load", slot=1)
        check("and an older one", a.until("loaded")["ok"])
        file = next(os.path.join(d, f) for d, _, fs in os.walk(DATA) for f in fs if f.endswith(".s01"))
        good, said = open(file, "rb").read(), []
        for bad in (b"rubbish" * 999, good[:len(good) // 2], b"", good[:200] + bytes(len(good) - 200)):
            open(file, "wb").write(bad)
            time.sleep(0.1), a.tell("load", slot=1)
            said.append(a.until("loaded")["ok"])
        open(file, "wb").write(good)
        time.sleep(0.1), a.tell("load", slot=1)
        check("a damaged one isn't loaded, and it says so", said == [False] * 4 and a.until("loaded")["ok"] and "speed" in [a.until("alive") for _ in range(2)][-1], said)
        a.tell("save", slot=4), a.tell("save", slot="1"), a.tell("save")
    else:
        a.tell("save", slot=1), a.tell("resume"), a.until("resumed")
    a.tell("volume", value=40), a.tell("volume", value=400), a.tell("bounds", x=0, y=0, w=333, h=222), a.tell("nonsense")
    a.p.stdin.write("not json\n[1]\n{}\n" + "x" * 9000 + "\n"), a.p.stdin.flush()
    a.until("alive"), a.until("alive")
    check("goes on after a resize and nonsense", rect(kids[0]) == (333, 222) and a.p.poll() is None and not any(e["ev"] == "error" for e in a.seen))
    parent.answers()
    ps = psutil.Process(a.p.pid)
    ps.suspend()
    a.tell("bounds", x=0, y=0, w=400, h=300)
    time.sleep(1)
    check("the parent answers while it hangs", parent.answers(1000))
    ps.resume()
    t = time.time()
    check("stops when told", a.end() == 0, f"{(time.time() - t) * 1000:.0f} ms")
    check("its window is gone", not parent.children())


def ends(_):
    parent = Parent()
    b = play(parent, data=DATA + "2")
    b.until("started")
    t = time.time()
    b.p.stdin.close()
    check("ends when its stdin closes", b.p.wait(12) == 0, f"{(time.time() - t) * 1000:.0f} ms")
    c = play(parent, data=DATA + "2")
    c.until("started"), c.p.kill(), c.p.wait(5), time.sleep(0.3)
    check("killed: the parent lives, no window left", parent.answers() and not parent.children())
    d = play(parent, game=os.path.join(GAMES, "nothing.iso"), data=DATA + "2")
    e = d.until("error")
    check("a missing game is an error", e["code"] == "cant_open" and d.p.wait(12) == 1, e)
    h = play(parent, data=DATA + "2")
    h.tell("show", on=False), h.until("started"), time.sleep(0.2)
    hidden = not parent.shown()
    h.tell("show", on=True), time.sleep(0.2)
    check("hidden before it started, it starts hidden", hidden and parent.shown())
    h.tell("focus"), h.tell("pause"), h.tell("stop"), parent.busy(9000)
    t = time.time()
    check("ends though the parent's window answers nothing", h.p.wait(15) == 0 and time.time() - t < 6, f"{(time.time() - t) * 1000:.0f} ms")
    parent = Parent()
    p = Player("pad", "--parent", parent.hwnd, data=DATA + "2")
    name = p.until("controller")["name"]
    p.tell("watch", on=True), p.until("alive"), p.until("alive")
    check("without a game: looks for controllers and ends", p.end() == 0 and not any(e["ev"] == "started" for e in p.seen), "now:", name or "none")


def keys(_):
    parent = Parent()
    p = Player("pad", "--parent", parent.hwnd, data=DATA + "3")
    if "keys" not in p.until("hello")["can"]:
        return p.end()
    k = p.until("keys")["keys"]
    check("says its keys", len(k) == 20 and all(x["key"] and x["name"] for x in k) and len({x["key"] for x in k}) == 20, ", ".join(f"{x['name']}={x['key']}" for x in k))
    p.tell("listen", id="south"), p.tell("listen")
    check("gives up listening", p.until("keys")["keys"] == k)
    p.tell("keys_reset")
    check("resets them", p.until("keys")["keys"] == k)
    p.end()


def saves(_):
    """A save that worked says so, also when the PC is busy: the player has two cores for all its threads."""
    parent = Parent()
    p = play(parent, data=DATA + "6")
    if "saves" not in p.until("hello")["can"]:
        return p.end()
    p.until("started")
    psutil.Process(p.p.pid).cpu_affinity([0, 1])
    p.tell("pause"), p.until("paused")
    said = []
    for i in range(60):
        p.tell("save", slot=1 + i % 3)
        said.append(p.until("saved")["ok"])
    check("60 saves while paused, on two cores", all(said), f"{said.count(False)} said they failed")
    speeds = []
    for pause in (0.2, 0.6):
        p.tell("resume"), p.until("resumed"), speeds.append(p.until("alive")["speed"]), time.sleep(1)
        p.tell("pause"), p.until("paused"), time.sleep(pause)
    p.tell("resume"), p.until("resumed"), time.sleep(3), p.tell("load", slot=1), p.until("loaded")
    speeds += [p.until("alive")["speed"] for _ in range(3)]
    check("the speed makes sense after a pause and a load", all(90 < s < 110 for s in speeds), [round(s) for s in speeds])
    p.end()


def options(_):
    parent = Parent()
    pad = lambda: Player("pad", "--parent", parent.hwnd, data=DATA + "5")
    p = pad()
    if "options" not in p.until("hello")["can"]:
        return p.end()
    first = p.until("options")["options"]
    check("says its settings, and rumble is on", {"id": "rumble", "choices": ["off", "on"], "set": "on"} in first and all(o["set"] in o["choices"] and len(o["choices"]) > 1 for o in first), first)
    p.tell("set", id="rumble", to="off"), p.until("options"), p.tell("set", id="left_dead_zone", to="15"), p.until("options"), p.tell("set", id="sharpness", to="2x")
    now = {o["id"]: o["set"] for o in p.until("options")["options"]}
    p.tell("set", id="sharpness", to="9x"), p.tell("set", id="smell", to="on"), p.tell("set")
    same = [{o["id"]: o["set"] for o in p.until("options")["options"]} for _ in range(3)]
    check("sets one, and no nonsense", now["sharpness"] == "2x" and now["rumble"] == "off" and now["left_dead_zone"] == "15" and same == [now] * 3, now)
    p.end()
    p = pad()
    kept = {o["id"]: o["set"] for o in p.until("options")["options"]}
    p.tell("options_reset")
    back = [{**o, "set": kept[o["id"]]} if o["id"] in ("rumble", "left_dead_zone", "right_dead_zone") else o for o in first]
    check("puts the picture's back" if WHICH == "stand-in" else "keeps them, and puts the picture's back", (WHICH == "stand-in" or kept == now) and p.until("options")["options"] == back)
    p.end()


def rumble(parent):
    """Off, a game that asks for the motor without end doesn't get it. The controller is one the player makes up."""
    if WHICH != "dolphin":
        return
    # Player 1's controller, "motor on", sent to it, and again: the console's serial interface.
    code = struct.pack(">8I", 0x3C60CC00, 0x3C800040, 0x60840001, 0x3CA08000, 0x90836400, 0x90A36438, 0x4BFFFFF8, 0)
    game = os.path.join(HERE, "rumble.dol")
    header = struct.pack(">57I", *([0x100] + [0] * 17), *([0x80003100] + [0] * 17), *([len(code)] + [0] * 17), 0, 0, 0x80003100)
    open(game, "wb").write(header.ljust(0x100, b"\0") + code)
    motor = lambda p: [e["text"] for e in p.seen if e["ev"] == "note" and e["text"].startswith("motor")]
    start = lambda: play(parent, game=game, data=DATA + "9", env={"PLAYER_TEST_PAD": "1"})
    p = start()
    p.until("controller", name="Test pad"), p.until("note", text="motor on")
    check("a game reaches the controller's motor", True)
    late = 0
    for _ in range(20):
        p.tell("set", id="rumble", to="off"), p.until("note", text="motor off"), time.sleep(0.05), p.seen.clear()
        p.tell("set"), p.until("options")  # (its answer: all that was said before it is here)
        late += motor(p) != []
        p.tell("set", id="rumble", to="on"), p.until("note", text="motor on")
    p.tell("set", id="rumble", to="off"), p.until("note", text="motor off"), p.seen.clear()
    p.until("alive"), p.until("alive"), p.until("alive")
    check("rumble off stops it at once, and it stays still though the game goes on asking", motor(p) == [] and not late, motor(p), late)
    p.tell("options_reset"), p.end()
    p = start()
    p.until("controller", name="Test pad"), p.until("started"), p.until("alive"), p.until("alive"), p.until("alive")
    check("and in the next game too", motor(p) == [], motor(p))
    p.tell("set", id="rumble", to="on"), p.until("note", text="motor on")
    check("until it's on again", True)
    p.end()


def dead_zones(parent):
    """The made-up controller's right stick rests a quarter of the way to the right, and is pushed all the way for 0.4 s every two."""
    if WHICH != "dolphin":
        return

    def game(name, over):  # the motor runs while the stick is further to the right than `over` (0x80 is the middle)
        code = struct.pack(">11I", 0x3C60CC00, 0x3CA08000, 0x3CE00040,    # r3: the serial interface, r5: "send", r7: a command to the controller
                           0x80C36408, 0x54C6463E, 0x20C60000 | over,     # r6: how far the right stick is to the right; over - r6,
                           0x54C60FFE, 0x7CE43378, 0x90836400, 0x90A36438, 0x4BFFFFE4).ljust(64, b"\0")  # its sign is the motor; send, and again
        file = os.path.join(HERE, name)
        header = struct.pack(">57I", *([0x100] + [0] * 17), *([0x80003100] + [0] * 17), *([len(code)] + [0] * 17), 0, 0, 0x80003100)
        open(file, "wb").write(header.ljust(0x100, b"\0") + code)
        return file
    motor = lambda p: [e["text"][6:] for e in p.seen if e["ev"] == "note" and e["text"].startswith("motor")]

    def watch(p, secs):
        p.seen.clear()
        t = time.time()
        while time.time() - t < secs:
            p.until("alive")
        return motor(p)
    env = {"PLAYER_TEST_PAD": "3"}
    p = Player("pad", "--parent", parent.hwnd, data=DATA + "10", env=env)
    p.until("controller", name="Test pad"), p.tell("watch", on=True)
    at = [p.until("sticks") for _ in range(4)]
    check("says where the sticks stand", all(e["left"] == [0, 0] and e["right"] in ([25, 0], [100, 0]) for e in at) and at[0] != at[1], at)
    p.tell("set", id="right_dead_zone", to="40"), p.end()
    p = play(parent, game=game("rests.dol", 0x82), data=DATA + "10", env=env)
    p.until("controller", name="Test pad"), p.until("started"), p.until("note", text="motor on"), p.until("note", text="motor off")
    some = watch(p, 4)
    check("a dead zone set before the game: the stick rests in the middle, and can still be pushed", {"on", "off"} == set(some), some)
    for right, left, what in (("off", "off", "off, the running game sees at once that it isn't in the middle"), ("20", "off", "less than it's off by isn't enough"),
                              ("off", "40", "and the other stick's does nothing for it")):
        # (a motor that's told "on" and nothing else for 10 s is stopped by Dolphin, so each begins anew)
        p.tell("set", id="left_dead_zone", to=left), p.tell("set", id="right_dead_zone", to=right), p.until("note", text="motor on"), p.until("alive")
        some = watch(p, 2.5)
        check(what, "off" not in some, some)
        p.tell("set", id="right_dead_zone", to="30"), p.until("note", text="motor off")
    check("and one that's large enough is, at once", True)
    p.end()
    p = play(parent, game=game("pushed.dol", 0x80 + 88), data=DATA + "10", env=env)
    p.until("controller", name="Test pad"), p.until("started"), p.until("note", text="motor on"), p.until("note", text="motor off")
    some = watch(p, 4)
    check("all the way is still all the way", {"on", "off"} == set(some), some)
    p.tell("watch", on=True), watch(p, 2)
    quiet = [e for e in p.seen if e["ev"] == "sticks"]
    p.tell("pause"), p.until("paused"), p.until("sticks"), p.until("sticks")
    p.tell("resume"), p.until("resumed"), p.until("alive"), watch(p, 2)
    check("says where the sticks stand while it's paused, and not while it runs", quiet == [e for e in p.seen if e["ev"] == "sticks"] == [], quiet, p.seen[-3:])
    p.end()


def moving_stick(parent):
    """The made-up controller's left stick goes evenly, 0.4 % of its way a millisecond. So how far it is from one `sticks` to the next says how much time lay
    between the two looks at it, whatever this PC does meanwhile."""
    if WHICH != "dolphin":
        return

    def look(p):
        p.until("alive"), p.seen.clear(), p.until("alive"), p.until("alive"), p.until("alive")
        at = [e["left"][0] for e in p.seen if e["ev"] == "sticks"]
        gaps = sorted(abs(b - a) / 0.4 for a, b in zip(at, at[1:]))
        return (round(len(at) / 3), round(gaps[len(gaps) // 2], 1), round(gaps[len(gaps) * 95 // 100], 1), round(gaps[-1], 1)) if len(gaps) > 20 else (round(len(at) / 3), 999, 999, 999)
    even = lambda found: 80 < found[0] <= 126 and found[2] <= 18
    env = {"PLAYER_TEST_PAD": "4"}
    p = Player("pad", "--parent", parent.hwnd, data=DATA + "stick", env=env)
    p.until("controller", name="Test pad"), p.tell("watch", on=True)
    found = look(p)
    check("a moving stick is said evenly", even(found), "so many a second, ms between two: middle, 95 %, longest", found)
    p.end()
    p = play(parent, data=DATA + "stick", env=env)
    p.until("controller", name="Test pad"), p.until("started"), p.tell("watch", on=True)
    runs = look(p)
    p.tell("pause"), p.until("paused")
    found = look(p)
    check("also while a game is paused, and not at all while it runs", runs[0] == 0 and even(found), runs[0], found)
    p.end()


class Way:
    """What Hangouts carries between a guest and the host: two ports of this PC, one on each side."""
    def __init__(self, lie=None, late=0):
        """`lie`: (these bytes of the host's, those in their place), as a host with a changed player would send them. `late`: seconds each way takes."""
        self.lie, self.lied, self.late = lie, 0, late
        self.guest, self.host = (socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2))
        [s.bind(("127.0.0.1", 0)) for s in (self.guest, self.host)]
        self.to_host, self.to_guest = None, None
        for one, other, name in ((self.guest, self.host, "to_host"), (self.host, self.guest, "to_guest")):
            threading.Thread(target=self.carry, args=(one, other, name), daemon=True).start()

    def ports(self):
        return self.guest.getsockname()[1], self.host.getsockname()[1]

    def carry(self, one, other, name):
        while True:
            try:
                data, at = one.recvfrom(2048)
                if name == "to_host":
                    self.to_guest = at
                elif self.lie and self.lie[0] in data:
                    data, self.lied = data.replace(*self.lie, 1), self.lied + 1
                if to := getattr(self, name):
                    threading.Timer(self.late, other.sendto, (data, to)).start() if self.late else other.sendto(data, to)
            except ConnectionResetError:
                continue  # Windows' word for: nobody was there
            except OSError:
                return


def shared(_):
    """A game with one picture for all, with three players on this PC."""
    env, seats = {"PLAYER_TEST_SHARED": "1 4"}, [1, 2, 4]
    net = lambda p, what=None: [{k: v for k, v in e.items() if k != "ev"} for e in p.seen if e["ev"] == "net" and what in (None, e["is"])]
    if WHICH == "stand-in":
        for name, want in (("gone", ["waits", "gone"]), ("apart", ["apart"])):
            p = Player("play", "--shared", "--parent", Parent().hwnd, "--game", LOOP.replace("loop", name), data=DATA + "s" + name)
            p.tell("net", seat=2, host=1, seats=seats, ports=[5000]), p.until("ended")
            check(f"a made-up game where it's {name}", [e["is"] for e in net(p)] == ["in"] * 3 + ["delay"] + want and p.p.wait(5) == 0, net(p))
        return

    def start(seat, host, ports, them=seats, game=SHOWS, env=env):
        p = Player("play", "--shared", "--parent", Parent().hwnd, "--game", game, data=f"{DATA}s{seat}", env=env)
        p.tell("net", seat=seat, host=host, seats=them, ports=ports)
        return p
    p = start(1, 1, [5000, 5001], env={})
    check("a game that isn't known to run in step isn't started", p.until("error")["code"] == "cant_play_together" and p.p.wait(10) == 1)
    ways = {2: Way(), 4: Way()}
    host = Player("play", "--shared", "--parent", Parent().hwnd, "--game", SHOWS, data=DATA + "s1", env=env)
    for wrong in ({"seats": [1]}, {"seats": [2, 1, 4]}, {"seats": [1, 2, 99]}, {"host": 3}, {"ports": [5000]}, {"ports": "x"}):
        host.tell("net", **{"seat": 1, "host": 1, "seats": seats, "ports": [5000, 5001], **wrong})
    time.sleep(0.5)
    check("what makes no sense as a room is none", not net(host) and host.p.poll() is None)
    host.tell("net", seat=1, host=1, seats=seats, ports=[ways[s].ports()[1] for s in (2, 4)])
    port = host.until("net", **{"is": "open"})["port"]
    for w in ways.values():
        w.to_host = ("127.0.0.1", port)
    # somebody on this PC who doesn't come through Hangouts, and one who says another seat than its way's
    stranger, liar = start(2, 1, [port]), start(4, 1, [ways[2].ports()[0]])
    time.sleep(4)
    try:
        host.until("net", secs=0.5, **{"is": "?"})  # takes in what it has said
    except AssertionError:
        pass
    check("nobody gets in but through Hangouts, and only to their own seat", [e["seats"] for e in net(host, "in")] == [[1]], net(host))
    for p in (stranger, liar):
        p.end()
    guests = {s: start(s, 1, [ways[s].ports()[0]]) for s in (2, 4)}
    everybody = [host, *guests.values()]
    for p in everybody:
        p.until("started")
    check("it starts once all are there, and says who is", all(net(p, "in")[-1]["seats"] == seats for p in everybody), [net(p, "in") for p in everybody])
    for p in everybody:
        net(p, "delay") or p.until("net", **{"is": "delay"})  # (it may come before `started`)
    last = [net(p, "delay")[-1]["ms"] for p in everybody]  # (each counts for itself how often the game asks)
    check("a button's delay is the same for all", max(last) - min(last) <= 4 and net(host, "delay")[-1]["ms"] >= 17, [net(p, "delay") for p in everybody])
    host.tell("pause"), guests[2].tell("save", slot=1), guests[2].tell("load", slot=1)
    for p in everybody:
        p.seen.clear(), [p.until("alive") for _ in range(4)]
    check("nobody can pause or load it", all(not [e for e in p.seen if e["ev"] in ("paused", "saved", "loaded")] and p.seen[-1].get("speed", 0) > 90 for p in everybody), [p.seen[-1] for p in everybody])
    t = time.time()
    guests[4].p.kill()
    for p in (host, guests[2]):
        p.until("ended")
    check("one is gone: the others hear who, and end", all(net(p, "gone") == [{"is": "gone", "seat": 4}] and p.p.wait(5) == 0 for p in (host, guests[2])), f"{time.time() - t:.1f} s", [net(p) for p in (host, guests[2])])
    # once more with two: one goes in order
    way = Way()
    host = start(3, 3, [way.ports()[1]], [2, 3])
    way.to_host = ("127.0.0.1", host.until("net", **{"is": "open"})["port"])
    guest = start(2, 3, [way.ports()[0]], [2, 3])
    host.until("started"), guest.until("started"), guest.until("alive")
    copy = f"{DATA}s2/GC/NetPlayTemp"
    there = os.path.exists(copy)
    t = time.time()
    left = guest.end()
    host.until("ended")
    check("who leaves in order ends it for the other one, and nobody is out of step", left == 0 == host.p.wait(5) and not net(host, "apart") + net(guest, "apart"), f"{time.time() - t:.1f} s", net(host))
    check("and the guest's copy of the host's saves goes with it", there and not os.path.exists(copy), there, os.path.exists(copy))
    # a host's game whose saves aren't home yet, as that player is still closing: nobody begins another one over them
    mark = f"{DATA}s1/WiiSession.host"
    with open(mark, "wb") as f:
        f.write(b"0001000000000000\n"), f.flush()
    held = W.HANDLE(_winapi.CreateFile(mark, 0x80000000, 0, 0, 3, 0, 0))
    p = start(1, 1, [5000], [1, 2])
    check("no new game while the last one's saves aren't home", p.until("error")["code"] == "cant_start" and p.p.wait(10) == 1 and os.path.exists(mark), p.seen[-2:])
    C.windll.kernel32.CloseHandle(held)
    host = start(1, 1, [5000], [1, 2])
    host.until("net", **{"is": "open"})
    check("and once it can be read, one that has nothing to bring home is just cleared away", not os.path.exists(mark))
    check("who doesn't want to wait any more can go", host.end() == 0)


def late_answers(_):
    """A guest who asks before the host is there, and hears each answer 1.6 s late: one try after the other would end the next, for good."""
    if WHICH != "dolphin":
        return
    way, seats = Way(late=0.8), [1, 2]
    host, guest = (Player("play", "--shared", "--parent", Parent().hwnd, "--game", SHOWS, data=f"{DATA}late{s}", env={"PLAYER_TEST_SHARED": "1 4"}) for s in seats)
    guest.tell("net", seat=2, host=1, seats=seats, ports=[way.ports()[0]])
    host.tell("net", seat=1, host=1, seats=seats, ports=[way.ports()[1]])
    port = host.until("net", **{"is": "open"})["port"]
    time.sleep(10)  # longer than a connected one may be silent, 8 s: the time before counts for nothing then
    way.to_host, t = ("127.0.0.1", port), time.time()
    try:
        host.until("net", secs=20, **{"is": "in", "seats": seats})
        took = time.time() - t
        guest.until("net", secs=5, **{"is": "in", "seats": seats})
    except AssertionError:
        took = 99
    check("a guest who asked too early, and hears the answers late, is in soon after the host is there", took < 5, f"{took:.1f} s", [e for e in guest.seen if e["ev"] != "alive"][-3:])
    for p in (host, guest):
        p.p.kill()
    alone = Player("play", "--shared", "--parent", Parent().hwnd, "--game", SHOWS, data=f"{DATA}late3", env={"PLAYER_TEST_SHARED": "1 4"})
    alone.tell("net", seat=2, host=1, seats=seats, ports=[Way().ports()[0]])
    time.sleep(2)
    t = time.time()
    check("a guest who waits for a host that isn't there can go at once", alone.end() == 0 and time.time() - t < 1, f"{time.time() - t:.1f} s")


def lying_host(_):
    """What a host with a changed player could say at the start. A guest believes none of it: no game, and nothing of their own is touched."""
    if WHICH != "dolphin":
        return
    env, seats = {"PLAYER_TEST_SHARED": "1 4"}, [1, 2]
    n = lambda *x: struct.pack(f">{len(x)}I", *x)
    devices = n(8, 0xFF, 0xFF, 0xFF)  # in the slots A, B and the two inside
    lies = {"the memory card lies somewhere else": (n(3) + b"USA", n(3) + b"../"),
            "slot A has a whole card": (devices, n(1, 0xFF, 0xFF, 0xFF)), "the console has a network card": (devices, n(8, 0xFF, 12, 0xFF)),
            "the console has a microphone": (devices, n(8, 4, 0xFF, 0xFF)), "its memory has another size": (b"\0" + n(0x01800000, 0x04000000), b"\1" + n(0x80000001, 0x04000000)),
            "you are number 1": (b"\0\2\0\2", b"\0\2\0\1"), "you have left": (b"\0\2\xA6\0", b"\0\2\x11\2")}

    def one(what):
        top = os.path.join(HERE, f"liar {list(lies).index(what)}")  # three folders down, as the lie goes up
        name = os.path.join(top, "a", "b", "data")
        way, own = Way(lies[what]), os.path.join(name + "2", "GC", "USA", "Card A", "own.gci")
        os.makedirs(os.path.dirname(own)), open(own, "wb").write(b"mine")
        both = [Player("play", "--shared", "--parent", Parent().hwnd, "--game", SHOWS, data=name + str(seat), env=env) for seat in seats]
        both[0].tell("net", seat=1, host=1, seats=seats, ports=[way.ports()[1]])
        way.to_host = ("127.0.0.1", both[0].until("net", secs=40, **{"is": "open"})["port"])
        both[1].tell("net", seat=2, host=1, seats=seats, ports=[way.ports()[0]])
        if what == "you have left":  # it knows better, and plays
            both[1].until("started", secs=40), both[1].until("alive")
            ok = both[1].end() == 0
        else:
            ok = both[1].until("error", secs=40)["code"] == "cant_play_together" and both[1].p.wait(10) == 1 and not any(e["ev"] == "started" for e in both[1].seen)
        both[0].end()
        strange = [f for d in ("", "a", os.path.join("a", "b")) for f in os.listdir(os.path.join(top, d)) if f not in ("a", "b", "data1", "data2")]
        strange += [f for f in os.listdir(os.path.join(name + "2", "GC")) if f not in ("USA", "EUR", "JAP", "JPN", "NetPlayTemp")]
        check(f"the host says: {what}. The guest doesn't believe it", way.lied and ok and open(own, "rb").read() == b"mine" and not strange, way.lied, strange, both[1].seen[-2:])

    def safe(what):
        try:
            one(what)
        except AssertionError as e:
            check(f"the host says: {what}. The guest doesn't believe it", False, str(e)[-300:])
    for some in (list(lies)[:4], list(lies)[4:]):
        threads = [threading.Thread(target=safe, args=(what,)) for what in some]
        [t.start() for t in threads], [t.join() for t in threads]


def lists(_):
    p = Player("list", "--games", GAMES, data=DATA + "4")
    if WHICH == "dolphin":
        # (one of the files keeps it busy for 3 s; a new program's first start can take long before that)
        p.until("hello")
        while rights(p.p.pid) == 0x2000 and time.time() - p.t0 < 15:
            time.sleep(0.05)
        check("reads the games with hardly any rights", rights(p.p.pid) == 0x1000 and p.q.empty(), rights(p.p.pid))
    done = p.until("done", 60)
    games = [e for e in p.seen if e["ev"] == "game"]
    want = (0, 15) if WHICH == "dolphin" else (9, 0)
    check("lists a folder of rubbish" if WHICH == "dolphin" else "lists its games", (done["games"], done["skipped"]) == want and p.p.wait(5) == 0 and len(games) == want[0],
          done, f"{(time.time() - p.t0) * 1000:.0f} ms")
    if WHICH == "dolphin":  # a GameCube disc with nothing on it, not even a name
        nameless = os.path.join(HERE, "nameless é")
        os.makedirs(nameless)
        open(os.path.join(nameless, "My own game.iso"), "wb").write(b"XXXE01".ljust(0x1C, b"\0") + struct.pack(">I", 0xC2339F3D) + bytes(0x100000))
        o = Player("list", "--games", nameless, data=DATA + "4")
        o.until("done")
        check("a game without a name is called by its file, not its path", [(e["name"], e["file"]) for e in o.seen if e["ev"] == "game"] ==
              [("My own game", os.path.join(nameless, "My own game.iso"))], [e.get("name") for e in o.seen if e["ev"] == "game"])
    e = Player("list", "--games", os.path.join(HERE, "no such folder"), data=DATA + "4")
    check("a folder that isn't there has no games", e.until("done")["games"] == 0)
    w = Player("list", "--games", os.environ["SystemRoot"], data=DATA + "4")
    w.until("hello"), time.sleep(0.5)
    t = time.time()
    w.p.stdin.close()
    check("a list of a huge folder ends when nobody listens", w.p.wait(15) == 0 and time.time() - t < 5, f"{(time.time() - t) * 1000:.0f} ms")
    f = Player("list", "--games", GAMES, data=LOOP)
    check("a data folder that can't be is an error", (WHICH == "stand-in" or f.until("error")["code"] == "data_folder") and f.p.wait(5) == (WHICH == "dolphin"))
    n = Player("play", "--game", LOOP, data=DATA + "4")
    check("refuses half its arguments", n.until("error")["code"] == "arguments" and n.p.wait(5) == 1)


def beside(parent):
    """The search and the pages' player run beside each other, and the search beside a game. Dolphin's folder isn't made for two."""
    if WHICH != "dolphin":
        return
    data, console = DATA + "beside", lambda who: os.path.join(DATA + "beside", who, "Wii", "shared2", "sys", "SYSCONF")
    p, l = Player("pad", "--parent", parent.hwnd, data=data), Player("list", "--games", GAMES, data=data)
    p.until("options"), p.tell("set", id="sharpness", to="2x"), p.until("options"), l.until("done", 60)
    how = [p.end(), l.p.wait(5), os.path.exists(console("Pad")), os.path.exists(console("List")), os.path.exists(os.path.join(data, "Wii"))]
    check("each has a console of its own, and none has touched the game's", how == [0, 0, True, True, False], how)
    g = play(parent, data=data)
    now = {o["id"]: o["set"] for o in g.until("options")["options"]}
    g.until("started")
    check("what's set on the pages counts in the game", now["sharpness"] == "2x" and g.end() == 0 and os.path.exists(console("")), now["sharpness"])
    # somebody else has the file, and keeps it (sharing with nobody)
    k = C.WinDLL("kernel32")
    k.CreateFileW.restype = W.HANDLE
    held = k.CreateFileW(console("Pad"), 0x80000000, 0, None, 3, 0, None)
    p = Player("pad", "--parent", parent.hwnd, data=data)
    p.until("options", 30)
    came = time.time() - p.t0
    k.CloseHandle(W.HANDLE(held))
    check("a console's file that can't be opened holds it up for a while, not for ever", held != W.HANDLE(-1).value and 4 < came < 12 and p.end() == 0, f"{came:.1f} s")


def threads_of_others():
    """Windows' own calls for a thread in another process."""
    k = C.WinDLL("kernel32")
    k.GetProcAddress.restype, k.GetProcAddress.argtypes = C.c_void_p, [W.HMODULE, C.c_char_p]
    k.GetModuleHandleW.restype = W.HMODULE
    k.CreateRemoteThread.restype, k.CreateRemoteThread.argtypes = W.HANDLE, [W.HANDLE, C.c_void_p, C.c_size_t, C.c_void_p, C.c_void_p, W.DWORD, C.c_void_p]
    k.K32EnumProcessModules.argtypes = [W.HANDLE, C.c_void_p, W.DWORD, C.c_void_p]
    k.VirtualAllocEx.restype = C.c_void_p
    return k


READS = b"\x48\x8b\x01\xc3"  # mov rax, [rcx]; ret


def code_at(these):
    """How far into the program these bytes of its code are."""
    exe = open(EXE, "rb").read()
    head = struct.unpack_from("<I", exe, 0x3C)[0]
    count, optional = struct.unpack_from("<H", exe, head + 6)[0], struct.unpack_from("<H", exe, head + 20)[0]
    parts = [struct.unpack_from("<8sIIII", exe, head + 24 + optional + 40 * i) for i in range(count)]
    _, _, rva, size, raw = next(p for p in parts if p[0].startswith(b".text"))
    return rva + exe.index(these, raw, raw + size) - raw


def crashes(parent):
    """A thread of ours runs one instruction of the program that reads where nothing is: the player has to name that very place."""
    k = threads_of_others()
    reads = code_at(READS)
    for kind, args in (("play", ("--parent", parent.hwnd, "--game", LOOP)), ("pad", ("--parent", parent.hwnd)), ("list", ("--games", GAMES))):
        k.SetErrorMode(2)  # no report of Windows' for these, and no dump (each time: Python sets it back when it loads a module)
        p = Player(kind, *args, data=DATA + "crash" + kind)
        p.until({"play": "started", "pad": "alive", "list": "hello"}[kind])
        base = C.c_void_p()  # the first module is the program
        k.K32EnumProcessModules(int(p.p._handle), C.byref(base), 8, C.byref(W.DWORD()))
        k.CreateRemoteThread(int(p.p._handle), None, 0, base.value + reads, 0x10, 0, None)
        first, second = p.until("crashed"), p.until("crashed")
        code, place = p.p.wait(10) & 0xFFFFFFFF, f"{os.path.basename(EXE)}+{reads:x}"
        check(f"{kind}: says where it crashed", first["at"] == [place] == second["at"][:1] and second["at"][1].upper().startswith("KERNEL32.DLL+")
              and (first["kind"], first["code"], first["step"]) == (kind, "c0000005", 0) and first["seconds"] < 20 and code == 0xC0000005, first, second["at"], f"exit {code:#x}")


class GamesThread:
    """The one the game runs on, stopped while it's in the code that Dolphin makes at run time. Nothing in there is known to Windows."""
    RCX, RDX, R8, R9, RSP, RIP = 0x80, 0x88, 0xB8, 0xC0, 0x98, 0xF8  # in Windows' CONTEXT

    def __init__(self, k, p):
        self.k, self.process = k, W.HANDLE(int(p.p._handle))
        k.OpenThread.restype = W.HANDLE
        for t in psutil.Process(p.p.pid).threads():
            self.thread, name = W.HANDLE(k.OpenThread(0x1FFFFF, False, t.id)), C.c_wchar_p()
            k.GetThreadDescription(self.thread, C.byref(name))
            if (name.value or "").startswith("CPU"):
                break
        room = C.create_string_buffer(1232 + 16)
        self.at = C.cast(C.addressof(room) + -C.addressof(room) % 16, C.POINTER(C.c_char * 1232)).contents
        self.room, part, end = room, (C.c_uint64 * 6)(), time.time() + 20
        while time.time() < end:
            k.SuspendThread(self.thread)
            struct.pack_into("<I", self.at, 0x30, 0x10000F)  # all of it but what a debugger adds
            if k.GetThreadContext(self.thread, self.at) and self.get(self.RSP) % 16 == 0:
                k.VirtualQueryEx(self.process, C.c_void_p(self.get(self.RIP)), part, 48)
                if part[5] & 0xFFFFFFFF == 0x20000 and part[4] >> 32 & 0xF0:  # nobody's file, and it may run
                    return
            k.ResumeThread(self.thread), time.sleep(0.001)
        raise AssertionError("never in its own code")

    def get(self, which):
        return struct.unpack_from("<Q", self.at, which)[0]

    def calls(self, to, first, back=None):
        """Goes on with a call of `to(first, 0, 0, 0)`; from there back to where it was, or to `back`. Where it was."""
        was, stack = bytes(self.at), self.get(self.RSP) - (0x408 if back else 8)
        self.k.WriteProcessMemory(self.process, C.c_void_p(stack), struct.pack("<Q", back or self.get(self.RIP)), 8, None)
        for which, value in (self.RCX, first), (self.RDX, 0), (self.R8, 0), (self.R9, 0), (self.RSP, stack), (self.RIP, to):
            struct.pack_into("<Q", self.at, which, value)
        self.goes_on(self.at)
        return was

    def goes_on(self, at):
        self.at[:] = bytes(at)
        assert self.k.SetThreadContext(self.thread, self.at)
        self.k.ResumeThread(self.thread)


def crashes_in_the_game(parent):
    """The same on the game's own thread, which is the one that matters most. And what's caught further in is no crash."""
    if WHICH != "dolphin":
        return
    k = threads_of_others()
    call = lambda module, name: k.GetProcAddress(k.GetModuleHandleW(module), name)
    started = lambda n: (k.SetErrorMode(2), p := play(parent, data=DATA + n, sets=["Dolphin.Core.EmulationSpeed=0.0"]), p.until("started"))[1]
    for what, where, first, code in ("a fault", None, 0x10, 0xC0000005), ("an exception nobody catches", call("kernelbase", b"RaiseException"), 0xE06D7363, 0xE06D7363):
        p, base = started("crash" + what[:5]), C.c_void_p()
        k.K32EnumProcessModules(int(p.p._handle), C.byref(base), 8, C.byref(W.DWORD()))
        GamesThread(k, p).calls(where or base.value + code_at(READS), first)
        one, two = p.until("crashed"), p.until("crashed")
        left, place = p.p.wait(10) & 0xFFFFFFFF, one["at"][0].lower()
        check(f"the game's own thread: says {what}", place == f"{os.path.basename(EXE)}+{code_at(READS):x}" if not where else place.startswith("kernelbase.dll+"), one, two["at"][:4])
        check("and ends with its code", (one["kind"], int(one["code"], 16), left) == ("play", code, code) and len(two["at"]) > 1, f"{left:#x}")
    p = started("caught")
    base, text = C.c_void_p(), k.VirtualAllocEx(int(p.p._handle), None, 4096, 0x3000, 4)
    k.K32EnumProcessModules(int(p.p._handle), C.byref(base), 8, C.byref(W.DWORD()))
    circle = base.value + code_at(b"\xeb\xfe")  # jmp to itself
    was = (t := GamesThread(k, p)).calls(call("kernel32", b"OutputDebugStringW"), text, circle)  # throws, and catches it itself
    time.sleep(0.5)
    k.SuspendThread(t.thread)
    k.GetThreadContext(t.thread, t.at)
    came = t.get(t.RIP) == circle
    t.goes_on(was)
    p.seen.clear(), p.until("alive"), p.until("alive")
    check("one that's caught further in is no crash, and the game goes on", came and p.end() == 0 and not [e for e in p.seen if e["ev"] == "crashed"], came)


def stranger(_):
    """Another program's thread in the player before its own first step, as overlays and antivirus programs do it."""
    k = threads_of_others()
    sleep = k.GetProcAddress(k.GetModuleHandleW("kernel32"), b"Sleep")  # at the same place in every program
    p = subprocess.Popen([EXE, "list", "--data", DATA + "stranger", "--games", GAMES], stdin=subprocess.PIPE, stdout=subprocess.PIPE, creationflags=4)  # suspended
    came = k.CreateRemoteThread(int(p._handle), None, 0, sleep, None, 0, None)
    gone = k.WaitForSingleObject(W.HANDLE(came), 5000) == 0
    psutil.Process(p.pid).resume()
    said = p.communicate(timeout=60)[0]
    check("another program's thread at the very start does no harm", gone and p.returncode == 0 and b'"done"' in said, f"exit {p.returncode & 0xFFFFFFFF:#x}")


def room(parent):
    """A game with others: it waits for the way there, and only a game with a patch goes on."""
    way = dict(port=50312, secret="ab" * 32, address="7f012c02")
    p = Player("play", "--parent", parent.hwnd, "--game", LOOP, "--room", data=DATA + "10")
    p.until("hello")
    for wrong in (dict(way, port=0), dict(way, secret="ab"), dict(way, secret="zz" * 32), dict(way, address="7f012c"), {}):
        p.tell("room", **wrong)
    time.sleep(1.5)
    check("in a room it waits until it's told a whole way", not [e for e in p.seen if e["ev"] in ("started", "error")] and p.p.poll() is None)
    p.tell("room", **way)
    if WHICH == "stand-in":
        p.until("started")
        check("and then starts", p.end() == 0)
    else:
        check("and a game without a patch goes no further", p.until("error")["code"] == "cant_play_together" and p.p.wait(10) == 1)
    q = Player("play", "--parent", parent.hwnd, "--game", LOOP, "--room", data=DATA + "10")
    q.until("hello")
    check("who doesn't want to wait any more can go", q.end() == 0)


def paged_disc(steps):
    """A GameCube disc whose program keeps menus in memory as `PageUp` reads them, one page after the other. A step is the
    part of the game, the page, and what turns it: a button (as the console sees it), or that many seconds."""
    base, data, table = 0x81200000, 0x81200800, 0x81200D00
    lis, ori, li = (lambda r, v: 0x3C000000 | r << 21 | v), (lambda r, v: 0x60000000 | r << 21 | r << 16 | v), (lambda r, v: 0x38000000 | r << 21 | v)
    stw, lwz = (lambda r, d, a: 0x90000000 | r << 21 | a << 16 | d), (lambda r, d, a: 0x80000000 | r << 21 | a << 16 | d)
    both = lambda r, a: [lis(r, a >> 16), ori(r, a & 0xFFFF)]
    blr, mftb = 0x4E800020, lambda r: 0x7C0C42E6 | r << 21
    to = lambda here, there, how: how | (4 * (there - here) & (0x3FFFFFC if how >> 26 == 18 else 0xFFFC))
    ALWAYS, EQUAL, NOT, LESS = 0x48000000, 0x41820000, 0x40820000, 0x41800000
    section, page = data + 0x10, data + 0x400
    # The console's own loader asks for three functions: nothing to do, nothing to load, and where the program begins.
    code = both(6, base + 4 * 16) + [stw(6, 0, 3), stw(6, 0, 4)] + both(6, base + 4 * 18) + [stw(6, 0, 5), blr]
    code += [0x60000000] * (16 - len(code)) + [li(3, 0), blr] + both(3, base + 4 * 24) + [blr] + [0x60000000] * 3
    code += both(10, 0xCC000000) + both(11, table) + both(12, data)
    code += [li(5, 0x0F06), 0xB0AA2000]  # the video output runs: with it the console reads its controllers
    step = len(code)
    code += [lwz(5, 0, 11), stw(5, 0x10, 12), lwz(5, 4, 11), stw(5, 0x404, 12), lwz(8, 8, 11), lwz(4, 12, 11), 0x396B0010]
    free = len(code)
    code += [lwz(6, 0x6404, 10), 0x74C70F00, to(free + 2, free, NOT)]  # until no button is down
    code += [mftb(9), 0x2C080000]
    code.append(to(len(code), len(code) + 4, EQUAL))
    held = len(code)
    code += [lwz(6, 0x6404, 10), 0x7CC74039, to(held + 2, held, EQUAL)]
    code.append(to(len(code), step, ALWAYS))
    code[held - 1] = to(held - 1, len(code), EQUAL)
    waits = len(code)
    code += [mftb(6), 0x7CC93050, 0x7C062040, to(waits + 3, waits, LESS), to(waits + 4, step, ALWAYS)]
    image = bytearray(0x1000)
    put = lambda at, *words: struct.pack_into(f">{len(words)}I", image, at - base, *words)
    put(base, *code)
    put(data, data + 4, section), put(section + 0x354, page), put(page + 8, 4)
    # (its clock goes at 40.5 MHz)
    put(table, *(w for part, page, turns in steps for w in (part, page, *((0, int(turns * 40_500_000)) if turns < 100 else (turns, 0)))))
    disc = bytearray(0x2460) + image
    disc[0:6], disc[0x20:0x24] = b"GPGE01", b"Page"
    struct.pack_into(">I", disc, 0x1C, 0xC2339F3D), struct.pack_into(">III", disc, 0x2450, base, len(image), 0)
    return bytes(disc)


def menus(_):
    """The way through a game's menus into a room, and the name that the others see."""
    said = lambda p: [e["at"] for e in p.seen if e["ev"] == "room"]
    if WHICH == "stand-in":
        for name, last in ("loop home", "home"), ("loop hand", "by_hand"):
            game = os.path.join(HERE, name + ".standin")
            open(game, "w").close()
            p = Player("play", "--parent", Parent().hwnd, "--game", game, "--room", data=DATA + name)
            p.until("hello"), p.tell("room", port=50312, secret="ab" * 32, address="7f012c02", name="Ann"), p.until("room", at=last)
            p.tell("join"), p.until("room", at="menus"), p.until("room", at="race")
            check(f"is at {last}, until it's told to join", said(p) == (["menus", "yours", "waiting", "race"] if last == "home" else ["menus"]) + [last, "menus", "yours", "waiting", "race"], said(p))
            p.end()
        return
    # A player with a patch for the made-up disc: the same program, in a folder of its own.
    own = os.path.join(HERE, "own")
    release = os.path.join(own, "rooms", "GPGE01r0")
    os.makedirs(release)
    os.link(EXE, os.path.join(own, "player.exe")), _winapi.CreateJunction(os.path.join(ROOT, "out", WHICH, "Sys"), os.path.join(own, "Sys"))
    open(os.path.join(release, "payload"), "w").close()
    with open(os.path.join(release, "way"), "w") as way:
        way.write("# page, where, buttons\npages 81200800\n57 menus south\n52 first south\n5a menus north south\n50 -\n6b yours\n8f waiting\n40 race\n89 home south\n")
    A, Y = 0x01000000, 0x08000000
    game = os.path.join(HERE, "pages.iso")
    # "Please wait" may come up often and anywhere, and the page where one waits shows for a moment between two choices, too.
    # A message that the game has lost the others is the way home wherever it comes. And the page that makes a licence at the
    # first start (52) may ask something else later: it's left to the person then.
    steps = [(1, 0x57, A), (1, 0x52, A), *[(1, 0x50, 0.2), (1, 0x77, 0.2)] * 7, (1, 0x5A, Y), (1, 0x5A, A), (2, 0x50, 1), (2, 0x6B, 1),
             (2, 0x8F, 1.5), (2, 0x6B, 1), (2, 0x8F, 4), (3, 0x50, 1), (3, 0x40, 1), (3, 0x89, A), (1, 0x5A, Y), (1, 0x5A, A),
             (1, 0x52, A), (2, 0x6B, 60)]
    open(game, "wb").write(paged_disc(steps))

    def go(n, name, pad):
        p = Player("play", "--parent", parents[n].hwnd, "--game", game, "--room", data=DATA + f"menus{n}", env={"PLAYER_TEST_PAD": pad}, exe=os.path.join(own, "player.exe"))
        p.until("hello"), p.tell("room", port=50312, secret="ab" * 32, address="7f012c02", name=name)
        return p
    parents = [Parent(), Parent()]
    p, q = go(0, "Zoe\u0308 \U0001f642\u00de Quite long", "1"), go(1, "", "2")
    try:
        p.until("room", 40, at="home")
        check("goes through the menus to the person's choice, and hears of the race and the way home", said(p) == ["menus", "yours", "waiting", "race", "home"], said(p))
        for _ in range(3):
            p.until("alive")
        check("and waits there", said(p)[-1] == "home")
        p.tell("join"), p.until("room", at="menus"), p.until("room", 25, at="by_hand")
        check("once more when it's told, and leaves to the person what it can't know", said(p)[-2:] == ["menus", "by_hand"], said(p))
        name = open(os.path.join(DATA + "menus0", "Wii", "hangouts", "name"), "rb").read().decode("utf-16-be")
        check("the name: ten letters, and what the game can't show is a ?", name == "Zo\u00eb ?? Qui", ascii(name))
        q.until("room", 40, at="by_hand")
        check("whoever presses a button takes over", said(q) == ["menus", "by_hand"], said(q))
        check("without a name there's none", not any(open(os.path.join(DATA + "menus1", "Wii", "hangouts", "name"), "rb").read()))
        p.end(), q.end()
    finally:
        os.rmdir(os.path.join(own, "Sys"))  # only the way there


def stand_in(parent):
    for name, want in (("crash", 0xC0000005), ("over", 0), ("broken", 1)):
        p = play(parent, game=os.path.join(GAMES, name + ".standin"))
        check(f"{name} does", (p.p.wait(10) & 0xFFFFFFFF) == want)
    p = play(parent, game=os.path.join(GAMES, "freeze.standin"))
    p.until("started"), time.sleep(5)
    while not p.q.empty():
        p.q.get()
    time.sleep(2.5)
    check("freeze does", p.q.empty() and p.p.poll() is None)
    p.p.kill()


def lane(n):
    parent = Parent()
    for _ in range(5):
        r = play(parent, data=f"{DATA}lane{n}")
        r.until("started")
        times.append(time.time() - r.t0)
        if r.end():
            bad.append(r.p.returncode)
        r.p.stdin.close()


def together(*jobs):
    def safe(job, arg):
        try:
            job(arg)
        except Exception as e:
            bad.append(e)
            check(getattr(job, "__name__", "?"), False, repr(e)[:600])
    threads = [threading.Thread(target=safe, args=j) for j in jobs]
    [t.start() for t in threads], [t.join() for t in threads]


times, bad = [], []
make_games()
before = registry()
home = [os.path.join(os.environ["APPDATA"], "Dolphin Emulator"), os.path.join(os.path.expanduser("~"), "Documents", "Dolphin Emulator")]
had = [os.path.exists(h) for h in home]
ONLY = sys.argv[2:]
JOBS = ((basics, Parent()), (ends, None), (keys, None), (options, None), (saves, None), (lists, None), (network, Parent()), (lending, Parent()), (rumble, Parent()), (dead_zones, Parent()), (moving_stick, Parent()), (room, Parent()), (shared, None), (lying_host, None), (late_answers, None), (menus, None), (beside, Parent()), (stranger, None), (crashes, Parent()), (crashes_in_the_game, Parent()))
# In three waves: each start of Dolphin takes longer the more there are at once, and a dozen and more came close to the 15 s that `until` waits. The last ones have several players each.
SECOND = ("rumble", "dead_zones", "moving_stick", "room", "menus", "beside", "stranger")
THIRD = ("shared", "lying_host", "late_answers")
for wave in range(3):
    together(*[j for j in JOBS if (j[0].__name__ in SECOND) + 2 * (j[0].__name__ in THIRD) == wave and (not ONLY or j[0].__name__ in ONLY)])
if WHICH == "stand-in" and not ONLY:
    together((stand_in, Parent()))
ONLY or together(*[(lane, n) for n in range(4)])
left = [p for p in Player.pids if psutil.pid_exists(p) and f"hangouts-player-{WHICH}" in psutil.Process(p).name()]  # (Windows gives a number again: another suite beside this one may have it)
check("20 starts and stops", len(times) == (0 if ONLY else 20) and not left and not bad, bad, left, f"{min(times or [0]) * 1000:.0f} to {max(times or [0]) * 1000:.0f} ms, four at a time")
check("the registry as before", registry() == before)
check("nothing left where they were started", os.listdir(CWD) == [], os.listdir(CWD))
check("no Dolphin folder made elsewhere", [os.path.exists(h) for h in home] == had)
gc.collect()
shutil.rmtree(HERE, ignore_errors=True)
sys.exit(1 if failed else 0)
