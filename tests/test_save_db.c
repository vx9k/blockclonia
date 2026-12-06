/* The world database (save_db.c): round trips, refusing files that are not
 * a world of a known format or are reached through symlinks, rows of the
 * wrong type or size, upgrading an older format, tidying on close,
 * importing the old one-file-per-column format, and a
 * world saving and loading through it with a worker thread. */
#include "jobs.h"
#include "mem.h"
#include "os.h"
#include "save.h"
#include "save_batch.h"
#include "save_db.h"
#include "test_util.h"

#include <sqlite3.h>

#include <stdatomic.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_root[256];

/* A fresh directory under the test root. */
static void sub_dir(char *out, size_t cap, const char *name)
{
    snprintf(out, cap, "%s/%s", g_root, name);
    (void)os_mkdir(out, 0700);
}

static void path_in(char *out, size_t cap, const char *dir, const char *name)
{
    snprintf(out, cap, "%s/%s", dir, name);
}

static long file_bytes(const char *path, uint8_t *buf, size_t cap) { return save_read_file(path, buf, cap); }

/* Runs SQL on the world file behind the game's back, as a crafted file
 * would be made. */
static int raw_sql(const char *dir, const char *sql)
{
    char p[512] = {0};
    path_in(p, sizeof p, dir, "world.db");
    sqlite3 *h = NULL;
    int ok = sqlite3_open(p, &h) == SQLITE_OK && sqlite3_exec(h, sql, NULL, NULL, NULL) == SQLITE_OK;
    sqlite3_close(h);
    return ok;
}

