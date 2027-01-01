/* v2.15.1 FLEXNETL2FRAMELEN: keep a whole I-frame within the cap.
 *
 * 2027-01-01, IQ2LB -> IW2OHX-4 9k6: a reply on the 3-digi FlexNet chain
 * IW2OHX-4,IW2OHX-14,IW2OHX-13 was 37 header + 236 info = 273 bytes and
 * byte 273 arrived as NUL (`6 WAMPES` read `6 WAM ES`). Frames of 272
 * bytes or less always passed.
 *
 * FlexNet_L2InfoCap() and L2CapFrameLen() are extracted verbatim from
 * FlexNetCode.c / L2Code.c by tools/unit/extract.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char  UCHAR;
typedef unsigned short USHORT;

struct DATAMESSAGE
{
    struct DATAMESSAGE * CHAIN;
    UCHAR  PORT;
    USHORT LENGTH;
    UCHAR  PID;
    UCHAR  L2DATA[256];
};
#define MSGHDDRLEN (USHORT)(sizeof(void *) + sizeof(UCHAR) + sizeof(USHORT))

struct _LINKTABLE
{
    UCHAR  DIGIS[56];
    void * TX_Q;
};

static int g_flexnet_l2_framelen;
static int splits, no_buffers;

static void FlexNet_NoteL2FrameSplit(void) { splits++; }
static struct DATAMESSAGE * GetBuff(void)
{
    if (no_buffers) return NULL;
    return calloc(1, sizeof(struct DATAMESSAGE));
}

#include "extracted_l2_framelen.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}

static void set_digis(struct _LINKTABLE * l, int n)
{
    memset(l->DIGIS, 0, sizeof(l->DIGIS));
    for (int i = 0; i < n; i++)
        memcpy(&l->DIGIS[i * 7], "\x92\xAE\x64\x9E\x90\xB0\x60", 7);
}

static struct DATAMESSAGE * msg(int pid, int len)
{
    struct DATAMESSAGE * m = calloc(1, sizeof(*m));
    if (!m) { perror("calloc"); exit(2); }
    m->PID = (UCHAR)pid;
    m->PORT = 4;
    for (int i = 0; i < len; i++) m->L2DATA[i] = (UCHAR)('A' + i % 26);
    m->LENGTH = (USHORT)(len + MSGHDDRLEN + 1);
    return m;
}

static int info_len(const struct DATAMESSAGE * m)
{
    return m->LENGTH - (MSGHDDRLEN + 1);
}

static void test_cap(void)
{
    struct _LINKTABLE l;
    g_flexnet_l2_framelen = FLEXNET_L2_FRAMELEN_DEFAULT;

    set_digis(&l, 0); ok(FlexNet_L2InfoCap(&l) == 0, "0 digis: no cap (256 fits)");
    set_digis(&l, 2); ok(FlexNet_L2InfoCap(&l) == 242, "2 digis: 242 (>236, no change)");
    set_digis(&l, 3); ok(FlexNet_L2InfoCap(&l) == 235, "3 digis: 235 -> 272 bytes");
    set_digis(&l, 8); ok(FlexNet_L2InfoCap(&l) == 200, "8 digis: 200");

    g_flexnet_l2_framelen = 0;
    ok(FlexNet_L2InfoCap(&l) == 0, "FLEXNETL2FRAMELEN 0: off");
    g_flexnet_l2_framelen = 80;
    ok(FlexNet_L2InfoCap(&l) == FLEXNET_L2_INFO_FLOOR, "tiny cap floors");
    g_flexnet_l2_framelen = 330;
    ok(FlexNet_L2InfoCap(&l) == 0, "330 with 8 digis: 258 -> no cap");
    ok(FlexNet_L2InfoCap(NULL) == 0, "NULL link");
}

static void test_split(void)
{
    struct _LINKTABLE l;
    g_flexnet_l2_framelen = FLEXNET_L2_FRAMELEN_DEFAULT;
    set_digis(&l, 3);

    /* The live case: 236-byte F0 frame, 3 digis. */
    struct DATAMESSAGE * next = msg(0xF0, 10);
    l.TX_Q = next;
    struct DATAMESSAGE * m = msg(0xF0, 236);
    splits = 0;
    L2CapFrameLen(&l, m);
    struct DATAMESSAGE * t = l.TX_Q;
    ok(info_len(m) == 235, "head cut to 235");
    ok(t != next && t->CHAIN == next, "tail queued ahead of the next frame");
    ok(info_len(t) == 1 && t->L2DATA[0] == (UCHAR)('A' + 235 % 26),
       "tail carries byte 236");
    ok(t->PID == 0xF0 && t->PORT == 4, "tail keeps PID and port");
    ok(14 + 7 * 3 + 2 + info_len(m) == 272, "head frame = 272 bytes");
    ok(splits == 1, "split counted");
    free(t); free(m); free(next);

    /* At the cap: untouched. */
    l.TX_Q = NULL;
    m = msg(0xF0, 235);
    L2CapFrameLen(&l, m);
    ok(info_len(m) == 235 && l.TX_Q == NULL, "235 bytes: untouched");
    free(m);

    /* NET/ROM (CF) and FlexNet (CE) are L3 units: never cut. */
    m = msg(0xCF, 236);
    L2CapFrameLen(&l, m);
    ok(info_len(m) == 236 && l.TX_Q == NULL, "PID CF: untouched");
    free(m);
    m = msg(0xCE, 236);
    L2CapFrameLen(&l, m);
    ok(info_len(m) == 236 && l.TX_Q == NULL, "PID CE: untouched");
    free(m);

    /* 2 digis: 236 fits (266 bytes). */
    set_digis(&l, 2);
    m = msg(0xF0, 236);
    L2CapFrameLen(&l, m);
    ok(info_len(m) == 236 && l.TX_Q == NULL, "2 digis: untouched");
    free(m);

    /* 8 digis, full 256: 200 + 56. */
    set_digis(&l, 8);
    m = msg(0xF0, 256);
    L2CapFrameLen(&l, m);
    t = l.TX_Q;
    ok(info_len(m) == 200 && t && info_len(t) == 56, "8 digis: 200 + 56");
    ok(t &&
       t->L2DATA[0] == (UCHAR)('A' + 200 % 26), "tail starts at byte 200");
    free(t); free(m); l.TX_Q = NULL;

    /* No buffer: send whole rather than lose data. */
    set_digis(&l, 3);
    no_buffers = 1;
    m = msg(0xF0, 236);
    L2CapFrameLen(&l, m);
    ok(info_len(m) == 236 && l.TX_Q == NULL, "no buffer: frame kept whole");
    no_buffers = 0;
    free(m);

    /* Cap off. */
    g_flexnet_l2_framelen = 0;
    m = msg(0xF0, 236);
    L2CapFrameLen(&l, m);
    ok(info_len(m) == 236 && l.TX_Q == NULL, "cap off: untouched");
    free(m);
}

int main(void)
{
    test_cap();
    test_split();
    printf("test_l2_framelen: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
