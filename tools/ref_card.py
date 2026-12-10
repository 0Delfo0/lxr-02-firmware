#!/usr/bin/env python3
"""Make the test card's starting state a property of this repository (issue #143).

  python3 tools/ref_card.py status                 what the card would boot into
  python3 tools/ref_card.py reset                  put it back to the reference
  python3 tools/ref_card.py check-dump before.bin  a SysEx pattern dump vs the repo

`status` exits non-zero when the card would not boot into the reference project,
so it works as a gate; `reset` makes it exit zero again.

Why this exists, and why it is not about the project files. A device procedure
assumes the unit starts from the reference project of issue #80, and the firmware
starts from three artefacts, in this order (all four calls checked live with
audit/live.py):

  main.c:874   preset_loadProject(lastUsedProject)  <- /proj.idx picks the slot
  main.c:946   loadTmpFolderFiles()                 <- /tmp/*.snd|.pat|.sng, per slot
  main.c:948   preset_LoadTmpKit()                  <- /tmp/tmp.snd  over the edit buffer
  main.c:950   preset_LoadTmpPat()                  <- /tmp/tmp.pat  over the played pattern

So the project is loaded first and then overwritten. `preset_processTimer()`
(presetManager.c:794-804) writes tmp.pat and tmp.snd `PRESET_SAVE_TIME` = 2000 ms
after any edit, and nothing on the display says so. That is how two parameter
locks made on 2026-12-08 were still in the played pattern on 2026-12-09, through
two power cycles and two firmware flashes: not because anything rewrote the
project - `/proj63` on the card was byte-identical to `test-project/PROJ63` the
whole time - but because /tmp was restored on top of it at every boot.

Hence the rule this tool enforces: **/tmp must be empty.** Any file in it is
layered over the project, and `loadTmpFolderFiles()` tolerates FR_NO_FILE on
every slot (presetManager.c:294-320), so an empty /tmp means the boot state is
exactly one artefact - the project - instead of two that have to agree.

File layouts are from docs/file-formats.md; this tool never guesses one.

SPDX-License-Identifier: GPL-3.0-only
"""

import argparse
import json
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
REF_DIR = os.path.join(ROOT, "test-project", "PROJ63")
PARAMS = os.path.join(ROOT, "docs", "params.json")

REF_SLOT = 63                 # the slot test-project/PROJ63 is written to
CARD_LABEL = "LXR02"
NUM_SLOTS = 64

# docs/file-formats.md, ".pat: pattern"
PAT_FILE_SIZE = 3831          # name[8] + "PatV04"[6] + body[3649] + conditions[168]
PAT_BODY_OFF = 14
PAT_BODY_LEN = 3649
PAT_COND_OFF = 3663
PAT_COND_LEN = 168
# A SysEx PATTERN_CHUNK transfer carries name[8] + the body, and no conditions.
DUMP_SIZE = 8 + PAT_BODY_LEN  # 3657
# tmp.pat: 1 byte pattern number + body + conditions
TMP_PAT_SIZE = 1 + PAT_BODY_LEN + PAT_COND_LEN   # 3818

# docs/file-formats.md, ".snd: kit"
SND_PARAMS_OFF = 8
NUM_SOUND_PARAMS = 247
# tmp.snd: 1 byte kit slot + params + "EngV01"[6], and no name
TMP_SND_SIZE = 1 + NUM_SOUND_PARAMS + 6          # 254

NUM_TRACKS = 7
STEPS_PER_TRACK = 64
TRACK_STRIDE = 512            # 64 steps x 7 bytes, then 64 timing bytes
NO_AUTOMATION = 255

TRACK_NAMES = ["DRUM 1", "DRUM 2", "DRUM 3", "SNARE", "CYMBAL", "HH CLS", "HH OPN"]


# ---- the card --------------------------------------------------------------