/* An integer PRAGMA read straight from the file; -1 if it cannot be. */
static long long raw_pragma(const char *dir, const char *name, const char *pragma)
{
    char p[512] = {0};
    path_in(p, sizeof p, dir, name);
    sqlite3 *h = NULL;
    sqlite3_stmt *s = NULL;
    long long v = -1;
    if (sqlite3_open_v2(p, &h, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(h, pragma, -1, &s, NULL) == SQLITE_OK && sqlite3_step(s) == SQLITE_ROW)
        v = sqlite3_column_int64(s, 0);
    sqlite3_finalize(s);
    sqlite3_close(h);
    return v;
}

/* A VFS in front of the default one that fails reads or writes while a
 * flag is set, as a failing SD card or a full disk would. save_db opens
 * through the default VFS, so installing this as the default puts it under
 * the game's database with no hook in the game. */
static atomic_int g_fail_reads, g_fail_writes; /* the writer thread reads them too */
/* While g_hold_writes is set, a write waits, with g_writing set, so a
 * test can act while the writer is in the middle of a commit. */
static atomic_int g_hold_writes, g_writing;
static sqlite3_vfs *g_real_vfs;
static sqlite3_vfs g_fault_vfs;

typedef struct {
    sqlite3_file base;
    sqlite3_file *real; /* the default VFS's file, in the bytes after this */
} fault_file;

static sqlite3_file *real_of(sqlite3_file *f) { return ((fault_file *)f)->real; }
static int ff_close(sqlite3_file *f) { return real_of(f)->pMethods->xClose(real_of(f)); }
static int ff_read(sqlite3_file *f, void *buf, int n, sqlite3_int64 off)
{
    return g_fail_reads ? SQLITE_IOERR_READ : real_of(f)->pMethods->xRead(real_of(f), buf, n, off);
}
static int ff_write(sqlite3_file *f, const void *buf, int n, sqlite3_int64 off)
{
    g_writing = g_hold_writes;
    while (g_hold_writes) os_sleep(0.001);
    return g_fail_writes ? SQLITE_FULL : real_of(f)->pMethods->xWrite(real_of(f), buf, n, off);
}
static int ff_truncate(sqlite3_file *f, sqlite3_int64 n) { return real_of(f)->pMethods->xTruncate(real_of(f), n); }
static int ff_sync(sqlite3_file *f, int flags) { return real_of(f)->pMethods->xSync(real_of(f), flags); }
static int ff_size(sqlite3_file *f, sqlite3_int64 *n) { return real_of(f)->pMethods->xFileSize(real_of(f), n); }
static int ff_lock(sqlite3_file *f, int l) { return real_of(f)->pMethods->xLock(real_of(f), l); }
static int ff_unlock(sqlite3_file *f, int l) { return real_of(f)->pMethods->xUnlock(real_of(f), l); }
static int ff_reserved(sqlite3_file *f, int *out) { return real_of(f)->pMethods->xCheckReservedLock(real_of(f), out); }
static int ff_control(sqlite3_file *f, int op, void *arg)
{
    return real_of(f)->pMethods->xFileControl(real_of(f), op, arg);
}
static int ff_sector(sqlite3_file *f) { return real_of(f)->pMethods->xSectorSize(real_of(f)); }
static int ff_device(sqlite3_file *f) { return real_of(f)->pMethods->xDeviceCharacteristics(real_of(f)); }

/* Version 1: no shared memory or memory map, which the game's exclusive
 * lock and mmap_size = 0 do not use anyway. */
static const sqlite3_io_methods FAULT_IO = {
    .iVersion = 1,
    .xClose = ff_close,
    .xRead = ff_read,
    .xWrite = ff_write,
    .xTruncate = ff_truncate,
    .xSync = ff_sync,
    .xFileSize = ff_size,
    .xLock = ff_lock,
    .xUnlock = ff_unlock,
    .xCheckReservedLock = ff_reserved,
    .xFileControl = ff_control,
    .xSectorSize = ff_sector,
    .xDeviceCharacteristics = ff_device,
};

static int fv_open(sqlite3_vfs *vfs, const char *name, sqlite3_file *f, int flags, int *out_flags)
{
    (void)vfs;
    fault_file *ff = (fault_file *)f;
    ff->real = (sqlite3_file *)(ff + 1);
    int rc = g_real_vfs->xOpen(g_real_vfs, name, ff->real, flags, out_flags);
    ff->base.pMethods = ff->real->pMethods ? &FAULT_IO : NULL; /* SQLite closes what has methods */
    return rc;
}

static void fault_vfs_install(void)
{
    g_real_vfs = sqlite3_vfs_find(NULL);
    g_fault_vfs = *g_real_vfs;
    g_fault_vfs.szOsFile = (int)sizeof(fault_file) + g_real_vfs->szOsFile;
    g_fault_vfs.zName = "hm_fault";
    g_fault_vfs.xOpen = fv_open;
    sqlite3_vfs_register(&g_fault_vfs, 1);
}

static void fault_vfs_remove(void)
{
    g_fail_reads = g_fail_writes = 0;
    sqlite3_vfs_register(g_real_vfs, 1);
    sqlite3_vfs_unregister(&g_fault_vfs);
}

static column *edited_column(int cx, int cz)
{
    column *c = column_alloc(cx, cz);
    test_flat_gen(0, c);
    c->blocks[col_index(3, GROUND, 4)] = B_PLANKS;
    c->meta = mem_calloc(COL_VOL, 1);
    c->blocks[col_index(5, GROUND, 5)] = B_WATER;
    c->meta[col_index(5, GROUND, 5)] = 3;
    return c;
}

static void test_roundtrip(void)
{
    char dir[400] = {0}, p[512] = {0};
    sub_dir(dir, sizeof dir, "rt");
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    uint32_t seed = 0;
    CHECK(save_db_get_seed(db, &seed) == -1);
    CHECK(save_db_set_seed(db, 4000000000u) == 0);
    column *c = edited_column(-2, 7);
    CHECK(save_db_begin(db) == 0);
    CHECK(save_db_put_column(db, c) == 0);
    CHECK(save_db_put_blob(db, "player", "pos", 3) == 0);
    CHECK(save_db_commit(db) == 0);

    /* A second game on the same world is turned away. */
    CHECK(save_db_open(dir) == NULL);
    save_db_close(db);
    path_in(p, sizeof p, dir, "world.db-wal");
    CHECK(os_path_kind(p) == OS_MISSING); /* checkpointed on close: world.db alone is the world */
    /* The file says whose world it is: "HMWL" in the header. */
    long long app = raw_pragma(dir, "world.db", "PRAGMA application_id");
    CHECK(app == 0x484D574C && ((app >> 24) & 0xFF) == 'H' && ((app >> 16) & 0xFF) == 'M');

    db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    CHECK(save_db_get_seed(db, &seed) == 0 && seed == 4000000000u);
    uint8_t *bytes = NULL;
    long n = save_db_get_column(db, -2, 7, &bytes);
    column *d = column_alloc(-2, 7);
    CHECK(n > 0 && save_decode_column(d, bytes, (size_t)n) == 0);
    CHECK(memcmp(c->blocks, d->blocks, COL_VOL) == 0 && d->meta && memcmp(c->meta, d->meta, COL_VOL) == 0);
    mem_free(bytes);
    bytes = NULL;
    CHECK(save_db_get_column(db, 7, -2, &bytes) == -1 && bytes == NULL);
    char buf[8] = {0};
    CHECK(save_db_get_blob(db, "player", buf, sizeof buf) == 3 && memcmp(buf, "pos", 3) == 0);
    CHECK(save_db_get_blob(db, "player", buf, 2) == -1); /* larger than the caller takes */
    CHECK(save_db_get_blob(db, "other", buf, sizeof buf) == -1);
    save_db_close(db);
    column_free(c);
    column_free(d);
}

/* open refuses the file and leaves it byte for byte as it was. */
static void check_refused(const char *dir)
{
    char p[512] = {0};
    path_in(p, sizeof p, dir, "world.db");
    uint8_t *before = mem_alloc(1 << 16), *after = mem_alloc(1 << 16);
    long a = file_bytes(p, before, 1 << 16);
    save_db *db = save_db_open(dir);
    CHECK(db == NULL);
    save_db_close(db);
    long b = file_bytes(p, after, 1 << 16);
    CHECK(a == b && (a < 0 || memcmp(before, after, (size_t)a) == 0));
    mem_free(before);
    mem_free(after);
}

/* A world of this build, then changed by raw SQL. */
static void make_world(char *dir, size_t cap, const char *name, const char *sql)
{
    sub_dir(dir, cap, name);
    save_db *db = save_db_open(dir);
    CHECK(db && save_db_set_seed(db, 1) == 0);
    save_db_close(db);
    if (sql) CHECK(raw_sql(dir, sql));
}

static void test_refused(void)
{
    char dir[400] = {0}, p[512] = {0};

    sub_dir(dir, sizeof dir, "garbage");
    path_in(p, sizeof p, dir, "world.db");
    uint8_t junk[4096] = {0};
    for (size_t i = 0; i < sizeof junk; i++) junk[i] = (uint8_t)(i * 131u + 7u);
    CHECK(save_write_file(p, junk, sizeof junk) == 0);
    check_refused(dir);

    sub_dir(dir, sizeof dir, "foreign");
    CHECK(raw_sql(dir, "CREATE TABLE notes(t TEXT); INSERT INTO notes VALUES ('mine')"));
    check_refused(dir);

    /* Our tables plus anything else, or another format number. */
    make_world(dir, sizeof dir, "trigger", "CREATE TRIGGER t AFTER INSERT ON columns BEGIN DELETE FROM meta; END");
    check_refused(dir);
    make_world(dir, sizeof dir, "index", "CREATE INDEX i ON blobs(data)");
    check_refused(dir);
    make_world(dir, sizeof dir, "view", "CREATE VIEW v AS SELECT 1");
    check_refused(dir);
    make_world(dir, sizeof dir, "altered",
               "DROP TABLE blobs; CREATE TABLE blobs(name TEXT PRIMARY KEY NOT NULL, data BLOB) WITHOUT ROWID");
    check_refused(dir);
    char newer[48] = {0};
    snprintf(newer, sizeof newer, "PRAGMA user_version = %d", SAVE_DB_FORMAT + 1);
    make_world(dir, sizeof dir, "newer", newer);
    check_refused(dir);
    make_world(dir, sizeof dir, "app", "PRAGMA application_id = 7");
    check_refused(dir);

    /* Symlinks as the database or a file SQLite keeps beside it. */
    char victim[400] = {0};
    path_in(victim, sizeof victim, g_root, "victim.txt");
    CHECK(save_write_file(victim, "precious", 8) == 0);
    const char *names[] = {"world.db", "world.db-journal", "world.db-wal"};
    for (size_t i = 0; i < 3; i++) {
        char name[32] = {0};
        snprintf(name, sizeof name, "link%zu", i);
        if (i == 0) sub_dir(dir, sizeof dir, name);
        else make_world(dir, sizeof dir, name, NULL);
        path_in(p, sizeof p, dir, names[i]);
        int linked = tmp_symlink(victim, p);
        CHECK(linked != 0);
        if (linked == 1) CHECK(save_db_open(dir) == NULL);
        char buf[16] = {0};
        CHECK(save_read_file(victim, buf, sizeof buf) == 8 && memcmp(buf, "precious", 8) == 0);
    }
}

static void test_bad_rows(void)
{
    char dir[400] = {0};
    char sql[256] = {0};
    make_world(dir, sizeof dir, "rows",
               "INSERT INTO columns VALUES (1, 0, x'00');"
               "INSERT OR REPLACE INTO meta VALUES ('seed', -5)");
    /* The STRICT tables refuse wrong types, sizes and keys outright. */
    snprintf(sql, sizeof sql, "INSERT INTO columns VALUES (2, 0, zeroblob(%d))", SAVE_MAX_FILE + 1);
    CHECK(!raw_sql(dir, sql));
    CHECK(!raw_sql(dir, "INSERT INTO columns VALUES (0, 0, 'text')"));
    CHECK(!raw_sql(dir, "INSERT INTO columns VALUES (0, 0, x'')"));
    CHECK(!raw_sql(dir, "INSERT INTO columns VALUES (125000000, 0, x'00')"));
    CHECK(!raw_sql(dir, "INSERT INTO columns VALUES (0, -125000001, x'00')"));
    CHECK(!raw_sql(dir, "INSERT INTO blobs VALUES ('player', 'text')"));
    CHECK(!raw_sql(dir, "INSERT INTO meta VALUES ('k', x'00')"));
    CHECK(!raw_sql(dir, "INSERT INTO meta VALUES ('k', printf('%.257c', 'a'))"));
    CHECK(!raw_sql(dir, "INSERT INTO players VALUES ('a', 'text', 0)"));
    CHECK(!raw_sql(dir, "INSERT INTO players VALUES ('a', x'', 0)"));
    CHECK(!raw_sql(dir, "INSERT INTO players VALUES ('a', x'00', -1)"));
    CHECK(!raw_sql(dir, "INSERT INTO players VALUES ('', x'00', 0)"));
    CHECK(!raw_sql(dir, "INSERT INTO meta VALUES ('', 1)"));
    CHECK(raw_sql(dir, "INSERT INTO columns VALUES (124999999, -125000000, x'00')")); /* the edges are in */
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    uint8_t *b = NULL;
    uint32_t seed = 0;
    CHECK(save_db_get_column(db, 0, 0, &b) == -1 && b == NULL); /* none was stored */
    long n = save_db_get_column(db, 1, 0, &b);                   /* a blob, but no column */
    column *c = column_alloc(1, 0);
    CHECK(n == 1 && save_decode_column(c, b, (size_t)n) == -1);
    mem_free(b);
    column_free(c);
    CHECK(save_db_get_seed(db, &seed) == -1);
    CHECK(save_db_set_seed(db, 5) == 0 && save_db_get_seed(db, &seed) == 0 && seed == 5);
    char buf[16] = {0};
    CHECK(save_db_put_blob(db, "player", buf, 0) == 0); /* an empty blob is a blob */
    CHECK(save_db_get_blob(db, "player", buf, sizeof buf) == 0);
    save_db_close(db);

    CHECK(raw_sql(dir, "INSERT OR REPLACE INTO meta VALUES ('seed', 4294967296)"));
    db = save_db_open(dir);
    CHECK(db && save_db_get_seed(db, &seed) == -1);
    save_db_close(db);
}

/* Rows that are there but cannot be read (an I/O error) are not taken for
 * missing ones: the column shows generated terrain but is never saved over
 * its row, which the next load reads again, and the seed and the player
 * report the error. */
static void test_read_fails(void)
{
    char dir[400] = {0};
    sub_dir(dir, sizeof dir, "unreadable");
    fault_vfs_install();
    save_db *db = save_db_open(dir);
    column *c = edited_column(0, 0); /* planks at 3,GROUND,4 */
    CHECK(db && save_db_set_seed(db, 1) == 0 && save_db_put_column(db, c) == 0);
    CHECK(db && save_db_put_player(db, SAVE_DB_LOCAL_PLAYER, "P", 1) == 0);
    save_db_close(db);
    column_free(c);
    db = save_db_open(dir); /* nothing of it cached yet */
    CHECK(db != NULL);
    if (!db) {
        fault_vfs_remove();
        return;
    }
    g_fail_reads = 1;
    uint32_t seed = 0;
    char buf[4] = {0};
    uint8_t *b = NULL;
    CHECK(save_db_get_seed(db, &seed) == -2);
    CHECK(save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, buf, sizeof buf) == -2);
    CHECK(save_db_get_column(db, 0, 0, &b) == -3 && b == NULL);
    CHECK(save_db_import(db, dir) == -1);
    jobs *js = jobs_create(1);
    world w = {0};
    world_init(&w, 1, 2, js, db);
    w.generator = test_flat_gen;
    world_load_blocking(&w, 0.5, 0.5, 1);
    g_fail_reads = 0;
    CHECK(world_get(&w, 3, GROUND, 4) == B_AIR); /* the generated stand-in */
    CHECK(world_set(&w, 8, GROUND, 8, B_GLASS, 0));
    world_save_all(&w);
    world_destroy(&w);

    CHECK(save_db_get_seed(db, &seed) == 0 && seed == 1);
    world_init(&w, 1, 2, js, db);
    w.generator = test_flat_gen;
    world_load_blocking(&w, 0.5, 0.5, 1);
    CHECK(world_get(&w, 3, GROUND, 4) == B_PLANKS && world_get(&w, 8, GROUND, 8) == B_AIR);
    world_destroy(&w);
    jobs_destroy(js);
    save_db_close(db);
    fault_vfs_remove();
}

