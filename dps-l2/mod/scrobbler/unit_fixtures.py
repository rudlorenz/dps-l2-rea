#!/usr/bin/env python3
"""Generate media/SQLite fixtures for the scrobbled host unit tests.

usage: unit_fixtures.py <outdir>

The files deliberately exercise the parser edges that the daemon's
best-effort tag/length reader and minisql must survive on the device:
FLAC/Vorbis, Ogg Opus/Vorbis, MP3 ID3v2.2/v2.3/v2.4 + ID3v1 + APEv2,
WAV LIST/INFO + id3, M4A/MP4, DSF, DFF, filename fallback, truncated
and corrupt inputs, plus SQLite databases with UTF-16 encodings,
overflow records, multi-page b-trees, empty tables, journals and
corruption.
"""
import os
import shutil
import sqlite3
import struct
import sys

out = sys.argv[1] if len(sys.argv) > 1 else "."
os.makedirs(out, exist_ok=True)


def write(name, data):
    p = os.path.join(out, name)
    with open(p, "wb") as f:
        f.write(data)
    return p


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


def le32(v):
    return struct.pack("<I", v & 0xFFFFFFFF)


def be64(v):
    return struct.pack(">Q", v & 0xFFFFFFFFFFFFFFFF)


def le64(v):
    return struct.pack("<Q", v & 0xFFFFFFFFFFFFFFFF)


def syncsafe(v):
    return bytes(((v >> 21) & 0x7F, (v >> 14) & 0x7F, (v >> 7) & 0x7F, v & 0x7F))


# ---------------- FLAC ----------------
def flac_streaminfo(rate=44100, total=44100 * 123):
    si = bytearray(34)
    si[10] = (rate >> 12) & 0xFF
    si[11] = (rate >> 4) & 0xFF
    si[12] = ((rate & 0xF) << 4) | 0x0A      # rate low nibble + stereo/16-bit shape
    si[13] = (total >> 32) & 0x0F
    si[14:18] = be32(total & 0xFFFFFFFF)
    return bytes(si)


def flac_block(typ, body, last=False):
    return bytes([typ | (0x80 if last else 0)]) + len(body).to_bytes(3, "big") + body


def vorbis_comment_body(entries, vendor=b"fixture"):
    b = le32(len(vendor)) + vendor + le32(len(entries))
    for e in entries:
        raw = e if isinstance(e, bytes) else e.encode("utf-8")
        b += le32(len(raw)) + raw
    return b


flac_tags = b"fLaC" + flac_block(0, flac_streaminfo()) \
    + flac_block(6, b"cover art to skip\x00" + b"X" * 10000) \
    + flac_block(4, vorbis_comment_body([
        "ARTIST=Flac Artist", "TITLE=Flac Title", "ALBUM=Flac Album",
        "TRACKNUMBER=7", "ALBUMARTIST=Flac AA",
    ]), last=True)
write("tags.flac", flac_tags)
write("tags_tab.flac", b"fLaC" + flac_block(0, flac_streaminfo(), last=False)
      + flac_block(4, vorbis_comment_body(["ARTIST=Tab\tArtist", "TITLE=Line\nTitle"]), last=True))
write("corrupt.flac", b"\x00" * 16)
write("empty.flac", b"")

# ---------------- WAV ----------------
def wav_chunk(cid, body):
    return cid + le32(len(body)) + body + (b"\x00" if len(body) & 1 else b"")


def wav_length():
    fmt = struct.pack("<HHIIHH", 1, 2, 44100, 176400, 4, 16)
    data = le32(176400 * 7)
    body = b"WAVE" + wav_chunk(b"fmt ", fmt) + b"data" + data
    return b"RIFF" + le32(len(body)) + body


write("length.wav", wav_length())


def riff_info(entries):
    info = b"INFO"
    for cid, text in entries:
        info += wav_chunk(cid, text.encode("utf-8") + b"\x00")
    return wav_chunk(b"LIST", info)


wav_tags_body = b"WAVE" + riff_info([
    (b"IART", "Wav Artist"), (b"INAM", "Wav Title"),
    (b"IPRD", "Wav Album"), (b"ITRK", "4"),
])
write("tags.wav", b"RIFF" + le32(len(wav_tags_body)) + wav_tags_body)


