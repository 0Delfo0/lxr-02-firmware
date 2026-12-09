#!/usr/bin/env python3
"""Tests for tools/ref_card.py. Run: python3 tools/test_ref_card.py

The fixtures are built from the checked-in reference project, so the layout
constants are checked against the real files rather than against a second copy
of the same assumption. The contaminated-card case reproduces the exact bytes
found on the test card on 2026-12-09, which is what issue #143 is about: two
parameter locks in /tmp/tmp.pat, on DRUM 1 step 3 and SNARE step 3.

SPDX-License-Identifier: GPL-3.0-only
"""

import io
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ref_card  # noqa: E402

# The locks the device reported, and tmp.pat held, on 2026-12-09.
RESIDUE = [(0, 3, 9, 108, 9, 61), (3, 3, 15, 125, 15, 125)]


def run(argv):
    """ref_card.main(argv) with its output captured."""
    buf = io.StringIO()
    with redirect_stdout(buf):
        code = ref_card.main(argv)
    return code, buf.getvalue()


def ref_pat_file(slot=0):
    return ref_card.reference_file(slot, ".pat")


def make_dump(slot=0, steps=()):
    """A SysEx pattern dump: name[8] + the 3649-byte body, optionally locked."""
    full = ref_card.read(ref_pat_file(slot))
    body = bytearray(full[ref_card.PAT_BODY_OFF:
                          ref_card.PAT_BODY_OFF + ref_card.PAT_BODY_LEN])
    for t, s, p1n, p1v, p2n, p2v in steps:
        o = t * ref_card.TRACK_STRIDE + s * 7
        body[o + 3], body[o + 4], body[o + 5], body[o + 6] = p1n, p1v, p2n, p2v
    return bytes(full[:8]) + bytes(body)


def make_tmp_pat(slot=0, steps=()):
    """tmp.pat: 1 byte pattern number + body + the condition block."""
    full = ref_card.read(ref_pat_file(slot))
    dump = make_dump(slot, steps)
    return (bytes([slot]) + dump[8:]
            + full[ref_card.PAT_COND_OFF:
                   ref_card.PAT_COND_OFF + ref_card.PAT_COND_LEN])


def make_tmp_snd(slot=0, changes=()):
    """tmp.snd: 1 byte kit slot + 247 parameters + the EngV01 tag."""
    params = bytearray(ref_card.reference_kit(slot))
    for pid, value in changes:
        params[pid] = value
    return bytes([slot]) + bytes(params) + b"EngV01"


