#!/usr/bin/env python3
#
#  src/tools/milkymcp/test_milkymcp.py
#
#  Copyright 2026 hngt
#
#  This file is part of Milkytracker.
#
#  Milkytracker is free software: you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation, either version 3 of the License, or
#  (at your option) any later version.
#
#  Milkytracker is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with Milkytracker.  If not, see <http://www.gnu.org/licenses/>.
#
"""End-to-end test for milkymcp: drives the server over stdio like an MCP client.

Usage: test_milkymcp.py <path/to/milkymcp> <resources/music dir>
"""

import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import wave


class Client:
    def __init__(self, exe):
        self.proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, text=True)
        self.next_id = 1

    def request(self, method, params=None):
        msg = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        if params is not None:
            msg["params"] = params
        self.next_id += 1
        self.proc.stdin.write(json.dumps(msg) + "\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        if not line:
            raise RuntimeError("server closed stdout; stderr: " + self.proc.stderr.read())
        resp = json.loads(line)
        assert resp["id"] == msg["id"], resp
        return resp

    def notify(self, method):
        self.proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method}) + "\n")
        self.proc.stdin.flush()

    def call(self, name, expect_error=False, **args):
        resp = self.request("tools/call", {"name": name, "arguments": args})
        assert "result" in resp, resp
        result = resp["result"]
        is_error = result.get("isError", False)
        text = result["content"][0]["text"]
        if is_error != expect_error:
            raise AssertionError("%s(%s) -> %s" % (name, args, text))
        if "structuredContent" in result:
            return result["structuredContent"]
        return text

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=10)


def write_sine_wav(path, freq=261.63, seconds=0.5, rate=44100):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        frames = b"".join(struct.pack("<h", int(20000 * math.sin(2 * math.pi * freq * i / rate)))
                          for i in range(int(seconds * rate)))
        w.writeframes(frames)


def write_extensible_wav(path, channels=2, bits=24, frames=1000, rate=44100):
    """WAVE_FORMAT_EXTENSIBLE PCM (tag 0xFFFE) with a JUNK chunk first, like sox/DAW output."""
    nbytes = bits // 8
    data = bytearray()
    for i in range(frames):
        v = int(0.5 * (2 ** (bits - 1) - 1) * math.sin(2 * math.pi * 440 * i / rate))
        data += v.to_bytes(nbytes, "little", signed=True) * channels
    guid = struct.pack("<H", 1) + bytes.fromhex("000000001000800000aa00389b71")
    fmt = struct.pack("<HHIIHHHHI", 0xFFFE, channels, rate, rate * channels * nbytes,
                      channels * nbytes, bits, 22, bits, 0) + guid
    body = b"WAVE" + b"JUNK" + struct.pack("<I", 28) + bytes(28)
    body += b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data)) + bytes(data)
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)


