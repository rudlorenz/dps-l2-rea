#!/usr/bin/env python3
"""the kernel_patch_check helper: the required-zero range is not zero."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get("KMOD", os.path.join(HERE, "..", "dps-l2", "mod")))
sys.path.insert(0, os.environ.get("KP_HELPERS", HERE))
from kernel_patch import PatchSet  # noqa: E402
from kernel_patch_check import BASE, make_image  # noqa: E402

d = sys.argv[1]
img = os.path.join(d, "k.bin")
open(img, 'wb').write(make_image({BASE + 0x900: 0x12345678}))   # inside the range

ps = PatchSet(kernel="zero-test", base=BASE)
ps.declare('X')
ps.in_group('X')
ps.require_zero(BASE + 0x800, BASE + 0xA00)
ps.apply(img, os.path.join(d, "z.bin"))
print("SHOULD NOT GET HERE")
