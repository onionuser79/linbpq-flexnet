"""flexnet-registry — the public list of linbpq-flexnet nodes.

Nodes with FLEXNETREGISTER YES post one small JSON report a day to
/flexnet/register. This service validates it, keeps one row per callsign
in SQLite and renders the list at /flexnet/ and /flexnet/nodes.json.

Runs on 127.0.0.1 behind Apache, which maps /flexnet/ here (see
apache-flexnet.conf). Configuration, all optional, by environment:

  REGISTRY_DB           SQLite file            (default ./registry.db)
  REGISTRY_LATEST_FILE  file holding the current release, e.g. "2.14.0"
                        (default ./latest.txt); its value is returned to
                        nodes as "ok latest=<version>"
  REGISTRY_CONTACT_HTML HTML for the removal contact on the privacy note
"""

from __future__ import annotations

import html
import json
import os
import re
import sqlite3
import time
from contextlib import closing
from pathlib import Path

from fastapi import FastAPI, Request
from fastapi.responses import HTMLResponse, JSONResponse, PlainTextResponse

DB_PATH = Path(os.environ.get("REGISTRY_DB", "registry.db"))
LATEST_FILE = Path(os.environ.get("REGISTRY_LATEST_FILE", "latest.txt"))
CONTACT_HTML = os.environ.get(
    "REGISTRY_CONTACT_HTML",
    'open an issue at <a href="https://github.com/onionuser79/linbpq-flexnet/issues">'
    "github.com/onionuser79/linbpq-flexnet</a>, or send a packet message to "
    "the maintainer's BBS",
)

MAX_BODY = 2048
PER_CALL_SECONDS = 3600
PER_IP_PER_DAY = 50
GREY_AFTER = 30 * 86400
DELETE_AFTER = 90 * 86400
DAY = 86400

CALL_RE = re.compile(r"^[A-Z0-9]{3,6}(-([0-9]|1[0-5]))?$")
ALIAS_RE = re.compile(r"^[A-Z0-9#_-]{0,6}$")
VERSION_RE = re.compile(r"^[0-9]{1,3}(\.[0-9]{1,4}){0,3}$")
LOCATOR_RE = re.compile(r"^[A-R]{2}[0-9]{2}([a-x]{2})?$")
ROLES = ("transit", "l2transit", "crossport")
OSES = ("linux", "windows")

app = FastAPI(title="flexnet-registry", docs_url=None, redoc_url=None,
              openapi_url=None)


# ── storage ──────────────────────────────────────────────────────────────

def db() -> sqlite3.Connection:
    con = sqlite3.connect(DB_PATH, timeout=10)
    con.row_factory = sqlite3.Row
    con.execute("""CREATE TABLE IF NOT EXISTS nodes (
        callsign TEXT PRIMARY KEY, alias TEXT, flexnet_version TEXT,
        linbpq_version TEXT, os TEXT, links_axudp INTEGER, links_kiss INTEGER,
        roles TEXT, destinations INTEGER, locator TEXT, info TEXT,
        first_seen INTEGER, last_seen INTEGER, reports INTEGER, ip TEXT)""")
    con.execute("""CREATE TABLE IF NOT EXISTS hits (
        ip TEXT, ts INTEGER)""")
    con.execute("CREATE INDEX IF NOT EXISTS hits_ip ON hits (ip, ts)")
    return con


def expire(con: sqlite3.Connection, now: int) -> None:
    con.execute("DELETE FROM nodes WHERE last_seen < ?", (now - DELETE_AFTER,))
    con.execute("DELETE FROM hits WHERE ts < ?", (now - DAY,))


def latest_release() -> str:
    try:
        v = LATEST_FILE.read_text(encoding="ascii").strip().lstrip("v")
    except OSError:
        return ""
    return v if VERSION_RE.match(v) else ""


# ── validation ───────────────────────────────────────────────────────────

class Invalid(ValueError):
    pass