static void test_import(void)
{
    char dir[400] = {0}, p[512] = {0}, victim[400] = {0};
    sub_dir(dir, sizeof dir, "old");
    path_in(p, sizeof p, dir, "level.dat");
    CHECK(save_write_file(p, "seed 99\n", 8) == 0);
    column *c = edited_column(0, -1);
    uint8_t *enc = mem_alloc(SAVE_MAX_FILE);
    size_t len = save_encode_column(c, enc, SAVE_MAX_FILE);
    path_in(p, sizeof p, dir, "c.0.-1.bin");
    CHECK(len && save_write_file(p, enc, len) == 0);
    mem_free(enc);
    path_in(p, sizeof p, dir, "player.dat");
    CHECK(save_write_file(p, "PLAYER", 6) == 0);
    path_in(p, sizeof p, dir, "c.01.0.bin");
    CHECK(save_write_file(p, "alias", 5) == 0);
    path_in(victim, sizeof victim, g_root, "victim.txt");
    CHECK(save_write_file(victim, "precious", 8) == 0);
    path_in(p, sizeof p, dir, "c.3.3.bin");
    CHECK(tmp_symlink(victim, p) != 0);

    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    CHECK(save_db_import(db, dir) == 3); /* level.dat, player.dat, c.0.-1.bin */
    uint32_t seed = 0;
    CHECK(save_db_get_seed(db, &seed) == 0 && seed == 99);
    uint8_t *b = NULL;
    long n = save_db_get_column(db, 0, -1, &b);
    column *d = column_alloc(0, -1);
    CHECK(n > 0 && save_decode_column(d, b, (size_t)n) == 0 && memcmp(c->blocks, d->blocks, COL_VOL) == 0);
    mem_free(b);
    b = NULL;
    CHECK(save_db_get_column(db, 1, 0, &b) == -1 && save_db_get_column(db, 3, 3, &b) == -1);
    char buf[16] = {0};
    CHECK(save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, buf, sizeof buf) == 6 && memcmp(buf, "PLAYER", 6) == 0);
    CHECK(save_db_import(db, dir) == 0); /* once only */
    save_db_close(db);
    path_in(p, sizeof p, dir, "player.dat");
    CHECK(os_path_kind(p) != OS_MISSING); /* the old files stay */

    /* A folder without a valid level.dat has nothing to import. */
    sub_dir(dir, sizeof dir, "none");
    db = save_db_open(dir);
    CHECK(db && save_db_import(db, dir) == 0 && save_db_get_seed(db, &seed) == -1);
    save_db_close(db);
    column_free(c);
    column_free(d);
}