def find_card(explicit=None):
    """The mount point of the test card, by label, from /proc/mounts."""
    if explicit:
        return explicit
    link = "/dev/disk/by-label/" + CARD_LABEL
    dev = os.path.realpath(link) if os.path.exists(link) else None
    with open("/proc/mounts") as fh:
        for line in fh:
            f = line.split()
            if len(f) < 3 or f[2] != "vfat":
                continue
            src = f[0].replace("\\040", " ")
            mnt = f[1].replace("\\040", " ")
            if dev and os.path.realpath(src) == dev:
                return mnt
            if os.path.basename(mnt) == CARD_LABEL:
                return mnt
    return None


def card_path(card, *parts):
    """A path inside the card, case-insensitively: FAT short names are upper
    case on this card and lower case in the firmware's own sprintf()s."""
    p = card
    for want in parts:
        if not os.path.isdir(p):
            return os.path.join(p, *parts[parts.index(want):])
        hit = next((e for e in os.listdir(p) if e.lower() == want.lower()), want)
        p = os.path.join(p, hit)
    return p


# ---- readers ---------------------------------------------------------------

def param_names():
    try:
        with open(PARAMS) as fh:
            doc = json.load(fh)
    except (OSError, ValueError):
        return {}
    return {p["id"]: p["symbol"] for p in doc.get("params", []) if "id" in p}


def locks(body):
    """Every step of a 3649-byte pattern body whose automation is set.

    Byte 3 of a step is param1Nr and byte 5 is param2Nr; the sentinel is 255,
    not 0, which is a valid destination (docs/file-formats.md, "Step").
    """
    out = []
    for t in range(NUM_TRACKS):
        for s in range(STEPS_PER_TRACK):
            o = t * TRACK_STRIDE + s * 7
            p1n, p1v, p2n, p2v = body[o + 3], body[o + 4], body[o + 5], body[o + 6]
            if p1n != NO_AUTOMATION or p2n != NO_AUTOMATION:
                out.append((t, s, p1n, p1v, p2n, p2v))
    return out


def describe_step(t, s, p1n, p1v, p2n, p2v):
    return ("track %d (%-6s) step %-2d  p1_dest %3d p1_val %3d  p2_dest %3d p2_val %3d"
            % (t, TRACK_NAMES[t], s, p1n, p1v, p2n, p2v))


def body_offset(off):
    """Which track, step and field a differing body offset belongs to."""
    if off < NUM_TRACKS * TRACK_STRIDE:
        t, rest = divmod(off, TRACK_STRIDE)
        if rest < STEPS_PER_TRACK * 7:
            s, b = divmod(rest, 7)
            field = ["volume", "prob", "note", "param1Nr", "param1Val",
                     "param2Nr", "param2Val"][b]
            return "track %d step %d %s" % (t, s, field)
        return "track %d timing byte %d" % (t, rest - STEPS_PER_TRACK * 7)
    if off < 3640:
        return "main step bits +%d" % (off - 3584)
    if off == 3640:
        return "shuffle"
    if off < 3648:
        return "track length %d" % (off - 3641)
    return "kit number"


def read(path):
    with open(path, "rb") as fh:
        return fh.read()


# ---- the three checks ------------------------------------------------------

def check_proj_idx(card, report):
    path = card_path(card, "proj.idx")
    if not os.path.isfile(path):
        report.fail("no /proj.idx: the boot project load falls back to slot 0 "
                    "(presetManager.c:1285), which is not the reference")
        return
    d = read(path)
    if len(d) < 1:
        report.fail("/proj.idx is empty")
        return
    if d[0] != REF_SLOT:
        report.fail("/proj.idx says slot %d; the reference project is %d, so the "
                    "boot load brings up another project" % (d[0], REF_SLOT))
    else:
        report.ok("/proj.idx = %d, so main.c:874 loads the reference project" % d[0])


