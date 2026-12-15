#!/usr/bin/env python3
"""Owners, modes and SELinux labels for a system_ext tree, the way the Android build gives them.

Usage: system_ext_table.py ROOT MOUNT FILE_CONTEXTS
  ROOT           directory that holds the tree as ROOT/MOUNT
  MOUNT          partition name and mount point without the slash (system_ext)
  FILE_CONTEXTS  the platform's file_contexts followed by system_ext's
Prints one line per path: path (relative to ROOT), SELinux type, uid, gid, mode.

Owners and modes: Android's fs_config defaults (system/core/libcutils/fs_config.cpp) for what a
system_ext partition holds: directories 0:0 755, bin directories 0:2000 751, programs under bin
0:2000 755, other files 0:0 644, etc/build.prop 600 and etc/fs_config_* 444. On the stock
Cuttlefish system_ext these are exactly what a device shows.

Labels: the file_contexts lookup of libselinux. Each line is a regular expression of the whole
path, an optional file type (-- regular file, -d directory, -l link), and a context. Among the
lines that match, a line without regular-expression characters (an exact path) wins over the
others; otherwise the last matching line wins. scripts/trusty_hals_build.sh compares the result
with the labels mkuserimg_mke2fs put in the image, so a difference from libselinux stops the build.
"""
import os
import re
import stat
import sys

ROOT, MOUNT, FC = sys.argv[1], sys.argv[2], sys.argv[3]
META = re.compile(r"[.^$?*+|\[({\\]")
TYPES = {"--": stat.S_IFREG, "-d": stat.S_IFDIR, "-l": stat.S_IFLNK}


def load(path):
    specs = []
    for line in open(path):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) == 2:
            regex, ftype, ctx = parts[0], None, parts[1]
        elif len(parts) == 3:
            regex, ftype, ctx = parts[0], TYPES.get(parts[1], 0), parts[2]
        else:
            continue
        exact = not META.search(regex)
        specs.append((re.compile("^(?:" + regex + ")$"), ftype, ctx, exact))
    return specs


def label(specs, path, mode):
    best, best_exact = None, None
    for rx, ftype, ctx, exact in specs:
        if ftype is not None and ftype != stat.S_IFMT(mode):
            continue
        if rx.match(path):
            if exact:
                best_exact = ctx
            else:
                best = ctx
    ctx = best_exact or best
    if ctx is None or ctx == "<<none>>":
        sys.exit("no label for " + path)
    return ctx.split(":")[2]


def owner_mode(rel, is_dir):
    parts = rel.split("/")[1:]          # below the mount point
    in_bin = len(parts) >= 1 and parts[0] == "bin"
    if is_dir:
        return (0, 2000, "751") if in_bin else (0, 0, "755")
    if in_bin:
        return (0, 2000, "755")
    if parts == ["etc", "build.prop"]:
        return (0, 0, "600")
    if parts in (["etc", "fs_config_dirs"], ["etc", "fs_config_files"]):
        return (0, 0, "444")
    return (0, 0, "644")


def main():
    specs = load(FC)
    out = []
    for dirpath, dirnames, filenames in os.walk(os.path.join(ROOT, MOUNT)):
        dirnames.sort()
        for name in [None] + sorted(filenames) + dirnames:
            if name is None:
                full = dirpath
                if full != os.path.join(ROOT, MOUNT):
                    continue                    # directories are listed from their parent
            else:
                full = os.path.join(dirpath, name)
            rel = os.path.relpath(full, ROOT)
            st = os.lstat(full)
            uid, gid, mode = owner_mode(rel, stat.S_ISDIR(st.st_mode))
            out.append((rel, label(specs, "/" + rel, st.st_mode), uid, gid, mode))
    for rel, lab, uid, gid, mode in sorted(set(out)):
        print(rel, lab, uid, gid, mode)


main()
