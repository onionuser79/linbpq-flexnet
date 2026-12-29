/* v2.14 node registry: the report the node sends, the reply it reads,
 * and the directives it takes.
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdarg.h>

typedef int BOOL;
#define TRUE  1
#define FALSE 0

#include "extracted_registry.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}
static void streq(const char * got, const char * want, const char * what)
{
    checks++;
    if (strcmp(got, want) != 0)
    {
        failures++;
        printf("  FAIL: %s:\n    got  %s\n    want %s\n", what, got, want);
    }
}

static struct FlexRegReport sample(void)
{
    struct FlexRegReport r;
    memset(&r, 0, sizeof(r));
    strcpy(r.callsign, "NODEA-4");
    strcpy(r.alias, "NODEA");
    strcpy(r.flexnet_version, "2.14.0");
    strcpy(r.linbpq_version, "6.0.26.8");
    r.os = "linux";
    r.links_axudp = 3;
    r.links_kiss = 2;
    r.transit = TRUE;
    r.crossport = TRUE;
    r.destinations = 142;
    return r;
}

static void test_json(void)
{
    char out[1024];
    struct FlexRegReport r = sample();
    int n = flex_registry_json(&r, out, sizeof(out));
    streq(out, "{\"callsign\":\"NODEA-4\",\"alias\":\"NODEA\","
          "\"flexnet_version\":\"2.14.0\",\"linbpq_version\":\"6.0.26.8\","
          "\"os\":\"linux\",\"links\":{\"axudp\":3,\"kiss\":2},"
          "\"roles\":[\"transit\",\"crossport\"],\"destinations\":142}",
          "report without locator or info");
    ok(n == (int)strlen(out), "length returned");

    strcpy(r.locator, "JN45aa");
    strcpy(r.info, "Sysop \"Op\" \\ QTH\tX \xe8");
    r.transit = r.crossport = FALSE;
    r.l2transit = TRUE;
    flex_registry_json(&r, out, sizeof(out));
    ok(strstr(out, "\"roles\":[\"l2transit\"]") != NULL, "one role, no comma");
    ok(strstr(out, ",\"locator\":\"JN45aa\"") != NULL, "locator present");
    ok(strstr(out, ",\"info\":\"Sysop \\\"Op\\\" \\\\ QTH\\u0009X ?\"}") != NULL,
       "info escaped, high byte replaced");

    r.l2transit = FALSE;
    flex_registry_json(&r, out, sizeof(out));
    ok(strstr(out, "\"roles\":[]") != NULL, "no roles: empty list");

    ok(flex_registry_json(&r, out, 40) == -1, "too small: -1");
    ok(flex_registry_json(&r, out, 0 + 1) == -1, "cap 1: -1");
    r = sample();
    n = flex_registry_json(&r, out, sizeof(out));
    ok(flex_registry_json(&r, out, (size_t)n + 1) == n, "exact fit");
    ok(flex_registry_json(&r, out, (size_t)n) == -1, "one byte short");
}

static void test_reply(void)
{
    char latest[16];
    ok(flex_registry_parse_reply("HTTP/1.1 200 OK\r\nContent-Length: 19\r\n\r\n"
                                 "ok latest=2.15.0\n", latest, sizeof(latest)) == 200,
       "200");
    streq(latest, "2.15.0", "latest parsed");
    ok(flex_registry_parse_reply("HTTP/1.0 200 OK\r\n\r\nok", latest,
                                 sizeof(latest)) == 200, "no latest");
    streq(latest, "", "latest empty");
    ok(flex_registry_parse_reply("HTTP/1.1 429 Too Many\r\n\r\nslow down",
                                 latest, sizeof(latest)) == 429, "429");
    ok(flex_registry_parse_reply("HTTP/1.1 200 OK\r\n\r\nok latest=evil",
                                 latest, sizeof(latest)) == 200, "bad latest");
    streq(latest, "", "non-numeric latest ignored");
    ok(flex_registry_parse_reply("HTTP/1.1 200 OK\r\n\r\nok latest=2.",
                                 latest, sizeof(latest)) == 200, "trailing dot");
    streq(latest, "", "trailing dot ignored");
    flex_registry_parse_reply("HTTP/1.1 200 OK\r\n\r\nok latest=1234567890.1234567890",
                              latest, sizeof(latest));
    ok(strlen(latest) < sizeof(latest), "long latest bounded");
    ok(flex_registry_parse_reply("SSH-2.0", latest, sizeof(latest)) == -1, "not HTTP");
    ok(flex_registry_parse_reply("HTTP/1.1 2", latest, sizeof(latest)) == -1, "truncated");
    ok(flex_registry_parse_reply("", latest, sizeof(latest)) == -1, "empty");
    ok(flex_registry_parse_reply("HTTP/1.1 200 OK\r\nX: latest=9.9\r\n", latest,
                                 sizeof(latest)) == 200, "latest in header only");
    streq(latest, "", "header text not read as body");
}

static void test_version(void)
{
    ok(flex_version_cmp("2.15.0", "v2.14.0") > 0, "newer");
    ok(flex_version_cmp("2.14.0", "v2.14.0") == 0, "same, v ignored");
    ok(flex_version_cmp("2.9.2", "2.14.0") < 0, "numeric not lexical");
    ok(flex_version_cmp("2.14", "2.14.1") < 0, "shorter is older");
    ok(flex_version_cmp("3", "2.99.99") > 0, "major wins");
    ok(flex_version_cmp("2.x", "2.0") == 0, "garbage stops the compare");
}

static void test_locator(void)
{
    char l[8];
    flex_registry_locator("JN45AA", l, sizeof(l)); streq(l, "JN45aa", "6 chars");
    flex_registry_locator("jn45aa12", l, sizeof(l)); streq(l, "JN45aa", "8 cut to 6");
    flex_registry_locator("JN45", l, sizeof(l)); streq(l, "JN45", "4 chars");
    flex_registry_locator("JN45AA  ", l, sizeof(l)); streq(l, "JN45aa", "trailing blanks");
    flex_registry_locator("45.5:9.2", l, sizeof(l)); streq(l, "", "LAT:LON never sent");
    flex_registry_locator("ZZ45AA", l, sizeof(l)); streq(l, "", "field past R");
    flex_registry_locator("JN45ZA", l, sizeof(l)); streq(l, "", "subsquare past X");
    flex_registry_locator("JN45AAxx", l, sizeof(l)); streq(l, "", "8 chars, letters at 7-8");
    flex_registry_locator("JN4", l, sizeof(l)); streq(l, "", "3 chars");
    flex_registry_locator("", l, sizeof(l)); streq(l, "", "empty");
}

static void test_directives(void)
{
    char buf[81];
    ok(flex_parse_text_line("FLEXNETREGISTERINFO Sysop Op, QTH Somewhere\r\n",
                            "FLEXNETREGISTERINFO", buf, sizeof(buf)) == 1, "info line");
    streq(buf, "Sysop Op, QTH Somewhere", "info text trimmed");
    ok(flex_parse_text_line("  flexnetregisterinfo=x ; y  \n",
                            "FLEXNETREGISTERINFO", buf, sizeof(buf)) == 1, "lower, =");
    streq(buf, "x ; y", "semicolon kept inside text");
    ok(flex_parse_text_line("FLEXNETREGISTER YES", "FLEXNETREGISTERINFO",
                            buf, sizeof(buf)) == 0, "shorter keyword is not INFO");
    ok(flex_parse_text_line("FLEXNETREGISTERINFOX y", "FLEXNETREGISTERINFO",
                            buf, sizeof(buf)) == 0, "longer keyword is not INFO");
    char longline[200];
    memset(longline, 'a', sizeof(longline));
    memcpy(longline, "FLEXNETREGISTERINFO ", 20);
    longline[199] = '\0';
    flex_parse_text_line(longline, "FLEXNETREGISTERINFO", buf, sizeof(buf));
    ok(strlen(buf) == 80, "info cut at 80");
    ok(flex_parse_text_line("FLEXNETREGISTERINFO\n", "FLEXNETREGISTERINFO",
                            buf, sizeof(buf)) == 0, "no value: not taken");

    ok(flex_registry_host_ok("gw.example.net"), "host name");
    ok(flex_registry_host_ok("44.1.2.3"), "IPv4 literal");
    ok(!flex_registry_host_ok(""), "empty host");
    ok(!flex_registry_host_ok("a b"), "blank in host");
    ok(!flex_registry_host_ok("x\r\nEvil: 1"), "header injection");
    ok(!flex_registry_host_ok("host:8080"), "port not accepted");
}

int main(void)
{
    test_json();
    test_reply();
    test_version();
    test_locator();
    test_directives();
    printf("test_registry: %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
