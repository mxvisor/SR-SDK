#!/usr/bin/env python3
#
#  Copyright (C) 2026 mxvisor
#
#  Permission is hereby granted, free of charge, to any person obtaining a copy of
#  this software and associated documentation files (the "Software"), to deal in
#  the Software without restriction, including without limitation the rights to
#  use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
#  of the Software, and to permit persons to whom the Software is furnished to do
#  so, subject to the following conditions:
#
#  The above copyright notice and this permission notice shall be included in all
#  copies or substantial portions of the Software.
#
#  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
#  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
#  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
#  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
#  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
#  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
#  SOFTWARE.
#

"""Reader of NE (New Executable) programs: 16-bit protected-mode DOS programs
of Borland's RTM (Borland Pascal 7, BC++ for DPMI16) and Win16 modules.

Prints the NE header, the segment table, the imports (modules and ordinals,
with the names of the KERNEL ordinals the DPMI16 runtime emulates), the entry
table and a summary of the relocations of every segment.

Usage: neparse.py EXE [--relocs] [--entries] [--json]

  --relocs   every relocation: segment:offset, the kind of the address
             (selector, far pointer, off16, ...) and its target; the chains of
             a relocation that is not additive are followed, one line per place
  --entries  every entry of the entry table
  --json     all of it as one JSON object (for scripts)
"""

import json
import os
import struct
import sys
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

# the KERNEL ordinals of Windows 3.x that RTM and Win16 programs import
KERNEL_NAMES = {
    1: "FatalExit", 3: "GetVersion", 15: "GlobalAlloc", 16: "GlobalReAlloc",
    17: "GlobalFree", 18: "GlobalLock", 19: "GlobalUnlock", 20: "GlobalSize",
    21: "GlobalHandle", 22: "GlobalFlags", 23: "LockSegment", 24: "UnlockSegment",
    91: "InitTask", 102: "DOS3Call", 107: "SetErrorMode", 113: "__AHSHIFT",
    114: "__AHINCR", 132: "GetWinFlags", 137: "FatalAppExit", 170: "AllocCStoDSAlias",
    171: "AllocDStoCSAlias", 172: "AllocAlias", 173: "__ROMBIOS", 174: "__A000H",
    175: "AllocSelector", 176: "FreeSelector", 177: "PrestoChangoSelector",
    178: "__WINFLAGS", 179: "__D000H", 180: "LongPtrAdd", 181: "__B000H",
    182: "__B800H", 183: "__0000H", 184: "GlobalDosAlloc", 185: "GlobalDosFree",
    186: "GetSelectorBase", 187: "SetSelectorBase", 188: "GetSelectorLimit",
    189: "SetSelectorLimit", 190: "__E000H", 191: "GlobalPageLock",
    192: "GlobalPageUnlock", 193: "__0040H", 194: "__F000H", 195: "__C000H",
    196: "SelectorAccessRights", 197: "GlobalFix", 198: "GlobalUnfix",
}

# address type of a relocation record (its first byte)
ATYPE = {0: "lobyte", 2: "selector", 3: "farptr", 5: "off16", 11: "farptr48", 13: "off32"}
# its relocation type (the second byte, without the additive flag 4)
RTYPE = {0: "internal", 1: "import-ordinal", 2: "import-name", 3: "osfixup"}

# segment flags
SEG_DATA = 0x0001
SEG_MOVABLE = 0x0010
SEG_PRELOAD = 0x0040
SEG_RELOCS = 0x0100
SEG_DISCARD = 0x1000


def u8(d, o):
    return d[o]


def u16(d, o):
    return struct.unpack_from("<H", d, o)[0]


def u32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def pstring(d, o):
    """a string with a length byte"""
    return d[o + 1:o + 1 + d[o]].decode("latin-1")