def check_project(card, report):
    if not os.path.isdir(REF_DIR):
        report.fail("no reference project in the repository at %s" % REF_DIR)
        return
    dest = card_path(card, "proj%02d" % REF_SLOT)
    if not os.path.isdir(dest):
        report.fail("no /proj%02d on the card" % REF_SLOT)
        return
    want = {e.lower(): os.path.join(REF_DIR, e) for e in os.listdir(REF_DIR)}
    have = {e.lower(): os.path.join(dest, e) for e in os.listdir(dest)}
    missing = sorted(set(want) - set(have))
    extra = sorted(set(have) - set(want))
    differ = sorted(n for n in set(want) & set(have)
                    if read(want[n]) != read(have[n]))
    if missing or extra or differ:
        report.fail("/proj%02d differs from test-project/PROJ63: %d missing, "
                    "%d extra, %d with different bytes"
                    % (REF_SLOT, len(missing), len(extra), len(differ)))
        for n in (missing + extra + differ)[:12]:
            report.detail("  %s" % n)
    else:
        report.ok("/proj%02d is byte-identical to test-project/PROJ63 (%d files)"
                  % (REF_SLOT, len(want)))


def check_tmp(card, report):
    """/tmp must be empty: anything in it is restored over the project."""
    tmp = card_path(card, "tmp")
    if not os.path.isdir(tmp):
        report.ok("no /tmp: the firmware creates it at boot "
                  "(presetManager.c:253-273) and nothing is layered over the project")
        return
    entries = sorted(os.listdir(tmp))
    if not entries:
        report.ok("/tmp is empty, so the boot state is the project alone")
        return
    report.fail("/tmp holds %d file(s); every one of them is loaded over the "
                "project at boot (main.c:946-950)" % len(entries))
    for e in entries:
        report.detail("  %s" % explain_tmp_file(os.path.join(tmp, e)))


def explain_tmp_file(path):
    name = os.path.basename(path).lower()
    d = read(path)
    if name == "tmp.pat" and len(d) >= 1 + PAT_BODY_LEN:
        slot, body = d[0], d[1:1 + PAT_BODY_LEN]
        lines = ["%s (%d B): the autosaved pattern, slot %d, restored over the "
                 "played pattern by main.c:950" % (os.path.basename(path), len(d), slot)]
        ref = reference_pattern(slot)
        if ref is not None:
            diffs = [i for i in range(PAT_BODY_LEN) if body[i] != ref[i]]
            if diffs:
                lines.append("  %d byte(s) differ from %02d-REF.PAT:"
                             % (len(diffs), slot))
                seen = []
                for i in diffs:
                    w = body_offset(i)
                    if w not in seen:
                        seen.append(w)
                lines += ["    %s" % w for w in seen[:12]]
            else:
                lines.append("  its body matches %02d-REF.PAT" % slot)
        for st in locks(body):
            lines.append("  lock: %s" % describe_step(*st))
        return "\n".join(lines)
    if name == "tmp.snd" and len(d) >= 1 + NUM_SOUND_PARAMS:
        slot, params = d[0], d[1:1 + NUM_SOUND_PARAMS]
        lines = ["%s (%d B): the autosaved edit buffer, kit slot %d, restored "
                 "over it by main.c:948" % (os.path.basename(path), len(d), slot)]
        ref = reference_kit(slot)
        if ref is not None:
            names = param_names()
            diffs = [i for i in range(NUM_SOUND_PARAMS) if params[i] != ref[i]]
            if diffs:
                lines.append("  %d parameter(s) differ from %02d-REF.SND:"
                             % (len(diffs), slot))
                for i in diffs[:12]:
                    lines.append("    id %3d %-20s reference %3d, card %3d"
                                 % (i, names.get(i, "?"), ref[i], params[i]))
            else:
                lines.append("  its parameters match %02d-REF.SND" % slot)
        return "\n".join(lines)
    return "%s (%d B)" % (os.path.basename(path), len(d))


