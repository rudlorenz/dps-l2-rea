/* audio_state.c — build 207, Phase 1 / WS1 step 1 (specs/audio_state_spec.md
 * §1/§3).  Pure state layer: load/save/migrate/resolve; no hardware, no
 * shell, no UI.  Included from libdpsmod_trace.c's translation unit
 * (AS_LOG is the mod's L() there) and compiled standalone for the host
 * unit battery (tests/audio_state_test.c).
 *
 * Process budget note (spec §6): every file operation here is a direct
 * syscall-level stdio call - zero spawned processes, by construction.
 */
#ifndef DPSMOD_STATE_DIR
/* the device state dir; overridden by the harness build (-DMODDIR)
 * exactly like libdpsmod_trace.c's own guard.  The file itself lives in
 * the state/ subdir (spec §1: /data/.dpsmod/state/audio.conf). */
#define DPSMOD_STATE_DIR "/data/.dpsmod"
#endif

#ifndef AS_LOG
/* standalone/host default: stderr (the mod overrides with its L()) */
#define AS_LOG(...) do { fprintf(stderr, "[audio_state] " __VA_ARGS__); \
                         fputc('\n', stderr); } while (0)
#define AS_LOG_NEEDS_STDIO 1
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>
#include "audio_state.h"

#define STATE_SUBDIR  "state"
#define STATE_BASENAME "audio.conf"
#define LEGACY_SUBDIR "state/legacy"
#define CORRUPT_SUFFIX ".corrupt"

/* ---------------- helpers ---------------- */

static const struct audio_config AUDIO_DEFAULTS = {
    .df_shape = 0,     /* the stock player's data33 default (Fast Min-Phase
                         * in the mod's compensated order; the stock cycler
                         * runs data33 {0,1}) */
    .fir = 0,          /* Standard */
    .iir = 1,          /* the stock V1.3 bandwidth (50 kHz), NOT 47.44 */
    .dpll = 15,        /* the displayed stock default (reg 12 = 0xFA) */
    .jit = 0, .dither = 0, .thd = 0,   /* reg13 0xC0: all three off */
};

struct audio_config audio_defaults(void) { return AUDIO_DEFAULTS; }

int audio_state_dir(char *out, size_t n)
{
    return snprintf(out, n, "%s/" STATE_SUBDIR, DPSMOD_STATE_DIR) >= (int)n ? -1 : 0;
}

int audio_state_path(char *out, size_t n)
{
    return snprintf(out, n, "%s/" STATE_SUBDIR "/" STATE_BASENAME,
                    DPSMOD_STATE_DIR) >= (int)n ? -1 : 0;
}

/* mkdir -p for the fixed two-level state path (MODDIR, MODDIR/state) */
static int as_ensure_dirs(void)
{
    char dir[384];
    if (snprintf(dir, sizeof dir, "%s", DPSMOD_STATE_DIR) >= (int)sizeof dir) return -1;
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;
    if (snprintf(dir, sizeof dir, "%s/" STATE_SUBDIR, DPSMOD_STATE_DIR) >= (int)sizeof dir) return -1;
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

/* the shared atomic-write utility (extracted early so the
 * surviving legacy state writers adopt it too).  temp in the SAME
 * directory, fsync, rename, directory fsync.  The live file is never
 * truncated; a crash leaves at worst the old file + a stray .tmp. */
int dpsmod_atomic_write(const char *path, const char *data, size_t len)
{
    char tmp[512];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { AS_LOG("atomic_write: open %s failed (%s)", tmp, strerror(errno)); return -1; }
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd); unlink(tmp);
            AS_LOG("atomic_write: write %s failed (%s)", tmp, strerror(errno));
            return -1;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0 && errno != EINVAL /* some fs: dir-only support */) { /* best effort */ }
    if (close(fd) != 0) { unlink(tmp); AS_LOG("atomic_write: close failed (%s)", strerror(errno)); return -1; }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        AS_LOG("atomic_write: rename %s -> %s failed (%s)", tmp, path, strerror(errno));
        return -1;
    }
    /* directory fsync (best available no-op-safe sequence, spec §1) */
    char dir[512];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = 0;
        int dfd = open(dir, O_RDONLY);   /* a directory fd: plain O_RDONLY
                                          * (no O_DIRECTORY - avoids the
                                          * feature-test-macro ordering trap
                                          * when this TU is included into
                                          * libdpsmod_trace.c) */
        if (dfd >= 0) { (void)fsync(dfd); close(dfd); }
    }
    return 0;
}

