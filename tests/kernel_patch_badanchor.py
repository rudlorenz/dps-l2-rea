#!/usr/bin/env python3
"""the kernel_patch_check helper: an anchor that must fail validation.
The output path PRE-EXISTS - the check asserts apply() never touches it."""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get("KMOD", os.path.join(HERE, "..", "dps-l2", "mod")))
sys.path.insert(0, os.environ.get("KP_HELPERS", HERE))
from kernel_patch_check import BASE, build_ps, emit_all, make_image  # noqa: E402

d = sys.argv[1]
img, out = os.path.join(d, "k.bin"), os.path.join(d, "out2.bin")
open(img, 'wb').write(make_image({BASE + 0x100: 0xAABBCCDD,
                                   BASE + 0x104: 0x11223344}))
ps = build_ps()
emit_all(ps)
ps.in_group('HOOKG')
ps.P(BASE + 0x100, 0xAABBCCDD, 'j', 0x80010100)
ps.in_group(None)
ps.anchor(BASE + 0x104, 0xDEADBEEF)     # WRONG
ps.apply(img, out)
print("SHOULD NOT GET HERE")