class LayoutTest(unittest.TestCase):
    """The constants against the files docs/file-formats.md describes."""

    def test_reference_pattern_file(self):
        d = ref_card.read(ref_pat_file(0))
        self.assertEqual(len(d), ref_card.PAT_FILE_SIZE)
        self.assertEqual(d[8:14], b"PatV04")
        self.assertEqual(ref_card.PAT_COND_OFF,
                         ref_card.PAT_BODY_OFF + ref_card.PAT_BODY_LEN)
        self.assertEqual(ref_card.PAT_FILE_SIZE,
                         ref_card.PAT_COND_OFF + ref_card.PAT_COND_LEN)

    def test_sizes_agree(self):
        self.assertEqual(ref_card.DUMP_SIZE, 3657)
        self.assertEqual(ref_card.TMP_PAT_SIZE, 3818)
        self.assertEqual(ref_card.TMP_SND_SIZE, 254)
        self.assertEqual(len(make_tmp_pat()), ref_card.TMP_PAT_SIZE)
        self.assertEqual(len(make_tmp_snd()), ref_card.TMP_SND_SIZE)

    def test_reference_has_no_locks(self):
        """The precondition every lock test assumes, checked rather than assumed."""
        for slot in (0, 1, 63):
            body = ref_card.reference_pattern(slot)
            self.assertEqual(ref_card.locks(body), [],
                             "slot %d of the reference project carries a lock" % slot)

    def test_body_offset_names_the_real_case(self):
        """Offset 24 is where the 2026-12-09 residue was: DRUM 1 step 3."""
        self.assertEqual(ref_card.body_offset(24), "track 0 step 3 param1Nr")
        self.assertEqual(ref_card.body_offset(27), "track 0 step 3 param2Val")
        self.assertEqual(ref_card.body_offset(1560), "track 3 step 3 param1Nr")
        self.assertEqual(ref_card.body_offset(448), "track 0 timing byte 0")
        self.assertEqual(ref_card.body_offset(3640), "shuffle")
        self.assertEqual(ref_card.body_offset(3641), "track length 0")
        self.assertEqual(ref_card.body_offset(3648), "kit number")

    def test_locks_sentinel_is_255_not_zero(self):
        """Destination 0 is a real destination; only 255 means "no automation".

        An unused slot of the reference reads 255, 0 - the sentinel is the Nr
        byte and the Val byte is left at whatever it held, so a scan that keyed
        on the value would find nothing here and a lock on destination 0 would
        be invisible to one that keyed on a non-zero Nr.
        """
        body = bytearray(ref_card.reference_pattern(0))
        o = 2 * ref_card.TRACK_STRIDE + 5 * 7
        self.assertEqual(list(body[o + 3:o + 7]), [255, 0, 255, 0])
        body[o + 3], body[o + 4] = 0, 0
        self.assertEqual(ref_card.locks(bytes(body)), [(2, 5, 0, 0, 255, 0)])


class CheckDumpTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="ref_card_")
        self.addCleanup(shutil.rmtree, self.dir, True)

    def write(self, data, name="dump.bin"):
        p = os.path.join(self.dir, name)
        with open(p, "wb") as fh:
            fh.write(data)
        return p

    def test_clean_dump_passes(self):
        code, out = run(["check-dump", self.write(make_dump())])
        self.assertEqual(code, 0, out)
        self.assertIn("no step carries a parameter lock", out)
        self.assertIn("identical to the reference", out)

    def test_residue_is_reported_with_the_step(self):
        code, out = run(["check-dump", self.write(make_dump(steps=RESIDUE))])
        self.assertEqual(code, 1)
        self.assertIn("2 step(s) carry a parameter lock", out)
        self.assertIn("track 0 (DRUM 1) step 3", out)
        self.assertIn("p1_dest   9 p1_val 108", out)
        self.assertIn("track 3 (SNARE ) step 3", out)
        self.assertIn("track 0 step 3 param1Nr", out)
        self.assertIn("8 body byte(s) differ", out)

    def test_other_slot(self):
        code, out = run(["check-dump", self.write(make_dump(5)), "--slot", "5"])
        self.assertEqual(code, 0, out)

    def test_short_file_says_how_to_make_one(self):
        """A truncated dump must not compare as a pass on its first 3657 bytes."""
        with self.assertRaises(SystemExit) as e:
            run(["check-dump", self.write(make_dump()[:100])])
        self.assertIn("--raw-out", str(e.exception))

    def test_a_pat_file_is_not_a_dump(self):
        """The formats differ by 174 bytes; feeding the file in must not pass."""
        code, out = run(["check-dump", self.write(ref_card.read(ref_pat_file(0)))])
        self.assertEqual(code, 1)
        self.assertIn("pattern name", out)