def reference_file(slot, ext):
    if not os.path.isdir(REF_DIR) or not 0 <= slot < NUM_SLOTS:
        return None
    want = "%02d-" % slot
    for e in os.listdir(REF_DIR):
        if e.lower().startswith(want) and e.lower().endswith(ext):
            return os.path.join(REF_DIR, e)
    return None


def reference_pattern(slot):
    """The 3649-byte body of the reference pattern in slot `slot`."""
    p = reference_file(slot, ".pat")
    if p is None:
        return None
    d = read(p)
    if len(d) < PAT_BODY_OFF + PAT_BODY_LEN:
        return None
    return d[PAT_BODY_OFF:PAT_BODY_OFF + PAT_BODY_LEN]


def reference_kit(slot):
    """The 247 sound parameters of the reference kit in slot `slot`."""
    p = reference_file(slot, ".snd")
    if p is None:
        return None
    d = read(p)
    if len(d) < SND_PARAMS_OFF + NUM_SOUND_PARAMS:
        return None
    return d[SND_PARAMS_OFF:SND_PARAMS_OFF + NUM_SOUND_PARAMS]


class Report:
    def __init__(self, quiet=False):
        self.failures = 0
        self.quiet = quiet

    def ok(self, msg):
        if not self.quiet:
            print("  ok   %s" % msg)

    def fail(self, msg):
        self.failures += 1
        print("  FAIL %s" % msg)

    def detail(self, msg):
        for line in str(msg).splitlines():
            print("       %s" % line)


# ---- commands --------------------------------------------------------------

def cmd_status(a):
    card = find_card(a.card)
    if not card:
        sys.exit("No card labelled %s is mounted. Pass --card <mount>." % CARD_LABEL)
    print("Test card: %s" % card)
    r = Report(a.quiet)
    check_proj_idx(card, r)
    check_project(card, r)
    check_tmp(card, r)
    if r.failures:
        print("\n%d check(s) failed: this card would not boot into the reference "
              "project.\nRun: python3 tools/ref_card.py reset" % r.failures)
        return 1
    print("\nThis card boots into the reference project of issue #80.")
    return 0


def cmd_reset(a):
    card = find_card(a.card)
    if not card:
        sys.exit("No card labelled %s is mounted. Pass --card <mount>." % CARD_LABEL)
    if not os.path.isdir(REF_DIR):
        sys.exit("No reference project at %s" % REF_DIR)
    print("Resetting the starting state on %s" % card)

    # 1. /tmp - report what is thrown away, because that is the evidence that a
    #    previous session changed the state, and it is the only record of it.
    tmp = card_path(card, "tmp")
    if os.path.isdir(tmp):
        entries = sorted(os.listdir(tmp))
        for e in entries:
            print("  removing %s" % explain_tmp_file(os.path.join(tmp, e)).splitlines()[0])
            for line in explain_tmp_file(os.path.join(tmp, e)).splitlines()[1:]:
                print("  %s" % line)
            p = os.path.join(tmp, e)
            shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
        if not entries:
            print("  /tmp was already empty")
    else:
        os.makedirs(tmp)
        print("  created /tmp (the firmware would do it at boot anyway)")

    # 2. the project itself
    dest = card_path(card, "proj%02d" % REF_SLOT)
    want = {e.lower(): os.path.join(REF_DIR, e) for e in os.listdir(REF_DIR)}
    if not os.path.isdir(dest):
        os.makedirs(dest)
    have = {e.lower(): os.path.join(dest, e) for e in os.listdir(dest)}
    copied = 0
    for n, src in sorted(want.items()):
        target = have.get(n, os.path.join(dest, os.path.basename(src)))
        if n not in have or read(src) != read(target):
            shutil.copyfile(src, target)
            copied += 1
    for n in sorted(set(have) - set(want)):
        print("  removing /proj%02d/%s (not in the repository)"
              % (REF_SLOT, os.path.basename(have[n])))
        os.remove(have[n])
    print("  /proj%02d: %s" % (REF_SLOT, "%d file(s) rewritten" % copied if copied
                               else "already identical to the repository"))

    # 3. the slot the boot load picks
    idx = card_path(card, "proj.idx")
    if not os.path.isfile(idx) or read(idx)[:1] != bytes([REF_SLOT]):
        with open(idx, "wb") as fh:
            fh.write(bytes([REF_SLOT]))
        print("  /proj.idx = %d" % REF_SLOT)
    else:
        print("  /proj.idx already %d" % REF_SLOT)

    os.sync()
    print("")
    return cmd_status(argparse.Namespace(card=card, quiet=False))


