#!/usr/bin/env python3
"""Frame phase of AESOUT A (CH2) against LR or BLS (CH1), Tektronix 7D20.

Usage: phase7d20.py [N [OUT.json]] [--ref lr|bls]   (N records, default 100)

Needs the GPIB driver (python3-gpib, /dev/gpib0) and the 7D20 at address 4,
set to 2 us/div (25 ns per sample), BOTH. Each record is frozen with
AQR HOLD:ON before both memories are read, otherwise they come from different
sweeps. AESOUT shows the received signal only with AESMUX = bypass.

Phase = time from the reference edge to the X/Z preamble start, modulo one
frame; per record in [-1/2, 1/2) frame, the statistics unwrapped around the
circular mean (so a phase near 1/2 frame averages correctly). Every reference edge in a record is paired with
every preamble; the combinations are reported separately as a check.

--ref lr (trigger AUTO): reference = start of the left frame, the falling LR
edge (I2S). Rising edges and Y preambles are shifted by half a frame (LR
assumed 50 % duty).

--ref bls (trigger NORMAL on the rising edge; on the bench TRIGGER LEVEL:1.0,
SLOPE:PLUS worked, lower levels didn't): reference = rising BLS edge, the
block start the firmware's phase meter captures. Y preambles are shifted by
half a frame. Z preambles found in a record are also evaluated unwrapped,
i.e. the block phase. --delay DIV delays the record by DIV divisions after the
trigger (TRIGGER POSITION:-DIV, at most 1500 div = 3 ms at 2 us/div); the
reference is then the trigger point, which is quantized to the sample clock
(about +-12.5 ns), and the 7D20's timebase error grows with the delay. A Z preamble about 50 frames before BLS shows up at
142.5 frames = 2968.75 us after the previous BLS: --delay 1483.
"""
import argparse
import json
import math
import statistics as st
import time

import Gpib

ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
ap.add_argument("n", nargs="?", type=int, default=100, help="number of records")
ap.add_argument("out", nargs="?", help="JSON output file")
ap.add_argument("--ref", choices=("lr", "bls"), default="lr", help="signal on CH1")
ap.add_argument("--delay", type=float, default=0,
                help="--ref bls: trigger delay in divisions (7D20 TRIGGER POSITION, up to 1500)")
ap.add_argument("--fs", type=float, default=48000, help="nominal sampling rate, if the record doesn't give the period")
ARGS = ap.parse_args()

d = Gpib.Gpib(0, 4)


def q(s, n=20000):
    d.write(s)
    return d.read(n).decode(errors="replace").strip()


def curve(mem):
    d.write("DATA ENCDG:ASCII,MEMORY:%d" % mem)
    r = q("CURVE?")
    return [float(x) for x in r.split(" ", 1)[1].split(",") if x]


def crossings(v, thr):
    """List of (time in samples, +1 rising / -1 falling), linear interpolation."""
    out = []
    for i in range(len(v) - 1):
        a, b = v[i] - thr, v[i + 1] - thr
        if (a < 0) != (b < 0):
            out.append((i + a / (a - b), 1 if b > a else -1))
    return out


def preambles(edges, ui):
    """Preamble starts as (time, 'X'|'Y'|'Z') from edge times; ui in samples."""
    t = [e[0] for e in edges]
    runs = [round((t[i + 1] - t[i]) / ui) for i in range(len(t) - 1)]
    res = []
    i = 3
    while i + 3 < len(runs):
        if runs[i] == 3 and all(r <= 2 for r in runs[i - 3:i]):
            pat = tuple(runs[i:i + 4])
            kind = {(3, 3, 1, 1): "X", (3, 2, 1, 2): "Y", (3, 1, 1, 3): "Z"}.get(pat)
            if kind:
                res.append((t[i], kind))
                i += 4
                continue
        i += 1
    return res


def wrap(x, per):
    """x modulo per, in [-per/2, per/2)."""
    return (x + per / 2) % per - per / 2


def unwrap_circular(vals, per):
    """Values modulo per, unwrapped around their circular mean."""
    if not vals:
        return vals
    a = [2 * math.pi * x / per for x in vals]
    m = math.atan2(sum(map(math.sin, a)), sum(map(math.cos, a))) * per / (2 * math.pi)
    return [m + wrap(x - m, per) for x in vals]