/* ---------------- load ---------------- */

/* per-field import: EXACTLY the shipped readers' absent/out-of-range
 * rules (see the header table).  Writes through *dst, warns on reset. */
static void as_field_int(int *dst, int v, int lo, int hi, int dflt, const char *name)
{
    if (v < lo || v > hi) {
        AS_LOG("state: field %s=%d out of range, reset to %d", name, v, dflt);
        *dst = dflt;
    } else {
        *dst = v;
    }
}

static int as_parse_line(const char *s, char *key, size_t kn, char *val, size_t vn)
{
    /* "key=value" with optional trailing comment; returns 1 on parse */
    while (*s == ' ' || *s == '\t') s++;
    if (!*s || *s == '#') return 0;
    size_t k = 0;
    while (*s && *s != '=' && *s != '\n' && k < kn - 1) key[k++] = *s++;
    key[k] = 0;
    if (*s != '=') return 0;
    s++;
    while (*s == ' ' || *s == '\t') s++;
    size_t v = 0;
    while (*s && *s != '\n' && *s != '#' && v < vn - 1) val[v++] = *s++;
    /* trim trailing whitespace of the value */
    while (v && (val[v-1] == ' ' || val[v-1] == '\t')) v--;
    val[v] = 0;
    return 1;
}

/* process-lifetime latch: a newer-schema file must never be overwritten
 * (spec §1).  Set by load; save() refuses while set.  The DPSMOD_TEST
 * reset exists because the unit battery runs MANY scenarios in one
 * process - the shipped .so keeps the strict process-lifetime rule. */
static int as_newer_schema_seen;

#ifdef DPSMOD_TEST
void audio_state_test_reset(void) { as_newer_schema_seen = 0; }
#endif

int audio_state_load(struct audio_state_file *st)
{
    st->schema = AUDIO_SCHEMA;
    st->generation = 0;
    st->cfg = audio_defaults();

    char path[384];
    if (audio_state_path(path, sizeof path)) return -1;
    FILE *f = fopen(path, "r");
    if (!f) {
        if (errno == ENOENT) return 0;          /* absent: defaults, no log */
        AS_LOG("state: open %s failed (%s)", path, strerror(errno));
        return 0;                               /* unreadable: defaults + logged */
    }

    char line[256], key[64], val[128];
    int schema_seen = 0, schema_val = -1;
    struct audio_config cfg = st->cfg;          /* start from defaults */
    long gen = 0;

    while (fgets(line, sizeof line, f)) {
        if (!as_parse_line(line, key, sizeof key, val, sizeof val)) continue;
        if (!strcmp(key, "schema")) {
            schema_val = atoi(val);
            schema_seen = 1;
        } else if (!strcmp(key, "generation")) {
            gen = strtol(val, 0, 10);
        } else if (!strcmp(key, "df_shape")) {
            as_field_int(&cfg.df_shape, atoi(val), 0, 7, AUDIO_DEFAULTS.df_shape, "df_shape");
        } else if (!strcmp(key, "fir")) {
            as_field_int(&cfg.fir, atoi(val), 0, 6, AUDIO_DEFAULTS.fir, "fir");
        } else if (!strcmp(key, "iir")) {
            as_field_int(&cfg.iir, atoi(val), 0, 3, AUDIO_DEFAULTS.iir, "iir");
        } else if (!strcmp(key, "dpll")) {
            as_field_int(&cfg.dpll, atoi(val), 0, 15, AUDIO_DEFAULTS.dpll, "dpll");
        } else if (!strcmp(key, "jit")) {
            as_field_int(&cfg.jit, atoi(val) != 0, 0, 1, 0, "jit");
        } else if (!strcmp(key, "dither")) {
            as_field_int(&cfg.dither, atoi(val) != 0, 0, 1, 0, "dither");
        } else if (!strcmp(key, "thd")) {
            as_field_int(&cfg.thd, atoi(val) != 0, 0, 1, 0, "thd");
        }
        /* unknown keys: ignored (forward compatibility lives in schema) */
    }
    fclose(f);

    if (!schema_seen || schema_val < 1) {
        /* corrupt: back it up ONCE, rewrite from defaults, log one warning */
        AS_LOG("state: %s has no valid schema line - corrupt; backed up, defaults loaded", path);
        char bak[384 + 32];
        if (snprintf(bak, sizeof bak, "%s" CORRUPT_SUFFIX, path) < (int)sizeof bak)
            (void)rename(path, bak);
        return 0;                               /* defaults, generation 0 */
    }
    if (schema_val > AUDIO_SCHEMA) {
        AS_LOG("state: %s schema %d is newer than this reader (%d) - using "
               "in-memory defaults and NEVER overwriting the file",
               path, schema_val, AUDIO_SCHEMA);
        as_newer_schema_seen = 1;
        return 0;
    }

    st->schema = (uint32_t)schema_val;
    st->generation = (gen < 0) ? 0 : (uint32_t)gen;
    st->cfg = cfg;
    return 0;
}