/* Stands in for the game's player: added by the world's on_save hook. */
static int g_player_fails;
static int save_test_player(void *user, save_batch *b)
{
    (void)user;
    return g_player_fails ? -1 : save_batch_player(b, SAVE_DB_LOCAL_PLAYER, "new", 3);
}

static int player_is(save_db *db, const char *want)
{
    char buf[8] = {0};
    long n = save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, buf, sizeof buf);
    return n == (long)strlen(want) && memcmp(buf, want, (size_t)n) == 0;
}

/* The columns and the player are saved in one transaction, also when a
 * column is saved because it unloads: the file never holds a column newer
 * than the player's inventory, or the other way round. */
static void test_save_with_player(void)
{
    char dir[400] = {0};
    sub_dir(dir, sizeof dir, "together");
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    CHECK(save_db_put_player(db, SAVE_DB_LOCAL_PLAYER, "old", 3) == 0);
    jobs *js = jobs_create(1);
    world w = {0};
    world_init(&w, 1, 2, js, db);
    w.generator = test_flat_gen;
    w.save_user = db;
    w.on_save = save_test_player;
    world_load_blocking(&w, 0.5, 0.5, 1);
    CHECK(world_set(&w, 3, GROUND, 4, B_GLASS, 0)); /* column 0,0 */

    /* The player cannot be written: the column is not saved either. */
    g_player_fails = 1;
    world_save_all(&w);
    uint8_t *b = NULL;
    CHECK(save_db_get_column(db, 0, 0, &b) == -1 && player_is(db, "old"));
    const column *c = world_column(&w, 0, 0);
    CHECK(c && c->unsaved);

    /* Walking away saves the column, and the player with it. */
    g_player_fails = 0;
    world_load_blocking(&w, 16 * CHUNK_W + 0.5, 0.5, 1);
    CHECK(world_column(&w, 0, 0) == NULL);
    long n = save_db_get_column(db, 0, 0, &b);
    CHECK(n > 0 && player_is(db, "new"));
    mem_free(b);
    b = NULL;
    CHECK(save_db_flush(db) == 0); /* and from the table, not the queue */
    n = save_db_get_column(db, 0, 0, &b);
    CHECK(n > 0 && player_is(db, "new"));
    mem_free(b);
    world_destroy(&w);
    jobs_destroy(js);
    save_db_close(db);
}