def cmd_check_dump(a):
    """Compare a SysEx pattern dump against the checked-in reference.

    The two are not the same bytes and must not be compared as such: a .pat
    file is 3831 bytes with a version tag and the condition block, a
    PATTERN_CHUNK transfer is name[8] + the 3649-byte body
    (docs/file-formats.md, ".pat: pattern"). So the body is what is compared.
    """
    d = read(a.dump)
    if len(d) < DUMP_SIZE:
        sys.exit("%s is %d bytes; a pattern dump is %d (name[8] + body[3649]). "
                 "Produce it with: python3 tools/lxr_test.py pattern <slot> "
                 "--raw-out %s" % (a.dump, len(d), DUMP_SIZE, a.dump))
    name, body = d[:8], d[8:DUMP_SIZE]
    ref_path = reference_file(a.slot, ".pat")
    if ref_path is None:
        sys.exit("No reference pattern for slot %d in %s" % (a.slot, REF_DIR))
    ref_full = read(ref_path)
    ref = ref_full[PAT_BODY_OFF:PAT_BODY_OFF + PAT_BODY_LEN]
    print("Dump      : %s (%d B)" % (a.dump, len(d)))
    print("Reference : %s (%d B, body at +%d)"
          % (os.path.relpath(ref_path, ROOT), len(ref_full), PAT_BODY_OFF))

    r = Report()
    if name != ref_full[:8]:
        r.fail("pattern name %r, reference %r" % (bytes(name), bytes(ref_full[:8])))
    else:
        r.ok("pattern name %r" % bytes(name))

    found = locks(body)
    if found:
        r.fail("%d step(s) carry a parameter lock; the reference has none" % len(found))
        for st in found:
            r.detail(describe_step(*st))
    else:
        r.ok("no step carries a parameter lock")

    diffs = [i for i in range(PAT_BODY_LEN) if body[i] != ref[i]]
    if diffs:
        r.fail("%d body byte(s) differ from the reference" % len(diffs))
        seen = []
        for i in diffs:
            w = body_offset(i)
            if w not in seen:
                seen.append(w)
        for w in seen[:16]:
            r.detail(w)
    else:
        r.ok("the 3649-byte body is identical to the reference")

    if r.failures:
        print("\n%d check(s) failed: this is not the reference pattern, so a "
              "before/after taken on it cannot be attributed." % r.failures)
        return 1
    print("\nThe played pattern is the reference pattern.")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="command", required=True)

    s = sub.add_parser("status", help="what the card would boot into")
    s.add_argument("--card", help="mount point, if the label search fails")
    s.add_argument("--quiet", action="store_true", help="only print failures")
    s.set_defaults(func=cmd_status)

    s = sub.add_parser("reset", help="put the reference starting state back")
    s.add_argument("--card", help="mount point, if the label search fails")
    s.set_defaults(func=cmd_reset)

    s = sub.add_parser("check-dump", help="a SysEx pattern dump against the repository")
    s.add_argument("dump", help="the file lxr_test.py pattern --raw-out wrote")
    s.add_argument("--slot", type=int, default=0, help="pattern slot the dump is of")
    s.set_defaults(func=cmd_check_dump)

    a = ap.parse_args(argv)
    return a.func(a)


if __name__ == "__main__":
    sys.exit(main())