class CardTest(unittest.TestCase):
    def setUp(self):
        self.card = tempfile.mkdtemp(prefix="ref_card_")
        self.addCleanup(shutil.rmtree, self.card, True)
        shutil.copytree(ref_card.REF_DIR, os.path.join(self.card, "PROJ63"))
        with open(os.path.join(self.card, "PROJ.IDX"), "wb") as fh:
            fh.write(bytes([63]))
        os.makedirs(os.path.join(self.card, "TMP"))

    def contaminate(self):
        with open(os.path.join(self.card, "TMP", "TMP.PAT"), "wb") as fh:
            fh.write(make_tmp_pat(steps=RESIDUE))
        with open(os.path.join(self.card, "TMP", "TMP.SND"), "wb") as fh:
            fh.write(make_tmp_snd(changes=[(97, 104), (98, 7)]))

    def status(self):
        return run(["status", "--card", self.card])

    def test_clean_card_passes(self):
        code, out = self.status()
        self.assertEqual(code, 0, out)
        self.assertIn("/tmp is empty", out)
        self.assertIn("byte-identical", out)

    def test_contaminated_card_fails_and_says_what_is_in_it(self):
        self.contaminate()
        code, out = self.status()
        self.assertEqual(code, 1)
        self.assertIn("/tmp holds 2 file(s)", out)
        self.assertIn("lock: track 0 (DRUM 1) step 3", out)
        self.assertIn("PAR_NRPN_FINE", out)

    def test_wrong_proj_idx_fails(self):
        with open(os.path.join(self.card, "PROJ.IDX"), "wb") as fh:
            fh.write(bytes([0]))
        code, out = self.status()
        self.assertEqual(code, 1)
        self.assertIn("says slot 0", out)

    def test_missing_proj_idx_fails(self):
        os.remove(os.path.join(self.card, "PROJ.IDX"))
        code, out = self.status()
        self.assertEqual(code, 1)
        self.assertIn("no /proj.idx", out)

    def test_edited_project_file_fails(self):
        p = os.path.join(self.card, "PROJ63", "00-REF.SND")
        d = bytearray(ref_card.read(p))
        d[ref_card.SND_PARAMS_OFF + 8] = 99
        with open(p, "wb") as fh:
            fh.write(bytes(d))
        code, out = self.status()
        self.assertEqual(code, 1)
        self.assertIn("1 with different bytes", out)

    def test_reset_puts_everything_back(self):
        self.contaminate()
        with open(os.path.join(self.card, "PROJ.IDX"), "wb") as fh:
            fh.write(bytes([7]))
        p = os.path.join(self.card, "PROJ63", "00-REF.PAT")
        with open(p, "wb") as fh:
            fh.write(make_tmp_pat(steps=RESIDUE))     # wrong size and content
        with open(os.path.join(self.card, "PROJ63", "STALE.SND"), "wb") as fh:
            fh.write(b"not ours")

        code, out = run(["reset", "--card", self.card])
        self.assertEqual(code, 0, out)
        # the removal is reported, because that print is the only record that a
        # previous session changed the state
        self.assertIn("lock: track 0 (DRUM 1) step 3", out)
        self.assertIn("STALE.SND", out)
        self.assertEqual(os.listdir(os.path.join(self.card, "TMP")), [])
        self.assertEqual(ref_card.read(os.path.join(self.card, "PROJ.IDX")), bytes([63]))
        self.assertEqual(ref_card.read(p), ref_card.read(ref_pat_file(0)))
        self.assertEqual(self.status()[0], 0)

    def test_reset_is_idempotent(self):
        self.assertEqual(run(["reset", "--card", self.card])[0], 0)
        code, out = run(["reset", "--card", self.card])
        self.assertEqual(code, 0, out)
        self.assertIn("already identical", out)
        self.assertIn("/tmp was already empty", out)

    def test_reset_creates_tmp_when_absent(self):
        os.rmdir(os.path.join(self.card, "TMP"))
        code, out = run(["reset", "--card", self.card])
        self.assertEqual(code, 0, out)
        self.assertIn("created /tmp", out)

    def test_lower_case_names_are_found(self):
        """The firmware's own sprintf()s are lower case; FAT shows upper."""
        for a, b in (("PROJ63", "proj63"), ("PROJ.IDX", "proj.idx"), ("TMP", "tmp")):
            os.rename(os.path.join(self.card, a), os.path.join(self.card, b))
        code, out = self.status()
        self.assertEqual(code, 0, out)


if __name__ == "__main__":
    unittest.main()
