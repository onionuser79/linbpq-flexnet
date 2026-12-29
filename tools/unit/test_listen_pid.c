/* v2.14 LISTEN -P: which PID does a monitored frame carry?
 *
 * Extracted verbatim from Moncode.c by tools/unit/extract.sh.
 */
#include <stdio.h>
#include <string.h>
#include <stddef.h>

typedef unsigned char UCHAR;
#define PFBIT 0x10  /* Moncode.c, tab-separated there so not extracted */

#include "extracted_listen_pid.inc"

static int failures = 0, checks = 0;
static void eq(int got, int want, const char * what)
{
    checks++;
    if (got != want)
    {
        failures++;
        printf("  FAIL: %s: got %d, want %d\n", what, got, want);
    }
}

/* Build dest + source + n digis, then ctl [pid] [info]. Returns length. */
static size_t frame(UCHAR * f, int ndigis, UCHAR ctl, int pid, int info)
{
    size_t off = 0;
    memset(f, 0x40, 100);
    for (int a = 0; a < 2 + ndigis; a++)
    {
        f[off + 6] = 0x60;
        off += 7;
    }
    f[off - 1] |= 1;
    f[off++] = ctl;
    if (pid >= 0)
        f[off++] = (UCHAR)pid;
    off += (size_t)info;
    return off;
}

int main(void)
{
    UCHAR f[128];
    size_t n;

    n = frame(f, 0, 0x00, 0xCE, 4);
    eq(MonFramePIDBytes(f, n), 0xCE, "I frame, PID CE");
    n = frame(f, 0, 0x10 | 0x22, 0xCF, 4);
    eq(MonFramePIDBytes(f, n), 0xCF, "I frame with P bit, PID CF");
    n = frame(f, 0, 0x03, 0xF0, 4);
    eq(MonFramePIDBytes(f, n), 0xF0, "UI frame, PID F0");
    n = frame(f, 0, 0x13, 0xCC, 0);
    eq(MonFramePIDBytes(f, n), 0xCC, "UI with P bit, no info");
    n = frame(f, 2, 0x00, 0xCE, 4);
    eq(MonFramePIDBytes(f, n), 0xCE, "2 digis");
    n = frame(f, 8, 0x00, 0xCE, 4);
    eq(MonFramePIDBytes(f, n), 0xCE, "8 digis");
    n = frame(f, 9, 0x00, 0xCE, 4);
    eq(MonFramePIDBytes(f, n), -1, "9 digis: corrupt");

    n = frame(f, 0, 0x01, -1, 0);
    eq(MonFramePIDBytes(f, n), -1, "RR: no PID");
    n = frame(f, 0, 0x2F, -1, 0);
    eq(MonFramePIDBytes(f, n), -1, "SABM: no PID");
    n = frame(f, 1, 0x63 | 0x10, -1, 0);
    eq(MonFramePIDBytes(f, n), -1, "UA via digi: no PID");

    n = frame(f, 0, 0x00, 0xCE, 0);
    eq(MonFramePIDBytes(f, n - 1), -1, "PID byte cut off");
    eq(MonFramePIDBytes(f, 10), -1, "shorter than two addresses");
    eq(MonFramePIDBytes(f, 0), -1, "empty");

    n = frame(f, 3, 0x00, 0xCE, 0);
    f[13] &= (UCHAR)~1;
    f[20] &= (UCHAR)~1;
    f[27] &= (UCHAR)~1;
    f[34] &= (UCHAR)~1;
    eq(MonFramePIDBytes(f, n), -1, "no end-of-address bit within length");

    f[0] = 1;
    eq(MonFramePIDBytes(f, 40), -1, "text line from a non-AX.25 driver");

    printf("test_listen_pid: %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