# ---------------- DSF / DFF ----------------
def dsf_header(meta=0, rate=2822400, samples=2822400 * 10):
    h = bytearray(80)
    h[0:4] = b"DSD "
    h[4:12] = le64(28)               # DSD chunk size (not read)
    h[12:20] = le64(0)               # total file size
    h[20:28] = le64(meta)            # metadata pointer
    h[28:32] = b"fmt "
    h[32:40] = le64(52)
    h[56:60] = le32(rate)            # parser: h+28+28
    h[64:72] = le64(samples)         # parser: h+28+36
    return bytes(h)


write("length.dsf", dsf_header())

ID3V23_DSF = None


def id3v2(ver, frames):
    payload = b""
    for fid, data in frames:
        size = len(data)
        if ver == 2:
            payload += fid.encode("ascii")[:3] + size.to_bytes(3, "big") + data
        elif ver == 4:
            payload += fid.encode("ascii")[:4] + syncsafe(size) + b"\x00\x00" + data
        else:
            payload += fid.encode("ascii")[:4] + be32(size) + b"\x00\x00" + data
    return b"ID3" + bytes([ver, 0, 0]) + syncsafe(len(payload)) + payload


def enc_text(enc, text):
    if enc == 1:      # UTF-16 with BOM (LE here)
        return bytes([1]) + b"\xff\xfe" + text.encode("utf-16-le")
    if enc == 2:      # UTF-16BE with BOM
        return bytes([2]) + b"\xfe\xff" + text.encode("utf-16-be")
    if enc == 3:
        return bytes([3]) + text.encode("utf-8")
    return bytes([0]) + text.encode("latin-1")


id3_tags = id3v2(3, [
    ("TPE1", enc_text(1, "Björk")),
    ("TIT2", enc_text(3, "Id3 Title")),
    ("TALB", enc_text(0, "Id3 Album")),
    ("TRCK", enc_text(0, "5/10")),
])
write("tags.dsf", dsf_header(meta=80) + id3_tags)
write("tags_id3.wav", b"RIFF" + le32(12 + len(id3_tags)) + b"WAVE"
      + b"id3 " + le32(len(id3_tags)) + id3_tags)

dff_chunk = b"DSD " + be64(3528000)
dff_prop = b"PROP" + be64(4 + 12 + 4 + 12 + 2 + 12) + b"SND " \
    + b"FS  " + be64(4) + be32(2822400) \
    + b"CHNL" + be64(2) + struct.pack(">H", 2) \
    + dff_chunk
write("length.dff", b"FRM8" + be64(16 + len(dff_prop)) + b"DSD " + dff_prop)
write("tags.dff", b"FRM8" + be64(16 + 12 + len(id3_tags)) + b"DSD "
      + b"ID3 " + be64(len(id3_tags)) + id3_tags)

# ---------------- MP3 ----------------
mp3_cbr_hdr = bytes([0xFF, 0xFB, 0x90, 0xC0])         # MPEG1 L3 128k 44.1k mono
write("length_cbr.mp3", mp3_cbr_hdr + b"\x00" * (160000 - len(mp3_cbr_hdr)))
mp3_xing = bytearray(1000)
mp3_xing[0:4] = bytes([0xFF, 0xFB, 0x90, 0x00])       # stereo -> side 32
mp3_xing[36:40] = b"Xing"
mp3_xing[40:44] = be32(1)
mp3_xing[44:48] = be32(100)
write("length_xing.mp3", bytes(mp3_xing))

write("tags_id3v23.mp3", id3_tags)
write("tags_id3v24.mp3", id3v2(4, [
    ("TPE1", enc_text(2, "V24 Artist")),
    ("TIT2", enc_text(3, "V24 Title")),
    ("TALB", enc_text(3, "V24 Album")),
    ("TRCK", enc_text(3, "9")),
]))
write("tags_id3v22.mp3", id3v2(2, [
    ("TP1", enc_text(0, "V22 Artist")),
    ("TT2", enc_text(0, "V22 Title")),
    ("TAL", enc_text(0, "V22 Album")),
    ("TRK", enc_text(0, "2")),
]))
id3v1 = bytearray(128)
id3v1[0:3] = b"TAG"
id3v1[3:3 + 10] = b"V1 Title  "
id3v1[33:33 + 12] = b"V1 Artist   "
id3v1[63:63 + 9] = b"V1 Album "
id3v1[126] = 8
write("tags_id3v1.mp3", b"audio" * 16 + bytes(id3v1))
write("truncated.mp3", b"ID3\x03\x00\x00\x00\x00\x00\x20TPE1\x00\x00\x00\x20")

