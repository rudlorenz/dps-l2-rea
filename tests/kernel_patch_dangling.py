#!/usr/bin/env python3
"""the kernel_patch_check helper: HOOKG's jump targets CAVEG's span while
CAVEG is DISABLED - the raw-address path the label assembler cannot catch."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get("KMOD", os.path.join(HERE, "..", "dps-l2", "mod")))
sys.path.insert(0, os.environ.get("KP_HELPERS", HERE))
from kernel_patch import PatchSet  # noqa: E402
from kernel_patch_check import BASE, make_image  # noqa: E402

d = sys.argv[1]
img = os.path.join(d, "k.bin")
open(img, 'wb').write(make_image({BASE + 0x100: 0xAABBCCDD}))

ps = PatchSet(kernel="dangling-test", base=BASE)
ps.declare('CAVEG', default_off=True)      # disabled: select() drops it
ps.declare('HOOKG')                        # but does NOT require it
ps.in_group('CAVEG')
L, spans = ps.asm(BASE + 0x800, [(':cave',), ('li', 'v0', 1), ('jr', 'ra'), ('nop',)])
ps.in_group('HOOKG')
ps.P(BASE + 0x100, 0xAABBCCDD, 'j', L[':cave'])   # a J into the disabled span
ps.apply(img, os.path.join(d, "dang.bin"))
print("SHOULD NOT GET HERE")
