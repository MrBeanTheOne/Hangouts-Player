"""Whether the game's sound goes to the device it's told, by what Windows says of the player's sessions. The test game makes
no sound, but devices are opened: only those named here, and with `default` also Windows' default.

  python test/output.py <part of a device's name> <part of another's> [default]          (needs pycaw)"""
import os, sys, time

names, with_default = sys.argv[1:3], "default" in sys.argv[3:]
if len(names) < 2:
    sys.exit(__doc__)
sys.argv = ["quiet", "dolphin"]
here = os.path.dirname(os.path.abspath(__file__))
quiet = {"__file__": os.path.join(here, "quiet.py"), "__name__": "quiet"}
exec(compile(open(quiet["__file__"], encoding="utf-8").read().split("\ntimes, bad = [], []\n")[0], "quiet", "exec"), quiet)

import comtypes
from pycaw.pycaw import AudioUtilities, IAudioSessionControl2, IAudioSessionManager2


def outputs():
    """Windows' id and name of each that's there."""
    found = AudioUtilities.GetDeviceEnumerator().EnumAudioEndpoints(0, 1)
    all_ = [AudioUtilities.CreateDevice(found.Item(i)) for i in range(found.GetCount())]
    return {d.id: d.FriendlyName for d in all_}


def plays_on(pid):
    """The devices where this process has a running stream."""
    on, found = [], AudioUtilities.GetDeviceEnumerator().EnumAudioEndpoints(0, 1)
    for i in range(found.GetCount()):
        device = found.Item(i)
        manager = device.Activate(IAudioSessionManager2._iid_, comtypes.CLSCTX_ALL, None).QueryInterface(IAudioSessionManager2)
        sessions = manager.GetSessionEnumerator()
        for n in range(sessions.GetCount()):
            session = sessions.GetSession(n)
            if session.GetState() == 1 and session.QueryInterface(IAudioSessionControl2).GetProcessId() == pid:
                on.append(device.GetId())
    return on


all_ = outputs()
ids = [next((i for i, name in all_.items() if n.lower() in name.lower()), None) for n in names]
default = AudioUtilities.GetDeviceEnumerator().GetDefaultAudioEndpoint(0, 0).GetId()
if None in ids or ids[0] == ids[1]:
    sys.exit(f"not two of these: {list(all_.values())}")
a, b = ids
print("default:", all_[default])

real = quiet["subprocess"].Popen  # with a sound device, which the other tests never open
quiet["subprocess"].Popen = lambda args, **more: real([x for x in args if x != "--silent"], **more)
quiet["make_games"]()
check, parent = quiet["check"], quiet["Parent"]()
p = quiet["Player"]("play", "--parent", parent.hwnd, "--game", quiet["LOOP"], "--output", a)
said = p.until("output")["on"]
time.sleep(0.5)
check("starts on the first", said == a and plays_on(p.p.pid) == [a], all_.get(said))
p.until("alive"), p.until("alive")
gaps, before = [], len(p.seen)
for i in range(10):
    to, t = (b, a)[i % 2], time.time()
    p.tell("output", to=to)
    said = p.until("output")["on"]
    gaps.append(round((time.time() - t) * 1000))
    if said != to:
        break
    time.sleep(0.25)
speeds = [round(e["speed"]) for e in p.seen[before:] + [p.until("alive")] if e["ev"] == "alive"]
check("ten times back and forth", said == a and plays_on(p.p.pid) == [a], f"{min(gaps)} to {max(gaps)} ms each")
p.tell("pause"), p.until("paused"), p.tell("output", to=b), p.until("output"), time.sleep(0.3)
quiet_now = plays_on(p.p.pid)
p.tell("resume"), p.until("resumed"), time.sleep(0.5)
check("while paused, and it goes on there", quiet_now == [] and plays_on(p.p.pid) == [b])
if with_default:
    p.tell("output", to="{0.0.0.00000000}.{00000000-0000-0000-0000-000000000000}")
    said = p.until("output")["on"]
    time.sleep(0.3)
    check("one that isn't there: the default, and it says so", said == "" and plays_on(p.p.pid) == [default])
    p.tell("output", to=b), p.until("output"), p.tell("output", to=""), time.sleep(0.5)
    check("back to the default", p.until("output")["on"] == "" and plays_on(p.p.pid) == [default])
check("the game doesn't slow down for a switch", len(speeds) > 2 and all(97 < s < 103 for s in speeds), speeds)
check("ends properly", p.end() == 0)
sys.exit(1 if quiet["failed"] else 0)
