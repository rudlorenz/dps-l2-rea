#!/usr/bin/env python3
"""gen_version.py - the central versioning generator + drift gate.

One source of version truth: dps-l2/mod/VERSION.  This script emits the
generated headers the artifacts #include and CHECKS that every version
surface agrees with the truth file:

  emit (default)  write libdpsmod/dpsmod_version.h and
                  scrobbler/scrobbler_version.h (content-stable: a
                  regenerating run rewrites only on drift, so a clean tree
                  stays clean in git)
  --check         exit non-zero with a message on ANY drift:
                    - a generated header missing/stale/hand-edited
                    - libdpsmod_trace.c defining its own VER again
                    - scrobbled.c hardcoding its version again
                    - S92_00_dpsmod's VER= disagreeing with the truth
                    - a consumer forgetting the include

Usage: gen_version.py [moddir] [--emit|--check]
       moddir defaults to this script's directory (the nix check passes it
       explicitly - the flake source path is read-only in the check).
"""
import os
import sys

HDR = "/* GENERATED from dps-l2/mod/VERSION by gen_version.py - do not edit.\n" \
      " * The one source of version truth is the VERSION file; regenerate\n" \
      " * with gen_version.py (the build runs it, checks.version gates it). */\n"

SO_HEADER = HDR + """#ifndef DPSMOD_VERSION_H
#define DPSMOD_VERSION_H

#define VER {so_ver}                  /* the About/log integer (libdpsmod.so) */
#define DPSMOD_UI_TEXT u"{ui_ver}"    /* the About screen's rebranded string */

#endif /* DPSMOD_VERSION_H */
"""

SCROB_HEADER = HDR + """#ifndef SCROBBLER_VERSION_H
#define SCROBBLER_VERSION_H

#define SCROBBLER_VERSION "{scrob_ver}"

#endif /* SCROBBLER_VERSION_H */
"""


def read_version(moddir):
    vals = {}
    with open(os.path.join(moddir, "VERSION"), "r", encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line or "=" not in line:
                continue
            k, v = line.split("=", 1)
            vals[k.strip()] = v.strip()
    need = ("DPSMOD_SO_VER", "DPSMOD_S92_VER", "SCROBBLED_VER", "DPSMOD_UI_VER")
    miss = [k for k in need if k not in vals]
    if miss:
        raise SystemExit("gen_version: VERSION is missing %s" % ", ".join(miss))
    return vals


def write_if_changed(path, content):
    try:
        with open(path, "r", encoding="utf-8") as f:
            if f.read() == content:
                return False
    except OSError:
        pass
    with open(path, "w", encoding="utf-8") as f:
        f.write(content)
    return True


def emit(moddir, vals):
    so_path = os.path.join(moddir, "libdpsmod", "dpsmod_version.h")
    sc_path = os.path.join(moddir, "scrobbler", "scrobbler_version.h")
    w1 = write_if_changed(so_path, SO_HEADER.format(
        so_ver=vals["DPSMOD_SO_VER"], ui_ver=vals["DPSMOD_UI_VER"]))
    w2 = write_if_changed(sc_path, SCROB_HEADER.format(
        scrob_ver=vals["SCROBBLED_VER"]))
    if "--quiet" not in sys.argv:
        for p, w in ((so_path, w1), (sc_path, w2)):
            print("gen_version: %s %s" % ("wrote" if w else "unchanged", p))


def check(moddir, vals):
    errs = []

    def want_file(rel, content):
        p = os.path.join(moddir, rel)
        try:
            with open(p, "r", encoding="utf-8") as f:
                if f.read() != content:
                    errs.append("%s is stale or hand-edited (regenerate with "
                                 "gen_version.py --emit)" % rel)
        except OSError:
            errs.append("%s is MISSING (regenerate with gen_version.py --emit)" % rel)

    want_file("libdpsmod/dpsmod_version.h", SO_HEADER.format(
        so_ver=vals["DPSMOD_SO_VER"], ui_ver=vals["DPSMOD_UI_VER"]))
    want_file("scrobbler/scrobbler_version.h", SCROB_HEADER.format(
        scrob_ver=vals["SCROBBLED_VER"]))

    trace = os.path.join(moddir, "libdpsmod", "libdpsmod_trace.c")
    with open(trace, "r", encoding="utf-8") as f:
        src = f.read()
    if '#include "dpsmod_version.h"' not in src:
        errs.append("libdpsmod_trace.c does not include dpsmod_version.h "
                    "(the VER constant must come from the truth file)")
    if "\n#define VER " in src:
        errs.append("libdpsmod_trace.c defines its own VER again "
                    "(dpsmod_version.h owns the constant)")

    sc = os.path.join(moddir, "scrobbler", "scrobbled.c")
    with open(sc, "r", encoding="utf-8") as f:
        ssrc = f.read()
    if '#include "scrobbler_version.h"' not in ssrc:
        errs.append("scrobbled.c does not include scrobbler_version.h "
                    "(the version string must come from the truth file)")
    if "scrobbled %s start" % vals["SCROBBLED_VER"] in ssrc:
        errs.append("scrobbled.c hardcodes its version in the start log "
                    "(use the SCROBBLER_VERSION macro)")

    s92 = os.path.join(moddir, "overlay", "etc", "init.d", "S92_00_dpsmod")
    s92_ver = None
    with open(s92, "r", encoding="utf-8") as f:
        for line in f:
            if line.startswith("VER="):
                s92_ver = line[4:].strip()
                break
    if s92_ver != vals["DPSMOD_S92_VER"]:
        errs.append("S92_00_dpsmod's VER=%s disagrees with VERSION's "
                    "DPSMOD_S92_VER=%s" % (s92_ver, vals["DPSMOD_S92_VER"]))

    # the gate checks the RELEASE builders - it previously grepped only
    # build_206r4.sh, so drift in the actual release build path passed
    # the gate.  Every builder that stages the shared overlay must
    # regenerate the headers from the truth (208 round 4: build_208.sh
    # was the ungated release builder - the 208_review §2.6 finding).
    for builder_name in ("build_208.sh", "build_207.sh", "build_206r4.sh"):
        builder = os.path.join(moddir, builder_name)
        if not os.path.exists(builder):
            continue
        with open(builder, "r", encoding="utf-8") as f:
            bsrc = f.read()
        if "gen_version.py" not in bsrc:
            errs.append("%s does not run gen_version.py "
                        "(the build must regenerate the headers from the truth)"
                        % builder_name)

    if errs:
        for e in errs:
            print("gen_version DRIFT: %s" % e, file=sys.stderr)
        return 1
    print("gen_version: all version surfaces agree with VERSION "
          "(so %s, s92 %s, scrobbled %s, ui %s)" % (
              vals["DPSMOD_SO_VER"], vals["DPSMOD_S92_VER"],
              vals["SCROBBLED_VER"], vals["DPSMOD_UI_VER"]))
    return 0


def main():
    argv = [a for a in sys.argv[1:] if not a.startswith("--")]
    flags = [a for a in sys.argv[1:] if a.startswith("--")]
    moddir = os.path.abspath(argv[0]) if argv else os.path.dirname(
        os.path.abspath(__file__))
    vals = read_version(moddir)
    if "--check" in flags:
        sys.exit(check(moddir, vals))
    emit(moddir, vals)
    sys.exit(0)


if __name__ == "__main__":
    main()
