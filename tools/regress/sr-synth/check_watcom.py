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

"""SR's output for pe_watcom.asm: check_watcom.py OUTPUT_DIR"""
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1])


def read(kind):
    text = "\n".join(p.read_text() for p in sorted(root.glob(f"seg*_{kind}.llinc")))
    lines = (line.split(";")[0].strip() for line in text.splitlines())
    return [line for line in lines if line]


def check(condition, message):
    if not condition:
        sys.exit(f"check_watcom.py: {message}")


code = read("code")
data = read("data")


def table(register, following):
    for index, line in enumerate(code):
        match = re.fullmatch(rf"mov {register}, (loc_[0-9A-F]+)", line)
        if match:
            break
    else:
        check(False, f"no PC-get load of {register}")
    check(code[index + 1:index + 1 + len(following)] == following,
          f"after the load of {register}: {code[index + 1:index + 4]}")
    label = match.group(1)
    check(f"proc {label}" not in code, f"{label} is translated as code")
    check(f"dlabel {label}" in data, f"{label} has no label in the data")
    items = []
    for line in data[data.index(f"dlabel {label}") + 1:]:
        match = re.fullmatch(r"db (\d+)(?: dup (\d+))?", line)
        if match:
            items += [int(match.group(1))] * int(match.group(2) or 1)
        elif line.startswith("daddr "):
            items.append(line)
        else:
            break
    return items


items = table("edi", ["add esp, esp, 8", "add eax, eax, 1"])
check(items[:4] == [0xD4, 0xC3, 0xB2, 0xA1], f"table: {items}")
check(str(items[4]).startswith("daddr loc_"), f"the table's relocation: {items}")
check(items[5:9] == [0x18, 0x07, 0xF6, 0xE5], f"table: {items}")

items = table("ebx", ["sub eax, eax, 1"])
check(items[:4] == [0xCC, 0xBB, 0xAA, 0x99], f"table without ret N: {items}")

check(not any(re.fullmatch(r"mov esi, loc_[0-9A-F]+", line) for line in code), "an ordinary call became PC-get")
check(any(re.fullmatch(r"mov tmp1, .*ExitProcess.*", line) for line in code), "cmp of the import's slot")
check(any(re.fullmatch(r"mov edx, (0x1234|4660)", line) for line in code), "the replacement of the nop")