def _int(d: dict, key: str, hi: int) -> int:
    v = d.get(key, 0)
    if not isinstance(v, int) or isinstance(v, bool) or not 0 <= v <= hi:
        raise Invalid(key)
    return v


def _text(d: dict, key: str, pattern: re.Pattern, required: bool = True) -> str:
    v = d.get(key, "")
    if not isinstance(v, str) or (required and not v) or (v and not pattern.match(v)):
        raise Invalid(key)
    return v


def validate(raw: bytes) -> dict:
    """The report as a row, or Invalid naming the first bad field."""
    try:
        d = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as e:
        raise Invalid("json") from e
    if not isinstance(d, dict):
        raise Invalid("json")

    call = d.get("callsign", "")
    if isinstance(call, str):
        call = call.upper()
    d["callsign"] = call
    row = {
        "callsign": _text(d, "callsign", CALL_RE),
        "alias": _text(d, "alias", ALIAS_RE, required=False),
        "flexnet_version": _text(d, "flexnet_version", VERSION_RE),
        "linbpq_version": _text(d, "linbpq_version", VERSION_RE),
        "locator": _text(d, "locator", LOCATOR_RE, required=False),
    }
    if d.get("os") not in OSES:
        raise Invalid("os")
    row["os"] = d["os"]

    links = d.get("links", {})
    if not isinstance(links, dict):
        raise Invalid("links")
    row["links_axudp"] = _int(links, "axudp", 999)
    row["links_kiss"] = _int(links, "kiss", 999)
    row["destinations"] = _int(d, "destinations", 100000)

    roles = d.get("roles", [])
    if not isinstance(roles, list) or any(r not in ROLES for r in roles):
        raise Invalid("roles")
    row["roles"] = ",".join(r for r in ROLES if r in roles)

    info = d.get("info", "")
    if (not isinstance(info, str) or len(info) > 80
            or any(ord(c) < 0x20 or ord(c) == 0x7F for c in info)):
        raise Invalid("info")
    row["info"] = info
    return row


def client_ip(request: Request) -> str:
    # Only Apache can reach this port; mod_proxy appends the client last.
    xff = request.headers.get("x-forwarded-for", "")
    if xff:
        return xff.split(",")[-1].strip()
    return request.client.host if request.client else ""


# ── endpoints ────────────────────────────────────────────────────────────

@app.post("/register")
async def register(request: Request) -> PlainTextResponse:
    now = int(time.time())
    ip = client_ip(request)
    raw = await request.body()

    with closing(db()) as con, con:
        expire(con, now)
        n = con.execute("SELECT COUNT(*) FROM hits WHERE ip = ? AND ts >= ?",
                        (ip, now - DAY)).fetchone()[0]
        con.execute("INSERT INTO hits (ip, ts) VALUES (?, ?)", (ip, now))
        if n >= PER_IP_PER_DAY:
            return PlainTextResponse("too many reports from this address\n",
                                     status_code=429)
        if len(raw) > MAX_BODY:
            return PlainTextResponse("report too large\n", status_code=413)
        try:
            row = validate(raw)
        except Invalid as e:
            return PlainTextResponse(f"invalid field: {e}\n", status_code=400)

        prev = con.execute("""SELECT last_seen, flexnet_version, linbpq_version
                              FROM nodes WHERE callsign = ?""",
                           (row["callsign"],)).fetchone()
        # A node restarted on a new build reports once, 120 s after start, and
        # then not for a day: refusing that report would list the old version
        # until tomorrow. The per-IP limit still caps a client that flips it.
        upgraded = prev and (
            prev["flexnet_version"] != row["flexnet_version"]
            or prev["linbpq_version"] != row["linbpq_version"])
        if prev and not upgraded and now - prev["last_seen"] < PER_CALL_SECONDS:
            return PlainTextResponse("already reported this hour\n",
                                     status_code=429)

        con.execute("""INSERT INTO nodes (callsign, alias, flexnet_version,
            linbpq_version, os, links_axudp, links_kiss, roles, destinations,
            locator, info, first_seen, last_seen, reports, ip)
            VALUES (:callsign, :alias, :flexnet_version, :linbpq_version, :os,
                    :links_axudp, :links_kiss, :roles, :destinations, :locator,
                    :info, :now, :now, 1, :ip)
            ON CONFLICT(callsign) DO UPDATE SET alias = excluded.alias,
              flexnet_version = excluded.flexnet_version,
              linbpq_version = excluded.linbpq_version, os = excluded.os,
              links_axudp = excluded.links_axudp, links_kiss = excluded.links_kiss,
              roles = excluded.roles, destinations = excluded.destinations,
              locator = excluded.locator, info = excluded.info,
              last_seen = excluded.last_seen, reports = nodes.reports + 1,
              ip = excluded.ip""", {**row, "now": now, "ip": ip})

    latest = latest_release()
    return PlainTextResponse(f"ok latest={latest}\n" if latest else "ok\n")


