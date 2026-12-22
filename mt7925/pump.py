#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""The loop that runs on the card's own processor (RV32I) and sends captured samples to the computer, frame by frame.

It is the one from WLAN Commander Sensor's driver, changed to run until the next command arrives instead of for a fixed
number of frames. Prints pump.h; `pump.py --check` compares it with the file that is there.

Registers on entry, from the resident program: t0 mailbox, a7 number of this command, t2 command, t1 = 2.
"""
import os, re, struct, sys

R = {n: i for i, n in enumerate("zero ra sp gp tp t0 t1 t2 s0 s1 a0 a1 a2 a3 a4 a5 a6 a7 s2 s3 s4 s5 s6 s7 s8 s9 s10 s11 t3 t4 t5 t6".split())}
BASE = 0x0090d500
SRC = """
        addi t1, zero, 3
        beq  t2, t1, start
        jal  zero, 0x90d2f8             # not ours: back to the resident program
start:  lui  a0, 0x820c8                # frame memory
        lui  a1, 0x82023                # capture engine
        lui  a2, 0xb0000                # frame memory as seen from here, page n at n << 15 of the frame number
        lui  a3, 0x38001                # header of a 4096 byte frame
        lui  a4, 0x80000
        addi a4, a4, 0x400
        lui  a5, 0x82010
        lui  s4, 0x1fff0
        addi s5, zero, 32
        addi s9, zero, 4
        lui  s6, 1
        addi s6, s6, -1
next:   lw   t1, 0(t0)                  # a new command ends the loop
        bne  t1, a7, done
        sw   a4, 0x350(a0)              # ask for the next page
alloc:  lw   t1, 0x350(a0)
        blt  t1, zero, alloc
        lw   t1, 0x354(a0)
        and  t1, t1, s6
        beq  t1, s6, next               # none free: the computer is behind, try again
        srli t2, t1, 5
        andi t2, t2, 63
wait:   lw   s2, 0(t0)                  # with a page in hand: send it whatever it holds, or it would be lost
        bne  s2, a7, send
        lw   s2, 0xb4(a1)               # which page is being written? Read twice, it moves
        srli s2, s2, 10
        andi s2, s2, 63
        lw   s3, 0xb4(a1)
        srli s3, s3, 10
        andi s3, s3, 63
        bne  s2, s3, wait
        sub  s2, s2, t2
        andi s2, s2, 63
        blt  s2, s9, wait               # not finished yet
        bge  s2, s5, wait               # overtaken: wait for the next round
send:   slli s2, t1, 15
        or   s2, s2, a2
        sw   a3, 0(s2)
        fence
        or   s3, s4, t1
        sw   s3, 0x324(a0)
        sw   a5, 0x320(a0)
busy:   lw   s2, 0x320(a0)
        blt  s2, zero, busy
        jal  zero, next
done:   jal  zero, 0x90d480             # acknowledge, then take the new command
"""


def assemble():
    lines, labels, pc = [], {}, BASE
    for raw in SRC.strip("\n").split("\n"):
        t = raw.split("#")[0].strip()
        if m := re.match(r"(\w+):\s*(.*)", t):
            labels[m[1]] = pc; t = m[2]
        if t:
            lines.append((pc, t.replace(",", " ").split())); pc += 4
    out = []
    num = lambda s: int(s, 0)
    for pc, (op, *a) in lines:
        if op == "fence": out.append(0x0330000f); continue
        if op == "lui": out.append((num(a[1]) & 0xfffff) << 12 | R[a[0]] << 7 | 0x37); continue
        if op == "jal":
            o = (labels[a[1]] if a[1] in labels else num(a[1])) - pc
            assert -(1 << 20) <= o < 1 << 20
            out.append((o >> 20 & 1) << 31 | (o >> 1 & 0x3ff) << 21 | (o >> 11 & 1) << 20 | (o >> 12 & 0xff) << 12 | R[a[0]] << 7 | 0x6f); continue
        if op in ("beq", "bne", "blt", "bge"):
            o = labels[a[2]] - pc; assert -4096 <= o < 4096
            f = {"beq": 0, "bne": 1, "blt": 4, "bge": 5}[op]
            out.append((o >> 12 & 1) << 31 | (o >> 5 & 63) << 25 | R[a[1]] << 20 | R[a[0]] << 15 | f << 12 | (o >> 1 & 15) << 8 | (o >> 11 & 1) << 7 | 0x63); continue
        if op in ("lw", "sw"):
            m = re.match(r"(\w+)\((\w+)\)", a[1]); i, b = num(m[1]), R[m[2]]
            out.append((i & 0xfff) << 20 | b << 15 | 2 << 12 | R[a[0]] << 7 | 0x03 if op == "lw" else
                       (i >> 5 & 0x7f) << 25 | R[a[0]] << 20 | b << 15 | 2 << 12 | (i & 31) << 7 | 0x23); continue
        if op in ("addi", "andi", "slli", "srli"):
            f = {"addi": 0, "andi": 7, "slli": 1, "srli": 5}[op]
            out.append((num(a[2]) & 0xfff) << 20 | R[a[1]] << 15 | f << 12 | R[a[0]] << 7 | 0x13); continue
        f7, f3 = {"sub": (0x20, 0), "or": (0, 6), "and": (0, 7)}[op]
        out.append(f7 << 25 | R[a[2]] << 20 | R[a[1]] << 15 | f3 << 12 | R[a[0]] << 7 | 0x33)
    return out


def header():
    w = assemble(); s = "/* SPDX-License-Identifier: GPL-2.0 */\n/* Made by pump.py, which has the source. Don't edit. */\nstatic const u32 wfpv_pump[] = {\n"
    for i in range(0, len(w), 6): s += "\t" + " ".join(f"0x{x:08x}," for x in w[i:i + 6]) + "\n"
    return s + "};\n"


if __name__ == "__main__":
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pump.h")
    if "--check" in sys.argv: sys.exit(0 if open(f).read() == header() else "pump.h is not what pump.py makes")
    open(f, "w").write(header())
