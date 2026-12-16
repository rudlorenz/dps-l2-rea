/* minisql - tiny read-only SQLite3 file reader: newest row (max rowid) of one rowid table. */
#pragma once
#include <stdint.h>

#define MS_MAXCOL 24

struct ms_row {
    int64_t rowid;
    int ncol;
    int64_t ival[MS_MAXCOL];
    char *text[MS_MAXCOL];          /* UTF-8, NUL-terminated, NULL if not text */
};

/* returns 1 = row read, 0 = file unchanged since *change_counter (no read), -1 = error/busy */
int ms_newest_row(const char *dbfile, const char *table, uint32_t *change_counter, struct ms_row *out);
void ms_free_row(struct ms_row *r);