/* The world fetches rows on the main thread and decodes them in a job. */
static void test_world_db(void)
{
    char dir[400] = {0};
    sub_dir(dir, sizeof dir, "world");
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    jobs *js = jobs_create(1);
    world w = {0};
    world_init(&w, 1, 2, js, db);
    w.generator = test_flat_gen;
    world_load_blocking(&w, 0.5, 0.5, 1);
    CHECK(world_set(&w, 17, GROUND, -3, B_GLASS, 0));
    world_save_all(&w);
    const column *c = world_column(&w, 1, -1);
    CHECK(c && c->unsaved == 0);
    world_destroy(&w);

    world_init(&w, 1, 2, js, db);
    w.generator = test_flat_gen;
    world_load_blocking(&w, 0.5, 0.5, 1);
    CHECK(world_get(&w, 17, GROUND, -3) == B_GLASS && world_get(&w, 18, GROUND, -3) == B_AIR);
    world_destroy(&w);
    jobs_destroy(js);
    save_db_close(db);
}

/* Waits for the writer while it may still be retrying an attempt that
 * began before the disk was fixed. */
static int flushed(save_db *db)
{
    int ok = 0;
    for (int i = 0; i < 8 && !ok; i++) ok = save_db_flush(db) == 0;
    return ok;
}

/* A column whose save fails as it unloads (a full disk) keeps its edits:
 * the writer holds them and keeps trying, a reload reads them back from
 * it, and they reach the disk once it has room again. */
static void test_unload_save_fails(void)
{
    char dir[400] = {0};
    sub_dir(dir, sizeof dir, "full");
    fault_vfs_install();
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) {
        fault_vfs_remove();
        return;
    }
    jobs *js = jobs_create(1);
    world w = {0};
    world_init(&w, 1, 2, js, db);
    w.generator = test_flat_gen;
    world_load_blocking(&w, 0.5, 0.5, 1);
    CHECK(world_set(&w, 3, GROUND, 4, B_GLASS, 0)); /* column 0,0 */

    /* Radius 2 makes the ring 16 columns a side, so column 16,0 needs the
     * slot column 0,0 is in. */
    CHECK(w.grid_w == 16);
    g_fail_writes = 1;
    world_load_blocking(&w, 16 * CHUNK_W + 0.5, 0.5, 1);
    CHECK(world_column(&w, 0, 0) == NULL && world_column(&w, 16, 0) != NULL);
    CHECK(save_db_flush(db) == -1 && save_db_failing(db));
    uint8_t *b = NULL;
    CHECK(save_db_get_column(db, 0, 0, &b) > 0); /* from the queue */
    mem_free(b);
    world_load_blocking(&w, 0.5, 0.5, 1);
    CHECK(world_get(&w, 3, GROUND, 4) == B_GLASS);
    world_save_all(&w); /* the autosave, while the disk is still full */
    world_destroy(&w);
    g_fail_writes = 0;
    CHECK(flushed(db) && !save_db_failing(db));
    save_db_close(db);

    db = save_db_open(dir);
    CHECK(db != NULL);
    if (db) {
        world_init(&w, 1, 2, js, db);
        w.generator = test_flat_gen;
        world_load_blocking(&w, 0.5, 0.5, 1);
        CHECK(world_get(&w, 3, GROUND, 4) == B_GLASS);
        world_destroy(&w);
        save_db_close(db);
    }
    jobs_destroy(js);
    fault_vfs_remove();
}

/* Players by id and typed meta values. */
static void test_players_and_text(void)
{
    char dir[400] = {0};
    make_world(dir, sizeof dir, "typed", NULL);
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    char buf[300] = {0};
    CHECK(save_db_put_player(db, SAVE_DB_LOCAL_PLAYER, "me", 2) == 0 && save_db_put_player(db, "k1", "you", 3) == 0);
    CHECK(save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, buf, sizeof buf) == 2 && memcmp(buf, "me", 2) == 0);
    CHECK(save_db_get_player(db, "k1", buf, sizeof buf) == 3 && memcmp(buf, "you", 3) == 0);
    CHECK(save_db_get_player(db, "k1", buf, 2) == -1 && save_db_get_player(db, "k2", buf, sizeof buf) == -1);
    CHECK(save_db_put_player(db, "k1", "", 0) == -1); /* refused by the table */
    char id[80] = {0};
    memset(id, 'a', 65);
    CHECK(save_db_put_player(db, id, "x", 1) == -1);

    CHECK(save_db_set_text(db, "name", "Hello", 5) == 0);
    CHECK(save_db_get_text(db, "name", buf, sizeof buf) == 5 && strcmp(buf, "Hello") == 0);
    CHECK(save_db_get_text(db, "name", buf, 5) == -1); /* no room for the terminator */
    int64_t v = 0;
    CHECK(save_db_get_meta(db, "name", &v) == -1); /* text is not an integer */
    CHECK(save_db_set_meta(db, "n", 3) == 0 && save_db_get_text(db, "n", buf, sizeof buf) == -1);
    memset(buf, 'b', 257);
    CHECK(save_db_set_text(db, "long", buf, 257) == -1 && save_db_set_text(db, "long", buf, 256) == 0);
    CHECK(save_db_get_text(db, "long", buf, sizeof buf) == 256 && buf[256] == '\0');
    CHECK(save_db_get_text(db, "none", buf, sizeof buf) == -1);
    save_db_close(db);
    CHECK(raw_pragma(dir, "world.db", "SELECT min(saved) FROM players") > 0);
}