def public_rows(now: int) -> list[dict]:
    with closing(db()) as con, con:
        expire(con, now)
        rows = con.execute("""SELECT callsign, alias, flexnet_version,
            linbpq_version, os, links_axudp, links_kiss, roles, destinations,
            locator, info, first_seen, last_seen FROM nodes
            ORDER BY last_seen DESC""").fetchall()
    out = []
    for r in rows:
        d = dict(r)
        d["roles"] = [x for x in d["roles"].split(",") if x]
        d["links"] = {"axudp": d.pop("links_axudp"), "kiss": d.pop("links_kiss")}
        d["stale"] = now - d["last_seen"] > GREY_AFTER
        out.append(d)
    return out


@app.get("/nodes.json")
def nodes_json() -> JSONResponse:
    now = int(time.time())
    return JSONResponse({"generated": now, "latest": latest_release(),
                         "nodes": public_rows(now)},
                        headers={"Access-Control-Allow-Origin": "*",
                                 "Cache-Control": "max-age=300"})


def _ver_tuple(v: str) -> tuple:
    return tuple(int(x) for x in v.split(".")) if VERSION_RE.match(v) else ()


def _ago(now: int, t: int) -> str:
    s = max(0, now - t)
    if s < 3600:
        return f"{s // 60} min ago"
    if s < 2 * DAY:
        return f"{s // 3600} h ago"
    return f"{s // DAY} days ago"


@app.get("/", response_class=HTMLResponse)
def page() -> HTMLResponse:
    now = int(time.time())
    rows = public_rows(now)
    latest = latest_release()
    e = html.escape
    body = []
    for r in rows:
        old = bool(latest) and _ver_tuple(r["flexnet_version"]) < _ver_tuple(latest)
        cls = ' class="stale"' if r["stale"] else ""
        ver = e(r["flexnet_version"]) + (' <span class="old">update</span>' if old else "")
        links = f'{r["links"]["axudp"]} AXUDP' + (
            f', {r["links"]["kiss"]} KISS' if r["links"]["kiss"] else "")
        body.append(
            f"<tr{cls}><td class=call>{e(r['callsign'])}</td><td>{e(r['alias'])}</td>"
            f"<td>{ver}</td><td>{e(r['linbpq_version'])}</td><td>{e(r['os'])}</td>"
            f"<td>{links}</td><td>{e(', '.join(r['roles']))}</td>"
            f"<td class=num>{r['destinations']}</td><td>{e(r['locator'])}</td>"
            f"<td>{e(r['info'])}</td><td>{_ago(now, r['last_seen'])}</td></tr>")
    table = "\n".join(body) or (
        '<tr><td colspan=11 class=empty>No node has reported yet.</td></tr>')
    current = f"Current release: <b>{e(latest)}</b>. " if latest else ""
    doc = PAGE.format(count=len(rows), table=table, current=current,
                      contact=CONTACT_HTML)
    return HTMLResponse(doc, headers={"Cache-Control": "max-age=300"})