class NeImage:
    """the parts of an NE file SR and the runtime need"""

    def __init__(self, path):
        with open(path, "rb") as file:
            d = self.data = file.read()
        if d[:2] != b"MZ":
            raise ValueError("not an MZ file")
        ne = self.ne = u32(d, 0x3C)
        if d[ne:ne + 2] != b"NE":
            raise ValueError("no NE header at e_lfanew 0x%x" % ne)
        self.linker = (d[ne + 2], d[ne + 3])
        self.flags = u16(d, ne + 0x0C)
        self.autodata = u16(d, ne + 0x0E)
        self.heap = u16(d, ne + 0x10)
        self.stack = u16(d, ne + 0x12)
        self.ip, self.cs = u16(d, ne + 0x14), u16(d, ne + 0x16)
        self.sp, self.ss = u16(d, ne + 0x18), u16(d, ne + 0x1A)
        nseg = u16(d, ne + 0x1C)
        nmod = u16(d, ne + 0x1E)
        segtab = ne + u16(d, ne + 0x22)
        restab = ne + u16(d, ne + 0x24)
        resname = ne + u16(d, ne + 0x26)
        modref = ne + u16(d, ne + 0x28)
        impname = ne + u16(d, ne + 0x2A)
        enttab = ne + u16(d, ne + 0x04)
        entlen = u16(d, ne + 0x06)
        self.align = u16(d, ne + 0x32) or 9
        self.target_os = d[ne + 0x36]
        self.has_resources = restab != resname

        self.name = pstring(d, resname)
        self.modules = [pstring(d, impname + u16(d, modref + 2 * i)) for i in range(nmod)]
        self._impname = impname

        self.segments = []
        for i in range(nseg):
            o = segtab + 8 * i
            sector, length, flags, minalloc = struct.unpack_from("<HHHH", d, o)
            seg = {
                "number": i + 1,
                "file": sector << self.align,
                "length": length or (0x10000 if sector else 0),
                "flags": flags,
                "minalloc": minalloc or 0x10000,
                "data": bool(flags & SEG_DATA),
            }
            seg["relocs"] = self._relocs(seg) if flags & SEG_RELOCS else []
            self.segments.append(seg)

        self.entries = self._entries(enttab, entlen)

    def _relocs(self, seg):
        d = self.data
        o = seg["file"] + seg["length"]
        count = u16(d, o)
        body = seg_bytes = d[seg["file"]:seg["file"] + seg["length"]]
        out = []
        for k in range(count):
            r = o + 2 + 8 * k
            atype, rflags, off = d[r], d[r + 1], u16(d, r + 2)
            rtype, additive = rflags & 3, bool(rflags & 4)
            a, b = u16(d, r + 4), u16(d, r + 6)
            rec = {"atype": ATYPE.get(atype, "atype%d" % atype), "rtype": RTYPE[rtype],
                   "additive": additive}
            if rtype == 0:
                if a & 0xFF == 0xFF:
                    rec["target"] = {"entry": b}
                else:
                    rec["target"] = {"segment": a & 0xFF, "offset": b}
            elif rtype == 1:
                rec["target"] = {"module": self.modules[a - 1], "ordinal": b}
            elif rtype == 2:
                rec["target"] = {"module": self.modules[a - 1],
                                 "name": pstring(d, self._impname + b)}
            else:
                rec["target"] = {"osfixup": a, "value": b}
            # the places: one for an additive record, else a chain through the
            # words at the places, ended by 0xFFFF
            places = []
            p = off
            while True:
                places.append(p)
                if additive or p + 2 > len(seg_bytes):
                    break
                nxt = u16(seg_bytes, p)
                if nxt == 0xFFFF or nxt in places or len(places) > 0x10000:
                    break
                p = nxt
            rec["places"] = places
            out.append(rec)
        return out

    def _entries(self, o, length):
        d = self.data
        end = o + length
        out = []
        ordinal = 1
        while o < end:
            count, kind = d[o], d[o + 1] if o + 1 < end else 0
            o += 2
            if count == 0:
                break
            if kind == 0:
                ordinal += count
                continue
            for _ in range(count):
                if kind == 0xFF:
                    flags, seg, off = d[o], d[o + 3], u16(d, o + 4)
                    o += 6
                else:
                    flags, seg, off = d[o], kind, u16(d, o + 1)
                    o += 3
                out.append({"ordinal": ordinal, "segment": seg, "offset": off,
                            "movable": kind == 0xFF, "flags": flags})
                ordinal += 1
        return out

    def segment_bytes(self, n):
        """the bytes of segment n (1-based), padded with zeros to minalloc"""
        s = self.segments[n - 1]
        b = self.data[s["file"]:s["file"] + s["length"]] if s["file"] else b""
        return b + bytes(max(0, s["minalloc"] - len(b)))