# ---------------- APEv2 ----------------
def ape_tag(entries):
    items = b""
    for key, val in entries:
        items += le32(len(val)) + le32(0) + key.encode("ascii") + b"\x00" + val
    size = len(items) + 32
    footer = b"APETAGEX" + le32(2000) + le32(size) + le32(len(entries)) + b"\x00" * 12
    assert len(footer) == 32
    return items + footer


write("tags_apev2.wv", b"WV audio prefix" + ape_tag([
    ("Artist", b"Ape Artist"), ("Title", b"Ape Title"), ("Album", b"Ape Album"),
]))

# ---------------- M4A / MP4 ----------------
def box(typ, payload):
    return be32(8 + len(payload)) + typ + payload


def mp4_item(typ, data):
    return box(typ, box(b"data", b"\x00" * 8 + data))


ilst = box(b"ilst", b"".join([
    mp4_item(b"\xa9ART", b"M4a Artist"),
    mp4_item(b"\xa9nam", b"M4a Title"),
    mp4_item(b"\xa9alb", b"M4a Album"),
    mp4_item(b"trkn", b"\x00\x00\x00\x09\x00\x00"),
]))
meta = box(b"meta", b"\x00\x00\x00\x00" + ilst)
write("tags.m4a", box(b"ftyp", b"M4A \x00\x00\x00\x00") + box(b"moov", box(b"udta", meta)))

# ---------------- 207 §7.4: tags hard-edge fixtures --------------------

def id3_frame(ver, fid, fflags, data):
    """a raw frame; fflags: v2.3 = the one flags byte (fh[8]),
    v2.4 = the format-flags byte (fh[9])"""
    if ver == 4:
        return fid.encode("ascii") + syncsafe(len(data)) + b"\x00" + bytes([fflags]) + data
    return fid.encode("ascii") + be32(len(data)) + bytes([fflags]) + b"\x00" + data


def id3_tag(ver, frames, tagflags=0):
    payload = b"".join(frames)
    return b"ID3" + bytes([ver, 0, tagflags]) + syncsafe(len(payload)) + payload

# a v2.4 per-frame unsynchronised TPE1: FF 00 pairs decode to FF
write("tags_unsync24.mp3", id3_tag(4, [
    id3_frame(4, "TPE1", 0x02, b"\x00" + b"V\xFF\x002\xFF\x004 U"),
]))
# a v2.4 TIT2 behind a data-length indicator: the 4-byte length is skipped
write("tags_dli24.mp3", id3_tag(4, [
    id3_frame(4, "TPE1", 0x00, b"\x00Dli Artist"),
    id3_frame(4, "TIT2", 0x01, be32(9) + b"\x00DliTitle"),
]))
# a v2.3 grouped TALB: the 1-byte group id is skipped
write("tags_group23.mp3", id3_tag(3, [
    id3_frame(3, "TPE1", 0x00, b"\x00Group Artist"),
    id3_frame(3, "TALB", 0x20, b"\x01" + b"\x00Grouped Album"),
]))
# a v2.3 WHOLE-TAG unsynchronised TPE1 (sizes count the escaped bytes)
write("tags_unsync23.mp3", id3_tag(3, [
    id3_frame(3, "TPE1", 0x00, b"\x00" + b"V\xFF\x002\xFF\x003 U"),
], tagflags=0x80))
# a lone high surrogate in UTF-16 text: U+FFFD, never CESU-8 garbage
# (python refuses to encode lone surrogates, so the bytes are spelled out:
#  A, D800 (a high surrogate with no low half), B - UTF-16LE: D800 = 00 D8)
write("tags_solo_sur.mp3", id3v2(3, [
    ("TPE1", bytes([1]) + b"\xff\xfe" + b"\x41\x00" + b"\x00\xd8" + b"\x42\x00"),
]))
# an ilst data box whose inner size (dl) is < 16: the pre-§7.4 reader
# underflowed size_t (vn = dl-16 wrapped huge) and with a NUL-free payload
# copied 511 bytes of garbage into the title - the underflow was only
# accidentally memory-safe (the write bound stopped the loop before the
# read ran past the buffer); the guard makes dl < 16 read NOTHING
bad_item = box(b"\xa9nam", be32(12) + b"data" + b"\x41" * 4088)
write("mp4_dlshort.m4a", box(b"ftyp", b"M4A \x00\x00\x00\x00")
      + box(b"moov", box(b"udta", box(b"meta", b"\x00\x00\x00\x00" + box(b"ilst", bad_item)))))