/* ---------------- save ---------------- */

static size_t as_serialize(const struct audio_state_file *st, char *out, size_t n)
{
    /* the fixed format of spec §1 (parse-stable, diff-friendly) */
    return (size_t)snprintf(out, n,
        "schema=%u\n"
        "generation=%u\n"
        "df_shape=%d\n"
        "fir=%d\n"
        "iir=%d\n"
        "dpll=%d\n"
        "jit=%d\n"
        "dither=%d\n"
        "thd=%d\n",
        st->schema, st->generation, st->cfg.df_shape, st->cfg.fir,
        st->cfg.iir, st->cfg.dpll, st->cfg.jit, st->cfg.dither, st->cfg.thd);
}

int audio_state_save(struct audio_state_file *st)
{
    if (as_newer_schema_seen) {
        AS_LOG("state: refusing to save over a newer-schema file (spec §1)");
        return -1;
    }
    if (as_ensure_dirs() != 0) {
        AS_LOG("state: cannot create the state dir (%s)", strerror(errno));
        return -1;
    }
    st->schema = AUDIO_SCHEMA;
    st->generation++;                          /* bumped on every committed write */
    char buf[256], path[384];
    size_t len = as_serialize(st, buf, sizeof buf);
    if (audio_state_path(path, sizeof path)) return -1;
    if (dpsmod_atomic_write(path, buf, len) != 0) {
        st->generation--;                      /* not committed: roll the counter back */
        return -1;
    }
    return 0;
}

/* ---------------- legacy migration ---------------- */

/* the shipped per-field legacy readers, imported ONCE (spec §1).  The
 * paths are DPSMOD_STATE_DIR-relative literals so this TU stays free of
 * the mod's macro soup until the wiring step adopts it. */
static int as_read_int_file(const char *rel, int dflt, int lo, int hi,
                            int (*fix)(int))
{
    char path[384];
    if (snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel) >= (int)sizeof path) return dflt;
    FILE *f = fopen(path, "r");
    if (!f) return dflt;                       /* absent: the default */
    int v = dflt;
    if (fscanf(f, "%d", &v) != 1) v = dflt;
    fclose(f);
    if (v < lo || v > hi) v = fix ? fix(v) : dflt;
    return v;
}

static int as_fix_dpll(int v)  { (void)v; return 15; }
static int as_fix_iir(int v)   { (void)v; return 1; }
static int as_fix_fir(int v)   { (void)v; return 0; }

/* flag_state's rule: ANY nonzero value means 1 (an out-of-range flag
 * file still means "on" - the shipped reader tests v == 0 only) */
static int as_read_flag_file(const char *rel)
{
    char path[384];
    if (snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel) >= (int)sizeof path) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int v = 0;
    if (fscanf(f, "%d", &v) != 1) v = 0;
    fclose(f);
    return v == 0 ? 0 : 1;
}