def wav_peak(path):
    with wave.open(path, "rb") as w:
        data = w.readframes(w.getnframes())
    samples = struct.unpack("<%dh" % (len(data) // 2), data)
    return max(abs(s) for s in samples) if samples else 0


def check(cond, msg):
    if not cond:
        raise AssertionError(msg)


def main():
    exe, music = sys.argv[1], sys.argv[2]
    tmp = tempfile.mkdtemp(prefix="milkymcp-test-")
    c = Client(exe)

    # --- handshake ---------------------------------------------------------
    init = c.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                    "clientInfo": {"name": "test", "version": "0"}})
    check(init["result"]["protocolVersion"] == "2025-06-18", init)
    c.notify("notifications/initialized")
    tools = {t["name"] for t in c.request("tools/list")["result"]["tools"]}
    for name in ["song_new", "song_open", "song_save", "song_info", "pattern_get", "pattern_write",
                 "orders_set", "sample_load", "render_wav", "effects_reference"]:
        check(name in tools, "missing tool " + name)
    check(c.request("bogus/method")["error"]["code"] == -32601, "unknown method")
    check(c.request("ping")["result"] == {}, "ping")

    # --- cell notation round trip -------------------------------------------
    c.call("song_new", channels=4, title="mcp test", bpm=140, speed=5)
    cells = [
        "C-4 01 40 A0F", "C#5 02 20 F06", "=== .. .. ...", "B-7 80 -4 E91", "C-0 0A +F 3FF",
        "D-3 .. d2 B02", "E-2 .. u3 D10", "F-1 .. s5 G20", "G-6 .. v7 H01", "A-4 .. p8 K03",
        "--- .. l4 L10", "--- .. r5 P0F", "--- .. m9 R31", "--- .. .. T12", "--- .. .. X12",
        "--- .. .. X25", "--- .. .. 037", "--- .. .. 8FF", "--- .. .. 9A0", "--- .. .. C40",
        "--- .. .. EC3", "--- .. .. ED2", "--- .. .. E60", "--- .. .. 7A4",
    ]
    text = "\n".join("%03d | %s |" % (i, cell) for i, cell in enumerate(cells))
    c.call("pattern_write", pattern=0, text=text)
    out = c.call("pattern_get", pattern=0, row_end=len(cells) - 1, channel_end=0)
    got = [line.split("|")[1].strip() for line in out.splitlines()[2:]]
    check(got == cells, "cell round trip:\n" + "\n".join("%s != %s" % (a, b) for a, b in zip(got, cells) if a != b))

    # flats and lowercase accepted
    c.call("pattern_write", pattern=0, text="db4 01 40 a0f", row_start=30, channel_start=1)
    check(c.call("pattern_get", pattern=0, format="json", row_start=30, row_end=30)["cells"][0]["note"] == "C#4", "flat")

    # cells interface keeps unspecified fields
    c.call("pattern_write", pattern=0, cells=[{"row": 0, "channel": 0, "volume": 32}])
    check("C-4 01 20 A0F" in c.call("pattern_get", pattern=0, row_end=0), "partial cell edit")

    # bad input is rejected and nothing is written
    before = c.call("pattern_get", pattern=0)
    err = c.call("pattern_write", expect_error=True, pattern=0, text="040 | C-4 01 40 A0F |\n041 | H-4 01 .. ... |")
    check("bad note" in err, err)
    check(c.call("pattern_get", pattern=0) == before, "failed write must not modify the pattern")
    c.call("pattern_write", expect_error=True, pattern=0, text="C-4 01 40 A0F", channel_start=4)  # channel 4 of 4
    c.call("pattern_get", expect_error=True, pattern=7)

    # --- build a small song ------------------------------------------------
    sine = os.path.join(tmp, "sine.wav")
    write_sine_wav(sine)
    # WAVE_FORMAT_EXTENSIBLE 24 bit stereo loads as 16 bit audio, not as raw 8 bit noise
    ext = os.path.join(tmp, "ext24.wav")
    write_extensible_wav(ext)
    s = c.call("sample_load", instrument=1, path=ext)
    check(s["length"] == 1000 and s["bits"] == 16, s)
    # an unsupported RIFF variant (4 channels) is an error, never a raw import
    quad = os.path.join(tmp, "quad.wav")
    write_extensible_wav(quad, channels=4, bits=16)
    err = c.call("sample_load", expect_error=True, instrument=1, path=quad)
    check("unsupported RIFF" in err, err)

    c.call("song_new", channels=4, title="sine song")
    s = c.call("sample_load", instrument=1, path=sine)
    check(s["length"] == 22050 and s["bits"] == 16, s)
    s = c.call("sample_set", instrument=1, loop="forward", volume=50)
    check(s["loop"] == "forward" and s["loop_length"] == 22050 and s["volume"] == 50, s)
    c.call("pattern_write", pattern=0, text="C-4 01 40 ...\n\n\n\nE-4 01 .. ...\n\n\n\nG-4 01 .. ...\n\n\n\n=== .. .. ...",
           channel_start=0)
    # blank lines are skipped, so rows are 0..3 here
    rows = c.call("pattern_get", pattern=0, format="json")["cells"]
    check([r["row"] for r in rows] == [0, 1, 2, 3], rows)
    p = c.call("pattern_new", copy_from=0, append_to_orders=True)
    check(p["pattern"] == 1 and p["orders"] == [0, 1], p)
    check(c.call("pattern_transpose", pattern=1, semitones=12).startswith("Transposed 3"), "transpose")
    check("C-5 01 40" in c.call("pattern_get", pattern=1, row_end=0), "transposed note")
    o = c.call("orders_set", orders=[0, 1, 0, 3])
    check(o["patterns"] == 4, o)
    info = c.call("song_info")
    check(info["orders"] == [0, 1, 0, 3] and info["instruments"][0]["name"] == "sine.wav", info)

    xm = os.path.join(tmp, "song.xm")
    check(c.call("song_save", path=xm)["format"] == "xm", "save xm")
    wav = os.path.join(tmp, "song.wav")
    r = c.call("render_wav", path=wav)
    check(r["seconds"] > 1, r)
    check(wav_peak(wav) > 1000, "rendered audio is silent")

    # reopen and compare
    reference = [c.call("pattern_get", pattern=i) for i in range(4)]
    c.call("song_new")
    info = c.call("song_open", path=xm)
    check(info["title"] == "sine song" and info["orders"] == [0, 1, 0, 3] and not info["modified"], info)
    check([c.call("pattern_get", pattern=i) for i in range(4)] == reference, "XM round trip changed patterns")
    check(c.call("instrument_list")["instruments"][0]["samples"][0]["loop"] == "forward", "loop kept")

    # MOD export
    mod = os.path.join(tmp, "song.mod")
    res = c.call("song_save", path=mod)
    check(res["format"] == "mod", res)
    info = c.call("song_open", path=mod)
    check(info["loaded_format"] == "mod" and info["orders"] == [0, 1, 0, 3], info)

    # --- existing songs survive load/save unchanged ------------------------
    for name in sorted(os.listdir(music)):
        if not name.endswith(".xm"):
            continue
        src = os.path.join(music, name)
        info = c.call("song_open", path=src)
        pats = [c.call("pattern_get", pattern=i) for i in range(len(info["patterns"]))]
        out = os.path.join(tmp, "resaved-" + name)
        c.call("song_save", path=out)
        info2 = c.call("song_open", path=out)
        check(info2["orders"] == info["orders"], name + ": orders changed")
        check([c.call("pattern_get", pattern=i) for i in range(len(info2["patterns"]))] == pats,
              name + ": patterns changed after save")
        a = os.path.join(tmp, "a.wav")
        b = os.path.join(tmp, "b.wav")
        c.call("song_open", path=src)
        c.call("render_wav", path=a, to_order=min(3, len(info["orders"]) - 1))
        c.call("song_open", path=out)
        c.call("render_wav", path=b, to_order=min(3, len(info["orders"]) - 1))
        check(open(a, "rb").read() == open(b, "rb").read(), name + ": rendering differs after save")
        print("ok  round trip", name)

    # --- resources ---------------------------------------------------------
    res = c.request("resources/read", {"uri": "milkytracker://pattern/0"})["result"]["contents"][0]
    check(res["text"].startswith("Pattern 0"), res)
    check("error" in c.request("resources/read", {"uri": "milkytracker://nope"}), "bad resource")

    c.close()
    print("ok  all milkymcp tests passed")


if __name__ == "__main__":
    main()