/* A world exactly as a format 1 build wrote it, with sql run on it after. */
static void make_format1(char *dir, size_t cap, const char *name, const char *sql)
{
    sub_dir(dir, cap, name);
    CHECK(raw_sql(dir, "PRAGMA application_id = 1213028172; PRAGMA user_version = 1;"
                       "CREATE TABLE meta(key TEXT PRIMARY KEY NOT NULL, value INTEGER NOT NULL) WITHOUT ROWID;"
                       "CREATE TABLE columns(cx INTEGER NOT NULL, cz INTEGER NOT NULL, data BLOB NOT NULL, "
                       "PRIMARY KEY(cx, cz)) WITHOUT ROWID;"
                       "CREATE TABLE blobs(name TEXT PRIMARY KEY NOT NULL, data BLOB NOT NULL) WITHOUT ROWID;"
                       "INSERT INTO meta VALUES ('seed', 77);"
                       "INSERT INTO blobs VALUES ('name', x'4F6C64'), ('player', x'50'), ('player:abcd', x'5151'), "
                       "('player:', x'52'), ('note', x'00')"));
    if (sql) CHECK(raw_sql(dir, sql));
}

/* A format 1 world is upgraded on open, keeping every row and a copy of
 * the old file; one with a row the new tables refuse is left alone. */
static void test_upgrade(void)
{
    char dir[400] = {0}, p[512] = {0};
    make_format1(dir, sizeof dir, "upgrade", NULL);
    save_peek pk = {0};
    save_db_peek(dir, &pk);
    CHECK(pk.status == SAVE_PEEK_OK && pk.has_seed && pk.seed == 77 && strcmp(pk.name, "Old") == 0);
    /* A column written through format 1's tables. */
    column *c = edited_column(2, -3);
    uint8_t *enc = mem_alloc(SAVE_MAX_FILE);
    size_t len = save_encode_column(c, enc, SAVE_MAX_FILE);
    save_db *db = NULL;
    CHECK(len > 0);
    {
        path_in(p, sizeof p, dir, "world.db");
        sqlite3 *h = NULL;
        sqlite3_stmt *s = NULL;
        CHECK(sqlite3_open(p, &h) == SQLITE_OK &&
              sqlite3_prepare_v2(h, "INSERT INTO columns VALUES (2, -3, ?1)", -1, &s, NULL) == SQLITE_OK);
        sqlite3_bind_blob(s, 1, enc, (int)len, SQLITE_STATIC);
        CHECK(sqlite3_step(s) == SQLITE_DONE);
        sqlite3_finalize(s);
        sqlite3_close(h);
    }
    db = save_db_open(dir);
    CHECK(db != NULL);
    if (db) {
        uint32_t seed = 0;
        uint8_t *b = NULL;
        char name[8] = {0};
        CHECK(save_db_get_seed(db, &seed) == 0 && seed == 77);
        long n = save_db_get_column(db, 2, -3, &b);
        CHECK(n == (long)len && b && memcmp(b, enc, len) == 0);
        mem_free(b);
        CHECK(save_db_get_text(db, "name", name, sizeof name) == 3 && strcmp(name, "Old") == 0);
        CHECK(save_db_get_blob(db, "name", name, sizeof name) == -1); /* moved, not copied */
        CHECK(save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, name, sizeof name) == 1 && name[0] == 'P');
        CHECK(save_db_get_player(db, "abcd", name, sizeof name) == 2 && memcmp(name, "QQ", 2) == 0);
        CHECK(save_db_get_blob(db, "note", name, sizeof name) == 1); /* what has no table stays */
        CHECK(save_db_set_seed(db, 78) == 0); /* and it writes */
        save_db_close(db);
    }
    CHECK(raw_pragma(dir, "world.db", "PRAGMA user_version") == SAVE_DB_FORMAT);
    CHECK(raw_pragma(dir, "world.db", "PRAGMA auto_vacuum") == 2);
    CHECK(raw_pragma(dir, "world.db", "SELECT count(*) FROM players") == 2);
    CHECK(raw_pragma(dir, "world.db", "SELECT count(*) FROM blobs") == 1);
    CHECK(!raw_sql(dir, "INSERT INTO columns VALUES (9, 9, 'text')")); /* STRICT now */
    CHECK(raw_pragma(dir, "world.db.format1", "PRAGMA user_version") == 1);
    CHECK(raw_pragma(dir, "world.db.format1", "SELECT value FROM meta WHERE key = 'seed'") == 77);
    /* Opened again: nothing more to do, the copy stays as it was. */
    db = save_db_open(dir);
    CHECK(db != NULL);
    save_db_close(db);
    CHECK(raw_pragma(dir, "world.db.format1", "SELECT count(*) FROM columns") == 1);

    /* Rows no build could have read are dropped, not carried over. */
    make_format1(dir, sizeof dir, "updrop",
                 "UPDATE blobs SET data = zeroblob(100) WHERE name = 'name';"
                 "UPDATE blobs SET data = x'' WHERE name = 'player'");
    db = save_db_open(dir);
    CHECK(db != NULL);
    if (db) {
        char got[8] = {0};
        CHECK(save_db_get_text(db, "name", got, sizeof got) == -1);
        CHECK(save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, got, sizeof got) == -1);
        CHECK(save_db_get_player(db, "abcd", got, sizeof got) == 2);
        save_db_close(db);
    }
    save_db_peek(dir, &pk);
    CHECK(pk.status == SAVE_PEEK_OK && pk.name[0] == '\0' && pk.seed == 77);

    /* A row format 2 refuses: the upgrade fails whole, the file unchanged. */
    make_format1(dir, sizeof dir, "upbad", "INSERT INTO columns VALUES (0, 0, 'text')");
    check_refused(dir);
    CHECK(raw_pragma(dir, "world.db", "PRAGMA user_version") == 1);
    CHECK(raw_pragma(dir, "world.db", "SELECT count(*) FROM columns") == 1);
    /* Format 1 tables plus something else: refused, not upgraded. */
    make_format1(dir, sizeof dir, "upextra", "CREATE INDEX i ON blobs(data)");
    check_refused(dir);
    /* No safe place for the copy (a symlink there): not upgraded. */
    make_format1(dir, sizeof dir, "uplink", NULL);
    char victim[400] = {0};
    path_in(victim, sizeof victim, g_root, "victim.txt");
    path_in(p, sizeof p, dir, "world.db.format1");
    if (tmp_symlink(victim, p) == 1) {
        check_refused(dir);
        CHECK(raw_pragma(dir, "world.db", "PRAGMA user_version") == 1);
    }
    column_free(c);
    mem_free(enc);
}

