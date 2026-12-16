#!/usr/bin/env python3
"""
In-place repack of a HiBy-style customupdate.upt (plain ISO9660 image).

Replaces files inside the ISO without rebuilding it: each new file must fit in
the sectors the original occupied.  Directory-record sizes (both-endian) are
updated and the md5= lines in UPDATE.TXT are regenerated for the files that
UPDATE.TXT references.

usage: repack_upt.py <in.upt> <out.upt> NAME=path [NAME=path ...]
   e.g. repack_upt.py customupdate.upt new.upt UIMAGE.BIN=out/UIMAGE.BIN
"""
import sys, struct, hashlib, re

SECTOR = 2048

def dir_records(iso):
    """Yield (record_offset, name, lba, size) for every file in every directory
    reachable from every primary/supplementary volume descriptor."""
    seen = set()
    lba = 16
    while True:
        vd = iso[lba * SECTOR:(lba + 1) * SECTOR]
        if vd[1:6] != b'CD001' or vd[0] == 255:
            break
        if vd[0] in (1, 2):
            root = vd[156:156 + 34]
            stack = [(struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0])]
            while stack:
                dl, ds = stack.pop()
                if dl in seen: continue
                seen.add(dl)
                p, end = dl * SECTOR, dl * SECTOR + ds
                while p < end:
                    ln = iso[p]
                    if ln == 0:
                        p = (p // SECTOR + 1) * SECTOR
                        continue
                    flen = iso[p + 32]
                    raw = iso[p + 33:p + 33 + flen]
                    elba = struct.unpack_from('<I', iso, p + 2)[0]
                    esz = struct.unpack_from('<I', iso, p + 10)[0]
                    flags = iso[p + 25]
                    if raw not in (b'\0', b'\1'):
                        name = (raw.decode('utf-16-be') if vd[0] == 2 else raw.decode('latin1')).split(';')[0]
                        if flags & 2:
                            stack.append((elba, esz))
                        else:
                            yield p, name.upper(), elba, esz
                    p += ln
        lba += 1

def main():
    src, dst, *reps = sys.argv[1:]
    iso = bytearray(open(src, 'rb').read())
    repl = {}
    for r in reps:
        n, path = r.split('=', 1)
        repl[n.upper()] = open(path, 'rb').read()

    recs = list(dir_records(iso))
    files = {}
    for off, name, lba, size in recs:
        files.setdefault(name, []).append((off, lba, size))

    def put(name, data):
        entries = files[name]
        lba, size = entries[0][1], entries[0][2]
        cap = (size + SECTOR - 1) // SECTOR * SECTOR
        # the next extent decides real room; be conservative: original sectors
        if len(data) > cap:
            sys.exit(f'{name}: new size {len(data)} exceeds original allocation {cap}')
        iso[lba * SECTOR:lba * SECTOR + cap] = data + b'\0' * (cap - len(data))
        for off, _, _ in entries:
            struct.pack_into('<I', iso, off + 10, len(data))
            struct.pack_into('>I', iso, off + 14, len(data))
        print(f'{name}: {size} -> {len(data)} bytes @ LBA {lba}')

    for n, data in repl.items():
        if n not in files:
            sys.exit(f'{n} not found in ISO; have {sorted(files)}')
        put(n, data)

    # regenerate md5 lines in UPDATE.TXT
    off, lba, size = files['UPDATE.TXT'][0]
    txt = iso[lba * SECTOR:lba * SECTOR + size].decode('latin1')
    def fix(block):
        m = re.search(r'file_path=\S*?/([^/\s]+)', block)
        if not m: return block
        fname = m.group(1).upper()
        foff, flba, fsize = files[fname][0]
        fsize = struct.unpack_from('<I', iso, foff + 10)[0]
        md5 = hashlib.md5(iso[flba * SECTOR:flba * SECTOR + fsize]).hexdigest()
        return re.sub(r'md5=[0-9a-fA-F]{32}', 'md5=' + md5, block)
    new_txt = re.sub(r'\w+=\{.*?\}', lambda m: fix(m.group(0)), txt, flags=re.S)
    assert len(new_txt) == len(txt)
    iso[lba * SECTOR:lba * SECTOR + size] = new_txt.encode('latin1')
    print(new_txt)
    open(dst, 'wb').write(iso)

if __name__ == '__main__':
    main()
