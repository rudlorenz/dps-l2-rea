/* tags.h - minimal streaming tag reader for scrobbled (no cover art loaded into RAM) */
#ifndef TAGS_H
#define TAGS_H

#define TAG_LEN 512

struct tags {
    char artist[TAG_LEN], title[TAG_LEN], album[TAG_LEN], albumartist[TAG_LEN];
    int track;          /* 0 = unknown */
    int length;         /* seconds, -1 = unknown (only set by formats whose length is read here: Ogg) */
    const char *source; /* "FLAC", "Vorbis comment", "ID3v2.3", "APEv2", "file name", ... */
};

/* player path ("a:\dir\file.flac") -> Linux path ("/mnt/sd_0/dir/file.flac") */
void map_path(const char *in, char *out, size_t outsz);

/* read tags from file; fills what it finds, returns 1 if artist and title were found
 * (from tags, or from an "Artist - Title" file name), else 0 */
int read_tags(const char *path, struct tags *t);

/* Ogg Opus / Vorbis length in seconds, -1 = unknown */
int len_ogg(const char *path);

#endif