def target_str(t):
    if "segment" in t:
        return "%d:%04X" % (t["segment"], t["offset"])
    if "entry" in t:
        return "entry %d" % t["entry"]
    if "ordinal" in t:
        name = KERNEL_NAMES.get(t["ordinal"], "") if t["module"] == "KERNEL" else ""
        return "%s.%d%s" % (t["module"], t["ordinal"], " " + name if name else "")
    if "name" in t:
        return "%s.%s" % (t["module"], t["name"])
    return "osfixup %d" % t["osfixup"]


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    opts = set(a for a in argv[1:] if a.startswith("--"))
    if len(args) != 1 or opts - {"--relocs", "--entries", "--json"}:
        print(__doc__.split("\n\n", 2)[2].strip(), file=sys.stderr)
        return 2
    img = NeImage(args[0])

    if "--json" in opts:
        out = {k: getattr(img, k) for k in ("name", "flags", "autodata", "heap", "stack", "ip",
                                            "cs", "sp", "ss", "align", "target_os", "modules",
                                            "entries")}
        out["segments"] = img.segments
        json.dump(out, sys.stdout, indent=1)
        print()
        return 0

    print("module %s, NE at 0x%X, linker %d.%02d, flags 0x%04X, target OS %d, alignment %d"
          % (img.name, img.ne, img.linker[0], img.linker[1], img.flags, img.target_os,
             1 << img.align))
    print("entry %d:%04X, stack %d:%04X, autodata segment %d, heap 0x%X, stack size 0x%X%s"
          % (img.cs, img.ip, img.ss, img.sp, img.autodata, img.heap, img.stack,
             ", resources" if img.has_resources else ""))
    print("imported modules: %s" % ", ".join(img.modules))
    print()
    print(" seg  type  file     length  minalloc  flags  relocs  (selector, farptr, off16, other)")
    for s in img.segments:
        kinds = Counter(r["atype"] for r in s["relocs"] for _ in r["places"])
        other = sum(v for k, v in kinds.items() if k not in ("selector", "farptr", "off16"))
        print(" %3d  %-4s  %06X   %5d   %6d   %04X   %5d   (%d, %d, %d, %d)"
              % (s["number"], "DATA" if s["data"] else "CODE", s["file"], s["length"],
                 s["minalloc"], s["flags"], sum(kinds.values()),
                 kinds["selector"], kinds["farptr"], kinds["off16"], other))

    imports = Counter()
    for s in img.segments:
        for r in s["relocs"]:
            if "module" in r["target"]:
                imports[target_str(r["target"])] += len(r["places"])
    print()
    print("imports (places):")
    for k in sorted(imports, key=lambda k: (k.split(".")[0], int(k.split(".")[1].split()[0])
                                            if k.split(".")[1].split()[0].isdigit() else 0)):
        print("  %-40s %d" % (k, imports[k]))

    if "--entries" in opts:
        print()
        print("entries:")
        for e in img.entries:
            print("  %4d  %d:%04X%s" % (e["ordinal"], e["segment"], e["offset"],
                                        " movable" if e["movable"] else ""))

    if "--relocs" in opts:
        print()
        print("relocations:")
        for s in img.segments:
            for r in s["relocs"]:
                for p in r["places"]:
                    print("  %d:%04X  %-8s %s%s" % (s["number"], p, r["atype"],
                                                   target_str(r["target"]),
                                                   " (additive)" if r["additive"] else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