/* A world exactly as a format 2 build wrote it: STRICT tables, the name
 * and the players still blobs. */
static void make_format2(char *dir, size_t cap, const char *name)
{
    sub_dir(dir, cap, name);
    CHECK(raw_sql(dir, "PRAGMA application_id = 1213028172; PRAGMA user_version = 2;"
                       "CREATE TABLE meta(key TEXT PRIMARY KEY NOT NULL CHECK(length(key) BETWEEN 1 AND 64), "
                       "value INTEGER NOT NULL) STRICT, WITHOUT ROWID;"
                       "CREATE TABLE columns(cx INTEGER NOT NULL CHECK(cx BETWEEN -125000000 AND 124999999), "
                       "cz INTEGER NOT NULL CHECK(cz BETWEEN -125000000 AND 124999999), "
                       "data BLOB NOT NULL CHECK(length(data) BETWEEN 1 AND 393280), "
                       "PRIMARY KEY(cx, cz)) STRICT, WITHOUT ROWID;"
                       "CREATE TABLE blobs(name TEXT PRIMARY KEY NOT NULL CHECK(length(name) BETWEEN 1 AND 80), "
                       "data BLOB NOT NULL CHECK(length(data) <= 393280)) STRICT, WITHOUT ROWID;"
                       "INSERT INTO meta VALUES ('seed', 5), ('mode', 1);"
                       "INSERT INTO columns VALUES (1, 1, x'0102');"
                       "INSERT INTO blobs VALUES ('name', x'54776F'), ('player', x'4C'), "
                       "('player:local', x'58'), ('player:ff', x'46')"));
}

/* Format 2 to 3 on its own: the list reads the name from its blob before
 * the upgrade, and afterwards every row is where format 3 keeps it. */
static void test_upgrade_from_2(void)
{
    char dir[400] = {0};
    make_format2(dir, sizeof dir, "up2");
    save_peek pk = {0};
    save_db_peek(dir, &pk);
    CHECK(pk.status == SAVE_PEEK_OK && pk.seed == 5 && pk.mode == 1 && strcmp(pk.name, "Two") == 0);
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    char buf[8] = {0};
    int64_t v = 0;
    uint8_t *b = NULL;
    CHECK(save_db_get_meta(db, "mode", &v) == 0 && v == 1);
    CHECK(save_db_get_text(db, "name", buf, sizeof buf) == 3 && strcmp(buf, "Two") == 0);
    /* The single player keeps "local"; a remote row named like it loses. */
    CHECK(save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, buf, sizeof buf) == 1 && buf[0] == 'L');
    CHECK(save_db_get_player(db, "ff", buf, sizeof buf) == 1 && buf[0] == 'F');
    long n = save_db_get_column(db, 1, 1, &b);
    CHECK(n == 2 && b && b[0] == 1 && b[1] == 2);
    mem_free(b);
    save_db_close(db);
    CHECK(raw_pragma(dir, "world.db", "PRAGMA user_version") == SAVE_DB_FORMAT);
    CHECK(raw_pragma(dir, "world.db", "SELECT count(*) FROM blobs") == 0);
    CHECK(raw_pragma(dir, "world.db.format2", "PRAGMA user_version") == 2);
    CHECK(raw_pragma(dir, "world.db.format2", "SELECT count(*) FROM blobs") == 4);
    save_db_peek(dir, &pk);
    CHECK(pk.status == SAVE_PEEK_OK && strcmp(pk.name, "Two") == 0); /* now from meta */
}

