/* Debug-trace rotation (FLEXNETLOGSIZE / FLEXNETLOGKEEP).
 *
 * Built for POSIX and, by run_logrotate.sh with WIN_HOST, cross-compiled
 * for Windows, where an open file cannot be renamed and rename() refuses
 * an existing target -- the two reasons rotation closes first and goes
 * through flex_replace_file().
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#ifdef WIN32
#include <windows.h>
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define MKDIR(p) mkdir((p), 0700)
#endif
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "extracted_logrotate.inc"

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); failures++; } \
    else printf("ok:   %s\n", msg); } while (0)

static long file_size(const char * path)
{
    FILE * fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -1; }
    long n = ftell(fp);
    fclose(fp);
    return n;
}

static int file_has(const char * path, const char * needle)
{
    char buf[4096] = {0};
    FILE * fp = fopen(path, "rb");
    if (!fp) return 0;
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';
    return strstr(buf, needle) != NULL;
}

static void put(struct FLEX_LOGFILE * lf, const char * text)
{
    flex_logfile_account(lf, flex_logfile_line(lf->fp, "%s", text));
}

/* 100-byte payload lines: 9 stamp + 90 + newline. */
static const char * LINE90 =
    "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";

static void cleanup(const char * path)
{
    char p[300];
    remove(path);
    for (int k = 1; k <= 4; k++) {
        snprintf(p, sizeof(p), "%s.%d", path, k);
        remove(p);
    }
}

static void test_open_and_count(void)
{
    const char * path = "lr_open.log";
    cleanup(path);
    struct FLEX_LOGFILE lf = { path, NULL, 0, 0, 2 };
    CHECK(flex_logfile_open(&lf, "ab", "start") == 0, "open creates the trace");
    put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(lf.written == file_size(path), "byte count matches the file");
    fclose(lf.fp);
    CHECK(file_has(path, "LOG-OPEN 20"), "first line carries the date");
    CHECK(file_has(path, "(start)"), "first line says why it opened");

    lf.fp = NULL;
    long before = file_size(path);
    CHECK(flex_logfile_open(&lf, "ab", "start") == 0, "reopen appends");
    fflush(lf.fp);
    CHECK(lf.written == file_size(path) && lf.written > before,
          "reopen counts the existing content");
    fclose(lf.fp);
    cleanup(path);
}

static void test_rotation_keeps_n(void)
{
    const char * path = "lr_rot.log";
    cleanup(path);
    struct FLEX_LOGFILE lf = { path, NULL, 0, 1000, 2 };
    CHECK(flex_logfile_open(&lf, "ab", "start") == 0, "open");
    for (int i = 0; i < 9; i++) put(&lf, LINE90);
    CHECK(file_size("lr_rot.log.1") < 0, "below the limit: no rotation");
    put(&lf, LINE90);
    put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(file_size("lr_rot.log.1") >= 1000, "at the limit: old trace is .1");
    CHECK(file_has(path, "(rotated)"), "new trace opens with a rotated stamp");
    CHECK(file_size(path) < 1000, "new trace is small");

    for (int r = 0; r < 4; r++)
        for (int i = 0; i < 11; i++) put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(file_size("lr_rot.log.2") >= 1000, "second generation kept as .2");
    CHECK(file_size("lr_rot.log.3") < 0, "keep=2: no .3");
    CHECK(file_size(path) <= 1000 + 100, "live trace stays bounded");
    fclose(lf.fp);
    cleanup(path);
}

static void test_keep_one(void)
{
    const char * path = "lr_k1.log";
    cleanup(path);
    struct FLEX_LOGFILE lf = { path, NULL, 0, 500, 1 };
    CHECK(flex_logfile_open(&lf, "ab", "start") == 0, "open");
    for (int i = 0; i < 30; i++) put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(file_size("lr_k1.log.1") >= 500, "keep=1: .1 present");
    CHECK(file_size("lr_k1.log.2") < 0, "keep=1: no .2");
    fclose(lf.fp);
    cleanup(path);
}

static void test_limit_zero_never(void)
{
    const char * path = "lr_off.log";
    cleanup(path);
    struct FLEX_LOGFILE lf = { path, NULL, 0, 0, 2 };
    CHECK(flex_logfile_open(&lf, "ab", "start") == 0, "open");
    for (int i = 0; i < 50; i++) put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(file_size("lr_off.log.1") < 0, "limit 0: never rotates");
    CHECK(file_size(path) > 5000, "limit 0: grows");
    fclose(lf.fp);
    cleanup(path);
}

#ifndef WIN32
/* logrotate copytruncate: the file shrinks behind the open stream. */
static void test_external_truncate(void)
{
    const char * path = "lr_trunc.log";
    cleanup(path);
    struct FLEX_LOGFILE lf = { path, NULL, 0, 1000, 2 };
    CHECK(flex_logfile_open(&lf, "ab", "start") == 0, "open");
    for (int i = 0; i < 8; i++) put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(truncate(path, 0) == 0, "external truncate");
    put(&lf, LINE90);
    put(&lf, LINE90);
    put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(file_size("lr_trunc.log.1") < 0, "truncated file is not rotated early");
    CHECK(lf.written == file_size(path), "count re-synced from the file");
    fclose(lf.fp);
    cleanup(path);
}
#endif

/* .1 is a directory: the shift fails, the trace is truncated instead. */
static void test_rotate_failure_truncates(void)
{
    const char * path = "lr_fail.log";
    cleanup(path);
    remove("lr_fail.log.1");
#ifdef WIN32
    _rmdir("lr_fail.log.1");
#else
    rmdir("lr_fail.log.1");
#endif
    CHECK(MKDIR("lr_fail.log.1") == 0, "block .1 with a directory");
    struct FLEX_LOGFILE lf = { path, NULL, 0, 500, 1 };
    CHECK(flex_logfile_open(&lf, "ab", "start") == 0, "open");
    for (int i = 0; i < 6; i++) put(&lf, LINE90);
    fflush(lf.fp);
    CHECK(lf.fp != NULL, "still logging after a failed rotation");
    CHECK(file_size(path) < 500, "failed rotation truncates");
    CHECK(file_has(path, "LOG-ROTATE-FAILED"), "failure is logged");
    fclose(lf.fp);
    remove(path);
#ifdef WIN32
    _rmdir("lr_fail.log.1");
#else
    rmdir("lr_fail.log.1");
#endif
}

int main(void)
{
    test_open_and_count();
    test_rotation_keeps_n();
    test_keep_one();
    test_limit_zero_never();
#ifndef WIN32
    test_external_truncate();
#endif
    test_rotate_failure_truncates();
    printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
