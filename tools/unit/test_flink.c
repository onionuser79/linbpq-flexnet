/* v2.13: FLINK (FlexNet links at runtime) and the table-size directives.
 *
 * Pins the pure pieces: the FLINK argument parser — including the trap
 * that a host name starting with F is not an option word — callsign
 * validation, and how a directive's value becomes a table size (clamped,
 * per-neighbour tables never larger than the destination table).
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef int BOOL;
#define TRUE  1
#define FALSE 0

#include "extracted_flink_types.inc"
static int g_cfg_max_sessions = 0;
static int g_cfg_max_dests    = 0;
static int g_cfg_max_routes   = 0;
static int g_cfg_max_circuits = 0;
#include "extracted_flink.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}

static int P(const char * t, struct FLEX_FLINK_ARGS * a)
{
    const char * err = NULL;
    int rc = flex_flink_parse(t, a, &err);
    if (rc != 0 && !err) { failures++; printf("  FAIL: no reason for '%s'\n", t); }
    return rc;
}

static void test_list(void)
{
    struct FLEX_FLINK_ARGS a;
    ok(P("", &a) == 0 && a.verb == FLEX_FLINK_LIST, "empty = list");
    ok(P(NULL, &a) == 0 && a.verb == FLEX_FLINK_LIST, "NULL tail = list");
    ok(P("\r", &a) == 0 && a.verb == FLEX_FLINK_LIST, "bare CR = list");
    ok(P("list", &a) == 0 && a.verb == FLEX_FLINK_LIST, "LIST any case");
    ok(P("LIST x", &a) != 0, "LIST takes no argument");
    ok(P("FOO 2 NODEB", &a) != 0, "unknown subcommand");
}

static void test_add(void)
{
    struct FLEX_FLINK_ARGS a;
    ok(P("ADD 2 nodeb-2 192.0.2.10 10093\r", &a) == 0 &&
       a.verb == FLEX_FLINK_ADD && a.port == 2 &&
       strcmp(a.call, "NODEB-2") == 0 && strcmp(a.host, "192.0.2.10") == 0 &&
       a.udp == 10093 && !a.have_opts && a.opts == 0 && !a.keep,
       "ADD with address, call upper-cased");
    ok(P("add 2 NODEB F+ 192.0.2.10 10093 keep", &a) == 0 &&
       a.have_opts && a.opts == FLEX_LOPT_PENALTY && a.keep &&
       a.udp == 10093, "options and KEEP");
    ok(P("ADD 2 NODEB KEEP F>) host.example 93", &a) == 0 &&
       a.opts == (FLEX_LOPT_NO_NBR | FLEX_LOPT_NO_BEHIND | FLEX_LOPT_HIDDEN) &&
       strcmp(a.host, "host.example") == 0 && a.udp == 93,
       "words in any order");
    ok(P("ADD 2 NODEB fw.example.net 10093", &a) == 0 && !a.have_opts &&
       strcmp(a.host, "fw.example.net") == 0,
       "host starting with F is a host, not options");
    ok(P("ADD 2 NODEB F 1.2.3.4 1", &a) == 0 && a.have_opts && a.opts == 0,
       "bare F = default options");
    ok(P("ADD 5 NODEC F!", &a) == 0 && a.port == 5 && !a.host[0] &&
       a.opts == FLEX_LOPT_NO_BEHIND, "no address (KISS / existing MAP)");
    ok(P("ADD 2 NODEB-0 F", &a) == 0 && strcmp(a.call, "NODEB") == 0,
       "SSID 0 written as ConvFromAX25 prints it");
    ok(P("ADD 2 NODEB 1.2.3.4", &a) != 0, "host without UDP port");
    ok(P("ADD 2 NODEB 1.2.3.4 0", &a) != 0, "UDP port 0");
    ok(P("ADD 2 NODEB 1.2.3.4 65536", &a) != 0, "UDP port > 65535");
    ok(P("ADD 2 NODEB 1.2.3.4 10x", &a) != 0, "UDP port not a number");
    ok(P("ADD 2 NODEB F+ F-", &a) != 0, "options twice");
    ok(P("ADD 2 NODEB KEEP KEEP", &a) != 0, "KEEP twice");
    ok(P("ADD 2 NODEB a 1 b 2", &a) != 0, "two addresses");
    ok(P("ADD 0 NODEB", &a) != 0, "port 0");
    ok(P("ADD 64 NODEB", &a) != 0, "port 64");
    ok(P("ADD x NODEB", &a) != 0, "port not a number");
    ok(P("ADD 2", &a) != 0, "callsign missing");
    ok(P("ADD 2 NODEBCD", &a) != 0, "base over 6 characters");
    ok(P("ADD 2 NODEB-16", &a) != 0, "SSID 16");
    ok(P("ADD 2 NODEB-", &a) != 0, "dangling dash");
    ok(P("ADD 2 -1", &a) != 0, "no base");
    ok(P("ADD 2 NO/EB", &a) != 0, "punctuation in call");
}

static void test_del(void)
{
    struct FLEX_FLINK_ARGS a;
    ok(P("DEL 3 nodec-1", &a) == 0 && a.verb == FLEX_FLINK_DEL &&
       a.port == 3 && strcmp(a.call, "NODEC-1") == 0, "DEL");
    ok(P("d 3 NODEC", &a) == 0 && a.verb == FLEX_FLINK_DEL, "D abbreviation");
    ok(P("DEL 3 NODEC F", &a) != 0, "DEL takes nothing more");
    ok(P("DEL 3", &a) != 0, "DEL without call");
}

static void test_size_value(void)
{
    int v = -1;
    ok(flex_size_value("500", 100, 20000, &v) == 0 && v == 500, "in range");
    ok(flex_size_value("500 ; comment", 100, 20000, &v) == 0 && v == 500,
       "trailing comment");
    ok(flex_size_value("500\r\n", 100, 20000, &v) == 0 && v == 500, "CRLF");
    ok(flex_size_value("10", 100, 20000, &v) == 1 && v == 100, "clamped up");
    ok(flex_size_value("99999", 100, 20000, &v) == 1 && v == 20000,
       "clamped down");
    ok(flex_size_value("-5", 1, 64, &v) == 1 && v == 1, "negative");
    v = 7;
    ok(flex_size_value("abc", 1, 64, &v) == -1 && v == 7, "not a number kept");
    ok(flex_size_value("12x", 1, 64, &v) == -1 && v == 7, "junk after number");
    ok(flex_size_value("", 1, 64, &v) == -1, "empty");
}

static void test_sizes(void)
{
    int ns, nd, nr, nc;
    flex_tables_sizes(&ns, &nd, &nr, &nc);
    ok(ns == 8 && nd == 2000 && nr == 256 && nc == 128,
       "no directives = the v2.12 sizes");
    g_cfg_max_sessions = 16; g_cfg_max_dests = 5000;
    g_cfg_max_routes = 1000; g_cfg_max_circuits = 512;
    flex_tables_sizes(&ns, &nd, &nr, &nc);
    ok(ns == 16 && nd == 5000 && nr == 1000 && nc == 512, "directives used");
    g_cfg_max_dests = 500; g_cfg_max_routes = 1000;
    flex_tables_sizes(&ns, &nd, &nr, &nc);
    ok(nd == 500 && nr == 500, "routes per link never above destinations");
    g_cfg_max_dests = 0; g_cfg_max_routes = 4000;
    flex_tables_sizes(&ns, &nd, &nr, &nc);
    ok(nd == FLEXNET_DEF_DESTS && nr == FLEXNET_DEF_DESTS,
       "routes capped by the default destination table too");
    ok(FLEXNET_MIN_ROUTES <= FLEXNET_MIN_DESTS &&
       FLEXNET_DEF_SESSIONS <= FLEXNET_CAP_SESSIONS &&
       FLEXNET_DEF_DESTS <= FLEXNET_CAP_DESTS &&
       FLEXNET_DEF_CIRCUITS <= FLEXNET_CAP_CIRCUITS, "limits consistent");
}

int main(void)
{
    test_list();
    test_add();
    test_del();
    test_size_value();
    test_sizes();
    printf("%s: %d checks, %d failures\n",
           failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