PAGE = """<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>linbpq-flexnet nodes</title>
<style>
:root {{ --bg:#0a0e14; --card:#141c26; --border:#1e2d3d; --text:#e0e8f0;
  --muted:#7a8fa6; --cyan:#00e5ff; --amber:#ffb300; --green:#39ff14; }}
body {{ background:var(--bg); color:var(--text); margin:0;
  font:15px/1.5 system-ui,-apple-system,"Segoe UI",sans-serif; }}
main {{ max-width:1200px; margin:0 auto; padding:24px 16px 48px; }}
h1 {{ font-size:24px; margin:0 0 4px; color:var(--cyan); }}
h2 {{ font-size:18px; margin:32px 0 8px; color:var(--cyan); }}
p {{ color:var(--muted); max-width:75ch; }}
a {{ color:var(--cyan); }}
.wrap {{ overflow-x:auto; background:var(--card); border:1px solid var(--border);
  border-radius:8px; }}
table {{ border-collapse:collapse; width:100%; font-size:14px; }}
th, td {{ padding:7px 10px; text-align:left; border-bottom:1px solid var(--border);
  white-space:nowrap; }}
th {{ color:var(--muted); font-weight:600; position:sticky; top:0; background:var(--card); }}
td.call {{ font-family:ui-monospace,Menlo,Consolas,monospace; color:var(--green); }}
td.num {{ text-align:right; font-variant-numeric:tabular-nums; }}
td.empty {{ color:var(--muted); text-align:center; padding:24px; }}
tr.stale td {{ opacity:.45; }}
.old {{ color:var(--amber); font-size:12px; border:1px solid var(--amber);
  border-radius:4px; padding:0 4px; margin-left:4px; }}
code {{ font-family:ui-monospace,Menlo,Consolas,monospace; color:var(--text); }}
</style></head><body><main>
<h1>linbpq-flexnet nodes</h1>
<p>Packet nodes running <a href="https://github.com/onionuser79/linbpq-flexnet">linbpq-flexnet</a>
(FlexNet routing for LinBPQ) whose sysops chose to be listed. {count} listed.
{current}Grey rows have not reported for 30 days. Also as
<a href="nodes.json">nodes.json</a>.</p>
<div class="wrap"><table>
<thead><tr><th>Callsign</th><th>Alias</th><th>FlexNet</th><th>LinBPQ</th><th>OS</th>
<th>Links</th><th>Roles</th><th>Dests</th><th>Locator</th><th>Info</th><th>Last report</th></tr></thead>
<tbody>
{table}
</tbody></table></div>

<h2>How to be listed</h2>
<p>Add <code>FLEXNETREGISTER YES</code> to <code>bpq32.cfg</code> (linbpq-flexnet 2.14.0 or
later) and restart the node. Optionally add <code>FLEXNETREGISTERINFO</code> with a line of
text for this page (up to 80 characters). The node reports 2 minutes after start-up and then
about once a day.</p>

<h2>Privacy</h2>
<p>A callsign identifies a licensed person, so this list keeps only what a sysop chooses to
send, and only about the node: its callsign and alias, the linbpq-flexnet and LinBPQ versions,
the operating system, how many FlexNet links it has, its routing roles, the size of its
destination table, and the locator and info text if the sysop set them. Nothing about users,
traffic, heard stations or neighbours is sent or stored.</p>
<p>The address a report comes from is stored only to limit how often it may report; it is
never shown, and it is deleted with the row. A node that stops reporting is greyed out after
30 days and deleted after 90. To stop being listed, set <code>FLEXNETREGISTER NO</code>; to be
removed at once, {contact}.</p>
<p>The list is run by the linbpq-flexnet maintainer on this server, for the community of its
users. It is not shared with anyone else.</p>
</main></body></html>
"""