/* Closing hands freed pages back, and a damaged page refuses the file. */
static void test_tidy_and_damage(void)
{
    char dir[400] = {0}, p[512] = {0};
    make_world(dir, sizeof dir, "tidy", NULL);
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    CHECK(save_db_begin(db) == 0);
    for (int i = 0; i < 40; i++) {
        column *c = edited_column(i, 0);
        c->blocks[col_index(i % 16, GROUND + 1 + i, 7)] = B_STONE; /* no two alike */
        CHECK(save_db_put_column(db, c) == 0);
        column_free(c);
    }
    CHECK(save_db_commit(db) == 0);
    save_db_close(db);
    long long full = raw_pragma(dir, "world.db", "PRAGMA page_count");
    CHECK(raw_sql(dir, "DELETE FROM columns WHERE cx >= 4"));
    CHECK(raw_pragma(dir, "world.db", "PRAGMA freelist_count") * 4 > full);
    db = save_db_open(dir);
    CHECK(db != NULL);
    save_db_close(db);
    CHECK(raw_pragma(dir, "world.db", "PRAGMA freelist_count") == 0);
    CHECK(raw_pragma(dir, "world.db", "PRAGMA page_count") < full);

    /* Scribble over the middle of the file, as a bad sector would. */
    path_in(p, sizeof p, dir, "world.db");
    long long pages = raw_pragma(dir, "world.db", "PRAGMA page_count");
    long long size = pages * raw_pragma(dir, "world.db", "PRAGMA page_size");
    uint8_t *bytes = mem_alloc((size_t)size);
    CHECK(file_bytes(p, bytes, (size_t)size) == size);
    for (long long i = size / 2; i < size / 2 + 2048 && i < size; i++) bytes[i] = (uint8_t)(i * 37 + 11);
    CHECK(save_write_file(p, bytes, (size_t)size) == 0);
    mem_free(bytes);
    check_refused(dir);
}

/* Deletes what the tests made (one level of subfolders). */
static void clean_up(void)
{
    const char *subs[] = {"rt",      "garbage", "foreign", "trigger",    "index",    "view",    "altered",
                          "newer",   "app",     "link0",   "link1",      "link2",    "rows",    "old",
                          "none",    "world",   "full",    "unreadable", "together", "upgrade", "upbad",
                          "upextra", "uplink",  "tidy",    "updrop",     "typed",    "up2"};
    const char *files[] = {"world.db",  "world.db-wal",     "world.db-shm",    "world.db-journal",
                           "level.dat", "player.dat",       "c.0.-1.bin",      "c.01.0.bin",
                           "c.3.3.bin", "world.db.format1", "world.db.format2"};
    char d[400] = {0}, p[512] = {0};
    for (size_t i = 0; i < sizeof subs / sizeof subs[0]; i++) {
        path_in(d, sizeof d, g_root, subs[i]);
        for (size_t k = 0; k < sizeof files / sizeof files[0]; k++) {
            path_in(p, sizeof p, d, files[k]);
            tmp_remove(p);
        }
        tmp_remove(d);
    }
    path_in(p, sizeof p, g_root, "victim.txt");
    tmp_remove(p);
    tmp_remove(g_root);
}

/* A batch that fails goes back under the saves made since: once the disk
 * has room, the newest bytes of every row land, and the older ones never
 * overwrite them. */
static void test_retry_keeps_newest(void)
{
    char dir[400] = {0};
    sub_dir(dir, sizeof dir, "retry");
    fault_vfs_install();
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) {
        fault_vfs_remove();
        return;
    }
    save_batch b = {0};
    g_hold_writes = 1;
    CHECK(save_batch_player(&b, SAVE_DB_LOCAL_PLAYER, "v1", 2) == 0);
    CHECK(save_batch_blob(&b, "first", "f", 1) == 0);
    save_db_submit(db, &b);
    while (!g_writing) os_sleep(0.001); /* the writer is committing v1 */
    CHECK(save_batch_player(&b, SAVE_DB_LOCAL_PLAYER, "v2", 2) == 0);
    uint64_t last = save_db_submit(db, &b); /* queued behind it */
    g_fail_writes = 1;
    g_hold_writes = 0;
    CHECK(save_db_flush(db) == -1 && save_db_failing(db));
    CHECK(player_is(db, "v2"));
    g_fail_writes = 0;
    CHECK(flushed(db) && save_db_committed(db) == last && !save_db_failing(db));
    char buf[4] = {0};
    CHECK(player_is(db, "v2") && save_db_get_blob(db, "first", buf, sizeof buf) == 1 && buf[0] == 'f');
    save_db_close(db);
    db = save_db_open(dir);
    CHECK(db && player_is(db, "v2"));
    save_db_close(db);
    fault_vfs_remove();
}

/* Closing while the disk refuses every write does not hang: what could
 * not be written is logged as lost, and the world on disk is the last
 * one that saved. */
static void test_close_while_failing(void)
{
    char dir[400] = {0};
    sub_dir(dir, sizeof dir, "closing");
    fault_vfs_install();
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) {
        fault_vfs_remove();
        return;
    }
    CHECK(save_db_put_player(db, SAVE_DB_LOCAL_PLAYER, "kept", 4) == 0);
    save_batch b = {0};
    CHECK(save_batch_player(&b, SAVE_DB_LOCAL_PLAYER, "lost", 4) == 0);
    g_fail_writes = 1;
    save_db_submit(db, &b);
    double t0 = os_now();
    save_db_close(db);
    CHECK(os_now() - t0 < 5.0);
    g_fail_writes = 0;
    db = save_db_open(dir);
    CHECK(db && player_is(db, "kept"));
    save_db_close(db);
    fault_vfs_remove();
}

void test_save_db_all(void)
{
    int made = tmp_dir_make(g_root, sizeof g_root, "hm_db_");
    CHECK(made);
    if (!made) return;
    test_roundtrip();
    test_refused();
    test_bad_rows();
    test_players_and_text();
    test_upgrade();
    test_upgrade_from_2();
    test_tidy_and_damage();
    test_read_fails();
    test_import();
    test_save_with_player();
    test_world_db();
    test_unload_save_fails();
    test_retry_keeps_newest();
    test_close_while_failing();
    clean_up();
}