/* ONE-TIME migration + the DOWNGRADE-CYCLE re-import (spec §1 + §12;
 * owner decision §15.4, 2026-12-20: ONE-WAY ARCHIVE - the legacy files
 * are never written back, a downgrade lands on the documented defaults
 * and the user reapplies; the old firmwares' absent-file paths ARE
 * their documented defaults, verified per-reader, and the fresh-boot
 * contract scenario is that state's regression test).
 *
 * The cycle the re-import covers: 207 (migrate + archive) -> DOWNGRADE
 * (the old firmware recreates legacy files on re-picks) -> 207 again.
 * audio.conf already exists, so the one-time trigger would skip - and
 * the fresh picks would be silently LOST.  Rule: a legacy file NEWER
 * than our last commit re-imports ITS FIELD ONLY (absent/older files
 * keep the conf's values - never a full overwrite); the generation
 * counter CONTINUES (monotonic).  Old-firmware boots never touch the
 * legacy files (written only on user picks), so boot-time false
 * "newer" cannot happen. */
static const char *const as_legacy_names[] = { "firchar", "iir", "dpll", "jit", "dith", "thd" };

/* must this legacy field be (re)imported?  absent -> never; on a
 * re-import only files newer than the last commit. */
static int as_take_field(const char *rel, int have_conf, long conf_mt,
                         struct stat *lsb)
{
    char path[384];
    if (snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel) >= (int)sizeof path) return 0;
    if (stat(path, lsb) != 0) return 0;                 /* absent */
    if (have_conf && (long)lsb->st_mtime <= conf_mt) return 0;   /* older: conf wins */
    return 1;
}

/* the shared import view: load audio.conf when present (else the
 * defaults), then overlay the legacy files' exact per-field reader
 * rules + the recency re-import.  IN MEMORY ONLY - the save/verify/
 * archive tail lives in audio_state_migrate_legacy.  *any reports
 * whether a field was (re)imported (the migration's write gate);
 * *have_conf reports whether audio.conf existed. */
static int as_import_view(struct audio_state_file *st, int data33, int have_data33,
                          int *any, int *have_conf_out)
{
    char path[384];
    if (audio_state_path(path, sizeof path)) return -1;

    struct stat csb;
    int have_conf = (stat(path, &csb) == 0);
    long conf_mt = have_conf ? (long)csb.st_mtime : 0;

    if (have_conf) {
        if (audio_state_load(st) != 0) return -1;        /* the conf values + generation */
    } else {
        st->schema = AUDIO_SCHEMA;
        st->generation = 0;
        st->cfg = audio_defaults();                      /* absent legacy fields default */
    }

    /* the (re)import: only the taken fields move; everything else keeps
     * the loaded conf (fresh: the defaults).  The exact shipped reader
     * rules apply per field. */
    struct audio_config cfg = st->cfg;
    struct stat lsb;
    int took = 0;
    if (as_take_field("firchar", have_conf, conf_mt, &lsb)) {
        cfg.fir = as_read_int_file("firchar", 0, 0, 6, as_fix_fir); took = 1;
    }
    if (as_take_field("iir", have_conf, conf_mt, &lsb)) {
        cfg.iir = as_read_int_file("iir", 1, 0, 3, as_fix_iir); took = 1;
    }
    if (as_take_field("dpll", have_conf, conf_mt, &lsb)) {
        cfg.dpll = as_read_int_file("dpll", 15, 0, 15, as_fix_dpll); took = 1;
    }
    if (as_take_field("jit", have_conf, conf_mt, &lsb)) {
        cfg.jit = as_read_flag_file("jit"); took = 1;
    }
    if (as_take_field("dith", have_conf, conf_mt, &lsb)) {
        cfg.dither = as_read_flag_file("dith"); took = 1;
    }
    if (as_take_field("thd", have_conf, conf_mt, &lsb)) {
        cfg.thd = as_read_flag_file("thd"); took = 1;
    }
    /* data33 is the OWNER of the DF selection (§1): a readable sysdata
     * always wins - in-range only (out-of-range/absent keeps the
     * current value; the boot path treats an unknown saved filter as
     * "skip the cset") */
    if (have_data33 > 0 && data33 >= 0 && data33 <= 7) cfg.df_shape = data33;

    st->cfg = cfg;
    if (any) *any = took;
    if (have_conf_out) *have_conf_out = have_conf;
    return 0;
}