# an Ogg page whose lacing table runs past the (short) file
write("ogg_trunc.opus", b"OggS" + b"\x00" * 22 + bytes([200]) + b"\x00" * 16)

mvhd = bytearray(32)
mvhd[0] = 0
mvhd[12:16] = be32(1000)
mvhd[16:20] = be32(12000)
write("length.m4a", box(b"ftyp", b"M4A \x00\x00\x00\x00")
      + box(b"moov", box(b"mvhd", bytes(mvhd))))

# ---------------- Ogg Opus / Vorbis ----------------


def ogg_page(payload, granule, seq):
    segs = []
    n = len(payload)
    while n >= 255:
        segs.append(255)
        n -= 255
    segs.append(n)
    hdr = b"OggS" + bytes([0, 0]) + le64(granule) + le32(0x1234) + le32(seq) + le32(0) + bytes([len(segs)]) + bytes(segs)
    return hdr + payload


def opus_tags_file():
    preskip = 312
    head = b"OpusHead" + bytes([1, 2]) + struct.pack("<H", preskip) + le32(48000) + struct.pack("<h", 0) + bytes([0])
    tags = b"OpusTags" + vorbis_comment_body(["ARTIST=Opus Artist", "TITLE=Opus Title", "ALBUM=Opus Album"])
    total = preskip + 48000 * 12
    return ogg_page(head, 0, 0) + ogg_page(tags, total, 1)


write("tags.opus", opus_tags_file())


def vorbis_file():
    head = b"\x01vorbis" + le32(0) + bytes([2]) + le32(44100) + b"\x00" * 12
    tags = b"\x03vorbis" + vorbis_comment_body(["ARTIST=Ogg Artist", "TITLE=Ogg Title"])
    total = 44100 * 10
    return ogg_page(head, 0, 0) + ogg_page(tags, total, 1)


write("tags.ogg", vorbis_file())

# ---------------- filename fallback ----------------
write("03 - Some Artist - Some Title.flac", b"not a flac")
write("Plain - Name.mp3", b"")
write("no-separator.flac", b"junk")

# ---------------- SQLite databases ----------------
SCHEMA = """CREATE TABLE HISTORY_TABLE (
  id INTEGER PRIMARY KEY AUTOINCREMENT, path TEXT, name TEXT, album TEXT,
  artist TEXT, genre TEXT, year INT, ck_id INT, has_child_file INT,
  begin_time INT, end_time INT, cue_id INT)"""


def make_db(name, rows, page_size=None, encoding=None, journal=False, tables=1):
    p = os.path.join(out, name)
    if os.path.exists(p):
        os.unlink(p)
    db = sqlite3.connect(p)
    if encoding:
        db.execute("PRAGMA encoding='%s'" % encoding)
    if page_size:
        db.execute("PRAGMA page_size=%d" % page_size)
    db.execute(SCHEMA)
    for i in range(1, tables):
        db.execute("CREATE TABLE extra_%d (x TEXT)" % i)
    for r in rows:
        if isinstance(r, dict):
            cols = ",".join(r)
            qs = ",".join("?" for _ in r)
            db.execute("INSERT INTO HISTORY_TABLE (%s) VALUES (%s)" % (cols, qs), tuple(r.values()))
        else:
            db.execute("INSERT INTO HISTORY_TABLE (path,name,album,artist,genre,year,ck_id,has_child_file,begin_time,end_time,cue_id) "
                       "VALUES (?,?,?,?,?,?,?,?,?,?,?)", r)
    db.commit()
    db.close()
    if journal:
        open(p + "-journal", "wb").close()
    return p


R1 = ("a:\\one.flac", "One", "Alb1", "Art1", "G", 2020, 0, 0, 0, 0, 0)
R2 = ("a:\\two.flac", "Two", "Alb2", "Art2", "G", 2021, 0, 0, 1000, 65000, 0)
make_db("empty.db", [])
make_db("basic.db", [R1, R2])
make_db("utf16le.db", [("a:\\u.flac", "Café", "Alb", "Björk 東京", "G", 2020, 0, 0, 0, 0, 0)], encoding="UTF-16le")
make_db("utf16be.db", [("a:\\u.flac", "Café", "Alb", "Björk 東京", "G", 2020, 0, 0, 0, 0, 0)], encoding="UTF-16be")
long_artist = "A" * 3000 + " end"
make_db("overflow.db", [R1, ("a:\\big.flac", "Big", "BigAlbum", long_artist, "G", 2020, 0, 0, 0, 0, 0)], page_size=1024)
multi = []
for i in range(1, 401):
    multi.append(("a:\\f%04d.flac" % i, "Row %d" % i, "Album %d" % (i % 7),
                  "Artist %d" % (i % 11), "Genre %d" % (i % 5), 2000 + i % 20, 0, 0, 0, 0, 0))
