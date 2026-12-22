#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Adds receive mode to a copy of the stock mt7925 driver: hook.py DIRECTORY. Refuses if anything looks different from what it knows."""
import os, re, shutil, sys

here, dst = os.path.dirname(os.path.abspath(__file__)), sys.argv[1]


def edit(name, *changes):
    p = os.path.join(dst, name); s = open(p).read()
    for pat, new in changes:
        s, n = re.subn(pat, new, s, flags=re.M)
        if n != 1: sys.exit(f"{name}: expected one match, found {n}: {pat}")
    open(p, "w").write(s)


H = (r'^#include "mcu\.h"\n', '#include "mcu.h"\n#include "wfpv_sdr.h"\n')
edit("Makefile", (r"^(mt7925e-y := .*)$", r"\1 wfpv_sdr.o"))
edit("pci_mcu.c", H, (r"^\terr = mt7925_run_firmware\(dev\);\n", "\tif (wfpv_sdr)\n\t\treturn wfpv_sdr_start(dev);\n\n\terr = mt7925_run_firmware(dev);\n"))
SLEEP = "\tif (wfpv_sdr) {\n\t\twfpv_sdr_suspend();\n\t\treturn 0;\n\t}\n"
resume = r"_mt7925_pci_resume\(struct device \*device, bool restore\)"	# newer kernels wrap it
if not re.search(resume, open(os.path.join(dst, "pci.c")).read()): resume = r"mt7925_pci_resume\(struct device \*device\)"
edit("pci.c", H,
     (r"^(static int mt7925e_init_reset\(struct mt792x_dev \*dev\)\n\{\n)", r"\1" + "\tif (wfpv_sdr)\n\t\treturn 0;\n"),
     (r"^\tmt7925e_unregister_device\(dev\);\n", "\tif (wfpv_sdr)\n\t\twfpv_sdr_stop(dev);\n\telse\n\t\tmt7925e_unregister_device(dev);\n"),
     (r"^(static int mt7925_pci_suspend\(struct device \*device\)\n\{\n)", r"\1" + SLEEP),
     (r"^(static int " + resume + r"\n\{\n)", r"\1" + SLEEP))
for f in ("wfpv_sdr.c", "wfpv_sdr.h", "resident.h", "pump.h", "unpack.h", "../third_party/mt7921_sdr_ioctl.h"):
    shutil.copy(os.path.join(here, f), dst)