int audio_state_import_legacy_view(struct audio_state_file *st, int data33, int have_data33)
{
    /* 207 Phase 1 (the boot conversion): the TRANSITIONAL boot view.
     * The §15.4 ordering forbids the one-way archive while unconverted
     * readers still read the legacy files (Phase 7 retires them
     * first), so the boot imports the view IN MEMORY - nothing saved,
     * nothing archived.  The first reconciler commit persists
     * audio.conf; the transitional mirror keeps the files coherent
     * until the Phase 7 cleanup flips this to the real migration. */
    return as_import_view(st, data33, have_data33, NULL, NULL);
}

int audio_state_migrate_legacy(struct audio_state_file *st, int data33, int have_data33)
{
    int any = 0, have_conf = 0;
    if (as_import_view(st, data33, have_data33, &any, &have_conf) != 0) return -1;

    if (!have_conf) any = 1;             /* the one-time migration always writes */
    if (!any) return 0;                  /* conf current: nothing to do (idempotent) */

    if (have_conf)
        AS_LOG("state: legacy state files NEWER than the last commit - "
               "re-importing the picked fields (a downgrade-era pick)");

    struct audio_config cfg = st->cfg;
    struct audio_state_file nw = { AUDIO_SCHEMA, st->generation, cfg };
    if (as_ensure_dirs() != 0) return -1;
    if (audio_state_save(&nw) != 0) return -1;

    /* VERIFY the written file before archiving (spec §1) */
    struct audio_state_file back;
    if (audio_state_load(&back) != 0) return -1;
    if (back.schema != AUDIO_SCHEMA || memcmp(&back.cfg, &nw.cfg, sizeof back.cfg) != 0) {
        AS_LOG("state: migration verify FAILED - legacy files kept in place");
        return -1;
    }

    /* archive the legacy files under state/legacy/ (ONE-WAY, best
     * effort: a missing file is fine; a failure is logged, not fatal;
     * a re-import overwrites the older archived copy) */
    char ldir[384], from[384], to[384];
    if (snprintf(ldir, sizeof ldir, "%s/" LEGACY_SUBDIR, DPSMOD_STATE_DIR) >= (int)sizeof ldir) return -1;
    if (mkdir(ldir, 0755) != 0 && errno != EEXIST) return -1;
    for (size_t i = 0; i < sizeof as_legacy_names / sizeof as_legacy_names[0]; i++) {
        if (snprintf(from, sizeof from, "%s/%s", DPSMOD_STATE_DIR, as_legacy_names[i]) >= (int)sizeof from ||
            snprintf(to, sizeof to, "%s/%s", ldir, as_legacy_names[i]) >= (int)sizeof to) continue;
        if (rename(from, to) != 0 && errno != ENOENT)
            AS_LOG("state: could not archive %s (%s)", as_legacy_names[i], strerror(errno));
    }

    *st = back;
    return 0;
}

/* ---------------- display resolution ---------------- */

struct audio_display audio_display_resolve(const struct audio_config *cfg,
                                           const struct audio_config *requested,
                                           const struct audio_observed *obs)
{
    struct audio_display d;
    memset(&d, 0, sizeof d);

    /* the effective axes (spec §3): fir != 0 -> the personality is
     * engaged; fir == 0 -> df_shape applies (incl. 7 = stock NOS) */
    d.fir = (cfg->fir >= 1 && cfg->fir <= 6) ? cfg->fir : 0;
    d.df_shape = (cfg->df_shape >= 0 && cfg->df_shape <= 7) ? cfg->df_shape : 0;

    /* the observed view can only DOWNGRADE certainty, never upgrade it:
     * a verified contradiction degrades to what the chip is known to do
     * (spec §5: never claim a character that is not engaged) */
    if (obs && obs->engaged >= 0 && obs->engaged != d.fir) {
        d.fir = obs->engaged;                   /* 0 = verified Standard */
        d.unverified = 1;                       /* committed != observed: degraded */
    }
    if (obs && (obs->engaged < 0 || obs->table_unverified)) d.unverified = 1;

    /* a desired state that is not applied yet shows the pending marker,
     * never an unqualified active label (spec §3) */
    if (requested &&
        (requested->fir != cfg->fir || requested->df_shape != cfg->df_shape ||
         requested->iir != cfg->iir || requested->dpll != cfg->dpll ||
         requested->jit != cfg->jit || requested->dither != cfg->dither ||
         requested->thd != cfg->thd))
        d.pending = 1;

    return d;
}
