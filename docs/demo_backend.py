#!/usr/bin/env python3
"""Stands in for repack_user with a made-up game, for screenshots and trying the window:

    REPACK_USER_BACKEND=docs/demo_backend.py repack_user-gui "/games/Harbour Lights [Repack]"
"""
import json
import sys
import time
from pathlib import Path

HERO = Path(__file__).resolve().parent / "demo-hero.png"
LIBRARY = "/games/SteamLibrary"
MB = 10**6
FILES = [("data-01.bin", ["FreeArc 4x4", "OGGRE (Ogg)", "SREP", "Tornado"], 4400, 5200),
         ("data-02.bin", ["SREP", "lolz"], 3400, 4000),
         ("data-03.bin", ["SREP", "lolz"], 441, 2000),
         ("data-04.bin", ["SREP", "Razor"], 46, 147),
         ("data-05.bin", ["SREP", "FreeArc dispack", "FreeArc delta", "Razor"], 21, 118)]
STOP_AT = 0.62      # leaves the window in the middle of the job


def emit(**event):
    print(json.dumps(event), flush=True)


def scan():
    emit(event="scan", folder=sys.argv[1], missing=[], suggested=1,
         files=[{"name": n, "kind": "FreeArc archive", "decoders": d, "packed": p * MB, "size": s * MB,
                 "optional": False} for n, d, p, s in FILES],
         games=[{"appid": 1, "name": "Harbour Lights", "problem": "", "hero": str(HERO),
                 "library": LIBRARY, "free": 340_000 * MB}])


def unpack():
    jobs = [("check", "Check files", "", 570)]
    jobs += [(n, n, ", ".join(d), s) for n, d, _, s in FILES]
    jobs += [("rebuild", "Rebuild and verify game files", "", 4600)]
    emit(event="steps", target=f"{LIBRARY}/steamapps/common/Harbour Lights",
         steps=[{"id": i, "title": t, "detail": d} for i, t, d, _ in jobs])
    total, done = sum(j[3] for j in jobs), 0
    for name, *_, size in jobs:
        for part in range(1, 11):
            now = (done + size * part / 10) / total
            emit(event="progress", id=name, value=part / 10, total=now)
            if now >= STOP_AT and "--finish" not in sys.argv:
                time.sleep(3600)
            time.sleep(0.02)
        done += size


scan() if "--detect" in sys.argv else unpack()