def main():
    if ARGS.ref == "bls":
        d.write("TRIGGER POSITION:%g" % -ARGS.delay)   # negative = delay, positive = pretrigger
    xincr = float(q("WFMPRE?").split("XINCR:")[1].split(",")[0])
    combos, pers, records = {}, [], []
    zraw = []
    bad = 0
    for k in range(ARGS.n):
        d.write("AQR HOLD:OFF")
        time.sleep(0.5)
        d.write("AQR HOLD:ON")      # freeze, so that both memories come from one sweep
        time.sleep(0.2)
        v1 = curve(1)
        v2 = curve(2)       # leaves DATA on memory 2; its trigger point:
        ptoff = float(q("WFMPRE?").split("PT.OFF:")[1].split(",")[0])
        e1 = crossings(v1, (min(v1) + max(v1)) / 2)
        e2 = crossings(v2, (min(v2) + max(v2)) / 2)
        fall = [t for t, s in e1 if s < 0]
        rise = [t for t, s in e1 if s > 0]
        if ARGS.ref == "lr":
            allt = sorted(fall + rise)
            pers += [2 * (b - a) for a, b in zip(allt, allt[1:])]
        # BLS mode: the local clock is the reference, so the nominal period is
        # exact, while the 7D20's own estimate would be amplified by a delay
        per = st.mean(pers) if pers and ARGS.ref == "lr" else 1 / (ARGS.fs * xincr)
        pre = preambles(e2, per / 128)
        if ARGS.ref == "bls":
            # BLS is a pulse once per block: only its rising edge counts; the
            # frame period comes from the preamble spacing (half a frame)
            # with a delay, the BLS edge is outside the record: use the trigger point
            edges = [("rise", ptoff)] if ARGS.delay else [("rise", t) for t in rise]
            zraw += [(tp - te) * xincr * 1e9 for _, te in edges for tp, kd in pre if kd == "Z"]
        else:
            edges = [("fall", t) for t in fall] + [("rise", t) for t in rise]

        res = {}
        for se, te in edges:
            for tp, kd in pre:
                key = se + "->" + ("XZ" if kd in "XZ" else "Y")
                # subframe and edge belong together: fall/BLS rise -> X/Z, LR rise -> Y
                same = (kd in "XZ") == (se == "fall" or ARGS.ref == "bls")
                off = 0 if same else per / 2
                res.setdefault(key, []).append(wrap(tp - te - off, per) * xincr * 1e9)
        new = unwrap_circular([x for vv in res.values() for x in vv], per * xincr * 1e9)
        for key, vv in res.items():
            combos.setdefault(key, []).extend(vv)
        if new:
            records.append(st.mean(new))
        else:
            bad += 1
        print("%3d  pre %s  %s" % (k, "".join(kd for _, kd in pre),
              "  ".join("%s %s" % (kk, " ".join("%.1f" % x for x in vv))
                        for kk, vv in sorted(res.items()))), flush=True)

    d.write("AQR HOLD:OFF")
    frame = st.mean(pers) * xincr * 1e9 if pers and ARGS.ref == "lr" else 1e9 / ARGS.fs
    print("\nreference %s, xincr %.1f ns, frame %.1f ns (fs %.2f Hz), records without pair %d"
          % (ARGS.ref.upper(), xincr * 1e9, frame, 1e9 / frame, bad))
    for name, s in sorted(combos.items()) + [("record", records)]:
        s = unwrap_circular(s, frame)
        if name == "record":
            records = s
        if len(s) > 1:
            print("%-9s: n=%3d  mean %+8.1f ns (%+.5f frame)  sd %5.1f ns  min %+.1f  max %+.1f"
                  % (name, len(s), st.mean(s), st.mean(s) / frame, st.stdev(s), min(s), max(s)))
    if len(records) > 1:
        print("record mean: standard error %.1f ns" % (st.stdev(records) / len(records) ** 0.5))
    if zraw:
        print("Z preambles: %d, BLS rise -> Z mean %.1f ns = %.4f frames (sd %.1f ns)"
              % (len(zraw), st.mean(zraw), st.mean(zraw) / frame, st.stdev(zraw) if len(zraw) > 1 else 0))
    if ARGS.out:
        json.dump({"ref": ARGS.ref, "xincr": xincr, "frame_ns": frame, "combos": combos,
                   "records": records, "z_ns": zraw}, open(ARGS.out, "w"))


main()