make_db("multipage.db", multi, page_size=512, tables=12)
make_db("journal.db", [R1], journal=True)
make_db("notable.db", [])
p = os.path.join(out, "notable.db")
db = sqlite3.connect(p)
db.execute("DROP TABLE HISTORY_TABLE")
db.execute("CREATE TABLE OTHER (x TEXT)")
db.commit()
db.close()
write("corrupt.db", b"not a sqlite database\n" + b"\x00" * 128)
def set_change_counter(name, v):
    """Force a DB's SQLite change counter (header offset 24) to a fixed value,
    simulating a cp-style replacement (or factory-reset recreation) that lands
    on an identical transaction counter."""
    p = os.path.join(out, name)
    with open(p, "r+b") as f:
        f.seek(24)
        f.write(struct.pack(">I", v))


make_db("nulls.db", [("a:\\n.flac", "Name", None, None, None, 0, 0, 0, 5, 7, 0)])

# 207 §7.2 merge-rule DBs: ABSOLUTE paths (map_path passes them through
# unchanged) onto the real tag-bearing tags.flac / a missing file, so
# newest()'s tag merge is drivable without /mnt/sd_0.  Single-row DBs -
# newest() reads the max-rowid row.
make_db("merge_gap.db", [(os.path.join(out, "tags.flac"), "", "DbAlbum", "DbArtist", "G", 2020, 0, 0, 0, 0, 0)])
make_db("merge_folder.db", [(os.path.join(out, "tags.flac"), "tags.flac", "", "", "G", 2020, 0, 0, 0, 0, 0)])
make_db("merge_nofile.db", [(os.path.join(out, "missing.flac"), "Missing.flac", "", "", "G", 2020, 0, 0, 0, 0, 0)])
make_db("merge_keep.db", [(os.path.join(out, "missing.flac"), "DbTitle", "DbAlbum", "DbArtist", "G", 2020, 0, 0, 0, 0, 0)])

# counter-collision pair: IDENTICAL SQLite change counters, different page
# counts.  ms_newest_row folds the page count into its change-counter cookie,
# so the replacement must be detected rather than read as "unchanged".
make_db("collide_small.db", [R1])
make_db("collide_big.db", multi[:80], page_size=512)
set_change_counter("collide_small.db", 9)
set_change_counter("collide_big.db", 9)

# ---------------- 207 §7.4: malformed-DB guards --------------------
# Each fixture is a valid single-row DB with ONE on-page field patched
# hostile; ms_newest_row must reject every one cleanly (rc -1).  Before
# the §7.4 bounds checks these were heap overreads - the ASan battery
# (host_unit under -fsanitize=address) proves them red/green.

def patch_db(name, off, data):
    """patch raw bytes at a file offset"""
    p = os.path.join(out, name)
    with open(p, "r+b") as f:
        f.seek(off)
        f.write(data)

def page1_ncell(name, v):
    """page 1 is sqlite_master's leaf; its cell count sits at offset 103"""
    patch_db(name, 103, struct.pack(">H", v))

# the sqlite_master cell-count overread: 0xFFFF cells -> the pointer
# array read runs far past the page buffer
shutil.copy(os.path.join(out, "basic.db"), os.path.join(out, "bad_ncell.db"))
page1_ncell("bad_ncell.db", 0xFFFF)

# a cell pointer outside the usable page
shutil.copy(os.path.join(out, "basic.db"), os.path.join(out, "bad_cellptr.db"))
patch_db("bad_cellptr.db", 108, struct.pack(">H", 65530))     # ptr[0] at h+8

# usable < 480: a 512-byte-page DB with a huge reserved-bytes field
# (512 - 255 = 257 < the fileformat2 minimum)
make_db("tiny_page.db", [R1], page_size=512)
shutil.copy(os.path.join(out, "tiny_page.db"), os.path.join(out, "bad_usable.db"))
patch_db("bad_usable.db", 20, struct.pack(">B", 255))

print("fixtures written to", out)
