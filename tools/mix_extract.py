"""Extract text files from Westwood TD MIX archives.

Replicates XCC Mixer's approach:
  * MIX header is WORD count + DWORD datasize, then count * (DWORD hash,
    DWORD offset, DWORD size). Offsets are absolute file positions.
  * Filenames are not stored; the Westwood proprietary CRC of the UPPERCASE
    name is matched against `global mix database.dat` (name\0desc\0 pairs).
  * Westwood CRC: process 4-byte little-endian groups; CRC = rotl(CRC,1) + group.

Usage:
  python mix_extract.py list  <mixfile> [pattern]
  python mix_extract.py get   <mixfile> <member-name> [out-path]
  python mix_extract.py scan  <mixdir>
  python mix_extract.py all-text <mixdir> [outdir]
"""
import os
import re
import struct
import sys

MASK = 0xFFFFFFFF
DB_PATH = os.path.join(os.path.dirname(__file__), "xcc", "XCC_Utilities", "global mix database.dat")


def lrotl(v, s):
    return ((v << s) | (v >> (32 - s))) & MASK


def westwood_crc(data):
    crc = 0
    idx = 0
    staging = 0
    for b in data:
        staging |= b << (8 * idx)
        idx += 1
        if idx == 4:
            crc = (lrotl(crc, 1) + staging) & MASK
            staging = 0
            idx = 0
    if idx:
        crc = (lrotl(crc, 1) + staging) & MASK
    return crc


def load_db(path=DB_PATH):
    d = open(path, "rb").read()
    n = struct.unpack_from("<I", d, 0)[0]
    p = 4
    db = {}
    for _ in range(n):
        e = d.find(b"\x00", p)
        name = d[p:e].decode("latin1")
        p = e + 1
        e = d.find(b"\x00", p)
        desc = d[p:e].decode("latin1")
        p = e + 1
        db[name] = desc
    h2n = {}
    for name in db:
        h = westwood_crc(name.upper().encode("latin1"))
        h2n.setdefault(h, name)
    return db, h2n


class Mix:
    def __init__(self, path, h2n):
        self.path = path
        self.h2n = h2n
        # Only the header and directory are needed to enumerate members.
        # Large archives (MOVIES.MIX is ~773 MB) must not be read whole.
        self._f = open(path, "rb")
        head = self._f.read(6)
        if len(head) < 6:
            raise ValueError("short MIX header")
        self.count = struct.unpack_from("<H", head, 0)[0]
        self.datasize = struct.unpack_from("<I", head, 2)[0]
        directory = self._f.read(self.count * 12)
        if len(directory) < self.count * 12:
            raise ValueError("short MIX directory")
        # MIX member offsets are relative to the first byte after the directory,
        # not absolute file positions. Remember that base for every read.
        self.data_start = self._f.tell()
        self.entries = []
        for i in range(self.count):
            h, off, sz = struct.unpack_from("<III", directory, i * 12)
            self.entries.append((h, off, sz, h2n.get(h)))

    def close(self):
        self._f.close()

    def members(self):
        return [(name, off, sz) for h, off, sz, name in self.entries]

    def read(self, name):
        for h, off, sz, n in self.entries:
            if n and n.lower() == name.lower():
                self._f.seek(self.data_start + off)
                return self._f.read(sz)
        raise KeyError(name)


TEXT_EXT = (".ini", ".txt", ".eng", ".str", ".bin")
RA_PAT = re.compile(
    r"red[ _-]?alert|allied|soviet|chrono|tesla|apocalypse|prism|tanya|yuri|kirov|"
    r"iron[ _-]?curtain|psi-?corps|sub[ _-]?pen|shock[ _-]?trooper",
    re.I,
)
WHITE_PAT = re.compile(r"has allied with|allied with|useful allies|useful ally", re.I)
MAX_SCAN = 2 * 1024 * 1024


