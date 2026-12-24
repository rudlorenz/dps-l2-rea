#!/usr/bin/env python3
"""player_profile_check.py — build 207 Phase 6: the versioned
player-profile gates.

TWO halves of one contract: the hiby_player facts the mod depends on
(gp/GOT slots, framework function/object addresses, the widget record,
the whole-binary fingerprint: exact ELF size + sentinel words) live in
dps-l2/mod/libdpsmod/player_profile.h, and they must match BOTH the
source that consumes them and the real player binary.

  --header-only TRACE PROFILE      (the wall, source-only — the player
                                     binary is untracked/LFS-invisible
                                     to nix): the profile parses, every
                                     moved constant is really gone from
                                     the TU and really referenced by it,
                                     the fingerprint gate exists
                                     UNCONDITIONALLY (the 207 pair flip
                                     armed DPSMOD_UI_V2 as the default —
                                     default-define present in the TU,
                                     no seam guard left around the
                                     gate), and the sentinel addresses
                                     sit inside the player's documented
                                     LOAD range.

  --player PLAYER TRACE PROFILE    (the firmware audit's H section,
                                     against the extracted stock player):
                                     everything above PLUS the fixture
                                     validation: the ELF size equals
                                     PP_PLAYER_SIZE, every sentinel word
                                     is present at its address, and
                                     EVERY patch-table {addr, orig} pair
                                     in libdpsmod_trace.c (patches,
                                     hook_patches, anim_patches) matches
                                     the binary word-for-word — i.e. the
                                     full verify()-before-write contract
                                     is proven against the shipped
                                     player, not just the source.

No external deps: the ELF32 program headers are parsed by hand.
"""
import re
import struct
import sys

n_fail = 0


def check(cond, msg):
    global n_fail
    print(("  ok   " if cond else "  FAIL ") + msg)
    if not cond:
        n_fail += 1


def parse_profile(profile_path):
    """the profile header: size, base, build, sentinels."""
    txt = open(profile_path).read()
    m = re.search(r"^#define PP_PLAYER_SIZE\s+(\d+)u", txt, re.M)
    size = int(m.group(1)) if m else None
    m = re.search(r"^#define PP_PLAYER_BASE\s+0x([0-9a-fA-F]+)u", txt, re.M)
    base = int(m.group(1), 16) if m else None
    m = re.search(r'^#define PP_PLAYER_BUILD\s+"([^"]+)"', txt, re.M)
    build = m.group(1) if m else None
    sents = []
    m = re.search(r"^#define PP_SENTINELS \{(.*?)^\}", txt, re.M | re.S)
    if m:
        for addr_s, word_s, what in re.findall(
                r"\{\s*0x([0-9a-fA-F]+),\s*0x([0-9a-fA-F]+),\s*\"([^\"]*)\"\s*\}",
                m.group(1)):
            sents.append((int(addr_s, 16), int(word_s, 16), what))
    return {"size": size, "base": base, "build": build, "sentinels": sents, "txt": txt}


def parse_patch_tables(trace_path):
    """every {addr, orig, repl} row in the three patch tables."""
    txt = open(trace_path).read()
    out = {}
    for name in ("patches", "hook_patches", "anim_patches"):
        m = re.search(r"\b%s\[\]\s*=\s*\{(.*?)\n\};" % name, txt, re.S)
        rows = []
        if m:
            for a, o in re.findall(r"\{\s*0x([0-9a-fA-F]+),\s*0x([0-9a-fA-F]+),\s*0x[0-9a-fA-F]+\s*\}",
                                  m.group(1)):
                rows.append((int(a, 16), int(o, 16)))
        out[name] = rows
    return out


# the constants that must live ONLY in the profile (moved 2026-12-22):
MOVED = ["GP_APP", "TR_CREATE_OBJ", "TR_VGROUP_STR", "TR_GET_CHILD", "TR_STK_CASES",
         "TR_EXIT_STUB", "TR_DATA_SET", "TR_ROW_BOUND", "TR_ROW_BOUND_9",
         "TR_ROW_BOUND_0", "TR_SET_CONTENT", "LG_IMAGE_LOAD", "LG_IMAGE_UNLOAD",
         "LG_VW_SET_BG", "LG_VW_ADD_VIEW", "LG_VW_SET_VISIBLE", "LG_VW_REDRAW",
         "LG_VW_RANGE2", "LG_DLG_SET_TIMEOUT", "LG_DLG_MSG_STR", "LG_IMAGEVIEW_STR",
         "LG_TEXTVIEW_STR", "LG_RING_PRED"]
# raw literals that must NOT survive in the TU (they are PP_ names now):
RAW_GONE = ["0x701318", "0x4a6600"]