def real_ra_match(text):
    """Return the first RA pattern hit that is not generic TD 'allied with' text."""
    for mo in RA_PAT.finditer(text):
        ctx = text[max(0, mo.start() - 30):min(len(text), mo.end() + 30)]
        if WHITE_PAT.search(ctx):
            continue
        return mo
    return None


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return
    cmd = sys.argv[1]
    db, h2n = load_db()
    if cmd == "list":
        m = Mix(sys.argv[2], h2n)
        pat = sys.argv[3] if len(sys.argv) > 3 else None
        for name, off, sz in m.members():
            if name is None:
                continue
            if pat and not re.search(pat, name, re.I):
                continue
            print("%-28s %9d  %-36s" % (name, sz, db.get(name, "")))
    elif cmd == "get":
        m = Mix(sys.argv[2], h2n)
        name = sys.argv[3]
        data = m.read(name)
        out = sys.argv[4] if len(sys.argv) > 4 else os.path.basename(name)
        open(out, "wb").write(data)
        print("wrote %s (%d bytes)" % (out, len(data)))
    elif cmd == "scan":
        # Scan every MIX in a directory for RA file names and RA text content.
        mixdir = sys.argv[2]
        total = resolved = unresolved = 0
        hits = []
        unresolved_entries = []
        for fn in sorted(os.listdir(mixdir)):
            if not fn.lower().endswith(".mix"):
                continue
            path = os.path.join(mixdir, fn)
            try:
                m = Mix(path, h2n)
            except Exception as e:
                print("SKIP %s: %s" % (fn, e))
                continue
            for h, off, sz, name in m.entries:
                total += 1
                if name:
                    resolved += 1
                    if RA_PAT.search(name):
                        hits.append((fn, name, sz, "filename"))
                else:
                    unresolved += 1
                    unresolved_entries.append((fn, h, sz))

                # Check text members (including unresolved hashes that look
                # like text) without reading large binary assets.
                labelled_text = name and name.lower().endswith(TEXT_EXT)
                if sz <= MAX_SCAN and (labelled_text or not name):
                    m._f.seek(m.data_start + off)
                    data = m._f.read(sz)
                    sample = data[:4096]
                    printable = sum(32 <= b < 127 or b in (9, 10, 13) for b in sample)
                    looks_text = labelled_text or (sample and printable / len(sample) > 0.85)
                    if looks_text:
                        text = data.decode("latin1", "ignore")
                        mo = real_ra_match(text)
                        if mo:
                            s = max(0, mo.start() - 60)
                            e = min(len(text), mo.end() + 60)
                            snippet = text[s:e].replace("\r", " ").replace("\n", " ")
                            label = name or "hash:%08X" % h
                            hits.append((fn, label, sz, "content:" + snippet))
            m.close()

        print("MIX files scanned : %d" % sum(1 for f in os.listdir(mixdir) if f.lower().endswith(".mix")))
        print("Entries           : %d" % total)
        print("Resolved names    : %d" % resolved)
        print("Unresolved hashes : %d" % unresolved)
        for fn, h, sz in unresolved_entries:
            print("  unresolved %-18s %08X %9d" % (fn, h, sz))
        print("RA hits           : %d" % len(hits))
        for fn, name, sz, why in hits:
            print("%-18s %-28s %9d  %s" % (fn, name, sz, why))

    elif cmd == "all-text":
        mixdir = sys.argv[2]
        outdir = sys.argv[3] if len(sys.argv) > 3 else "extracted"
        os.makedirs(outdir, exist_ok=True)
        for fn in sorted(os.listdir(mixdir)):
            if not fn.lower().endswith(".mix"):
                continue
            path = os.path.join(mixdir, fn)
            try:
                m = Mix(path, h2n)
            except Exception as e:
                print("SKIP %s: %s" % (fn, e))
                continue
            for name, off, sz in m.members():
                if not name or not name.lower().endswith(TEXT_EXT):
                    continue
                try:
                    data = m.read(name)
                except Exception:
                    continue
                dest = os.path.join(outdir, fn[:-4] + "__" + name.replace("/", "_"))
                open(dest, "wb").write(data)
                print("%-20s %-28s %8d" % (fn, name, len(data)))
    else:
        print(__doc__)


if __name__ == "__main__":
    main()