def header_only_checks(trace_path, profile_path):
    prof = parse_profile(profile_path)
    trace = open(trace_path).read()

    print("== the profile parses")
    check(prof["size"] is not None, "PP_PLAYER_SIZE present (%s)" % prof["size"])
    check(prof["build"] == "V1.3", "PP_PLAYER_BUILD present (%s)" % prof["build"])
    check(prof["base"] == 0x400000, "PP_PLAYER_BASE present (0x%x)" % (prof["base"] or 0))
    check(len(prof["sentinels"]) >= 7,
          "the sentinel table parses (%d entries)" % len(prof["sentinels"]))

    print("== the TU consumes the profile, not raw copies")
    for name in MOVED:
        check("#define %s" % name not in trace,
              "%s is not re-defined in the TU" % name)
        check(re.search(r"\b%s\b" % name, trace) is not None,
              "%s is referenced by the TU" % name)
    for raw in RAW_GONE:
        check(raw not in re.sub(r"/\*.*?\*/", "", trace, flags=re.S),
              "%s has no code occurrence in the TU (it is a PP_ name now)" % raw)
    check('#include "player_profile.h"' in trace, "the TU includes player_profile.h")

    print("== the fingerprint gate is armed (the 207 pair flip: default-on)")
    check("player_profile_check()" in trace, "the gate function is called")
    check("player_profile_mismatch" in trace, "the mismatch status file is written")
    check(re.search(r"#ifndef DPSMOD_UI_V2\n#define DPSMOD_UI_V2 1\n#endif", trace)
          is not None,
          "the TU default-defines DPSMOD_UI_V2 (the seam is production now)")
    check(re.search(r"#ifdef DPSMOD_UI_V2(.*?)#endif", trace, re.S) is None,
          "no DPSMOD_UI_V2 seam guard survives the flip (the armed code is unconditional)")
    check(re.search(r"static const char \*player_profile_check\(void\)", trace)
          is not None and re.search(r"=\s*player_profile_check\(\);", trace) is not None,
          "the gate definition + its constructor call are both present")

    print("== the sentinel addresses sit inside the player's LOAD range")
    if prof["base"] is not None:
        for addr, _w, what in prof["sentinels"]:
            check(prof["base"] <= addr < 0x710000,
                  "sentinel %#x (%s) inside [0x400000, 0x710000)" % (addr, what))


def elf32_segments(data):
    """[(vaddr, memsz, file-offset, filesz)] for every PT_LOAD."""
    assert data[:4] == b"\x7fELF" and data[4] == 1, "not an ELF32 little-endian file"
    e_phoff, = struct.unpack_from("<I", data, 0x1C)
    e_phentsize, e_phnum = struct.unpack_from("<HH", data, 0x2A)
    segs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_offset, p_vaddr = struct.unpack_from("<III", data, off)
        p_filesz, = struct.unpack_from("<I", data, off + 0x10)
        if p_type == 1:  # PT_LOAD
            segs.append((p_vaddr, p_offset, p_filesz))
    return segs


def word_at(data, segs, addr):
    for vaddr, off, filesz in segs:
        if vaddr <= addr < vaddr + filesz and addr + 4 <= vaddr + filesz:
            return struct.unpack_from("<I", data, off + (addr - vaddr))[0]
    return None


def fixture_checks(player_path, trace_path, profile_path):
    header_only_checks(trace_path, profile_path)
    prof = parse_profile(profile_path)
    data = open(player_path, "rb").read()
    segs = elf32_segments(data)

    print("== the fixture binary")
    check(len(data) == prof["size"],
          "the player ELF size == PP_PLAYER_SIZE (%d vs %d)" % (len(data), prof["size"]))
    check(len(segs) >= 2, "PT_LOAD segments parsed (%d)" % len(segs))

    print("== the fingerprint sentinels")
    for addr, want, what in prof["sentinels"]:
        got = word_at(data, segs, addr)
        check(got == want,
              "sentinel %#x (%s): %#x" % (addr, what, want)
              if got == want else
              "sentinel %#x (%s): got %#x, want %#x" % (addr, what, got, want))

    print("== every patch-table anchor word (the verify() contract)")
    tables = parse_patch_tables(trace_path)
    n = 0
    for name, rows in tables.items():
        bad = 0
        for addr, orig in rows:
            got = word_at(data, segs, addr)
            if got != orig:
                bad += 1
                check(False, "%s: anchor %#x got %#x, want %#x" % (name, addr, got, orig))
            n += 1
        if not bad:
            check(len(rows) > 0, "%s: %d anchors verified against the fixture" % (name, len(rows)))
    check(n >= 18, "the three tables carry %d anchors, all checked" % n)


def main():
    args = sys.argv[1:]
    if len(args) == 4 and args[0] == "--player":
        fixture_checks(args[1], args[2], args[3])
    elif len(args) == 3 and args[0] == "--header-only":
        header_only_checks(args[1], args[2])
    else:
        print(__doc__)
        return 2
    if n_fail:
        print("PLAYER PROFILE: %d FAILURES" % n_fail)
        return 1
    print("ALL PLAYER PROFILE CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
