# linbpq-flexnet node registry — plan

Plan 2026-12-24 · **phases 1 and 2 shipped in v2.14.0 (2026-12-29)** · see also [ROADMAP.md](../../ROADMAP.md)

> **Status.** The service runs at <https://gw.iw2ohx.net/flexnet/> (code in
> [registry/](../../registry/README.md)) and the node directives are in
> v2.14.0. Decided at implementation: the removal contact is a GitHub issue
> or a packet message to the maintainer (no e-mail published); the page is a
> table, no map; a `LAT,LON` `LOCATOR` is never sent, only a Maidenhead one
> cut to 6 characters; the daily offset comes from the node call, not a
> random number; a failed report is retried after 6 h. Phase 3 mostly done
> (linked from iw2ohx.net and the README, bulletins to BPQ.WW and AX25.WW on
> 2026-12-29). Open: phase 0 (UK map tag, waiting for the map maintainer),
> phase 2's one-week check, inviting the GitHub users, a later first report,
> HAMNET reachability.

## Goal and scope

linbpq-flexnet gets an opt-in check-in, off by default, so sysops who agree appear on a public list of the nodes running it. The list is hosted on gw.iw2ohx.net. The goal is to know who uses the software and to give its users a place to find each other.

- **In scope:** a node directive, a once-a-day report from the node, an endpoint and a public community page on gw, and a privacy note.
- **Out of scope:** telemetry about users or traffic, remote control of nodes, and anything that changes FlexNet routing.
- **Constraint:** the node never blocks on the report. A stall of even 1 s on the node's main loop disturbs FlexNet links, so all network work runs in its own thread.

## Maps that already exist

LinBPQ already reports nodes to public maps, but none of them can tell linbpq-flexnet apart from stock LinBPQ. Nodes running linbpq-flexnet show as `LINBPQ 6.0.26.7` on the UK packet map, the same as every stock node.

| Map | What it is | Fed by | Shows linbpq-flexnet? |
| --- | --- | --- | --- |
| [UK packet network map](https://nodes.ukpacketradio.network/) | Node and link map, 291 nodes worldwide on 2026-12-24 | LinBPQ HTTP POST to `packetnodes.spots.radio` (port option `SendtoM0LTEMap`, on by default), about every 15 min | No: the `software` field is `LINBPQ` plus the upstream version |
| [packetnodes.spots.radio API](https://packetnodes.spots.radio/swagger/index.html) | The REST API behind that map (`/api/NodeData/{callsign}`) | Same as above | Same as above |
| [UK map node graph (GeoJSON)](https://nodes.ukpacketradio.network/api/nodegraph/geojson) | Machine-readable nodes and links, with `software`, locator and ports per node | Same as above | Same as above |
| [OARC Node API](https://node-api.packet.oarc.uk/) | Live link, circuit and L2 monitor ([OpenAPI spec](https://node-api.packet.oarc.uk/openapi/v1.json)) | LinBPQ UDP events to port 13579, only with `OARCAPI` enabled (off by default) | No version field seen |
| G8BPQ node and chat map | John Wiseman's own map | LinBPQ reports to `update.g8bpq.net` and `chatupdate.g8bpq.net` | Not checked: no public viewer URL was found |

The UK map already lists six URONode/FlexNet nodes, which identify themselves in the same field (`Linux URONode/FBB/Flexnet …`). That precedent makes a FlexNet tag in the software field natural.

**Zero-code step (phase 0):** LinBPQ builds the field in `CommonCode.c` as `"software": {"name": "LINBPQ","version": "<VersionString>"}`. If linbpq-flexnet appends its own tag, every node that already reports to the UK map becomes countable, with no new server. An example tag is `6.0.26.7 FlexNet 2.13.0`. This is a one-line change in the overlay; it should be agreed with the map's maintainer so their parsing doesn't break.

## Node side (linbpq-flexnet)

The node sends one small JSON report at start-up and then once every 24 h, only when the sysop sets `FLEXNETREGISTER YES`. It reuses LinBPQ's own `SendWebRequest()` in `CommonCode.c`. That is the plain HTTP/1.1 POST on port 80 that already feeds `packetnodes.spots.radio`, and it works the same in the Linux and Windows builds. No new library is needed.

**Directives (bpq32.cfg, node section)**

| Directive | Default | Meaning |
| --- | --- | --- |
| `FLEXNETREGISTER YES\|NO` | `NO` | Send the report. Off unless the sysop turns it on. |
| `FLEXNETREGISTERHOST host` | `gw.iw2ohx.net` | Where to send it, so a group can run its own registry |
| `FLEXNETREGISTERINFO text` | empty | Free text shown on the page (sysop name, QTH, contact), up to 80 characters |

**Report contents.** Every field is about the node; none is about its users or traffic.

| Field | Example | Source |
| --- | --- | --- |
| `callsign` | `NODEA-4` | `NODECALL` |
| `alias` | `NODEA` | `NODEALIAS` |
| `flexnet_version` | `2.13.0` | `FLEXNET_VERSION_STR` |
| `linbpq_version` | `6.0.26.7` | `VersionString` |
| `os` | `linux` / `windows` | build |
| `links` | `{"axudp": 3, "kiss": 2}` | FlexNet link table, counts only |
| `roles` | `transit`, `l2transit`, `crossport` | `FLEXNETTRANSIT`, `FLEXNETL2TRANSIT`, `FLEXNETCROSSPORT` |
| `destinations` | `142` | size of the `D` table |
| `locator` | `JN45aa` | LinBPQ `LOC`, if the sysop has set one |
| `info` | free text | `FLEXNETREGISTERINFO` |

**Timing and safety**

- The report runs in its own thread, as upstream already does for the map reports. A dead or slow server never touches the node's main loop.
- The first report goes out 2 min after start-up, when the links are up and the counts mean something. After that, every 24 h with a random offset of up to 1 h, so nodes restarted together don't report together.
- Failures are logged once per day on the console, with no retries in a loop.
- The reply may carry `latest=<version>`. The node then prints one console line, `linbpq-flexnet 2.14.0 is available`, at most once a day. It never downloads or changes anything.

**Code footprint:** about 120 lines in `FlexNetCode.c` (directive parsing, JSON build, thread), a unit test for the JSON builder in `tools/unit/`, and a README section. The release build gets it; nothing depends on `FLEXNET_DEBUG`.

## Server side (gw.iw2ohx.net)

A small registry service on gw.iw2ohx.net receives the reports and renders a public list at `https://gw.iw2ohx.net/flexnet/`. It is a FastAPI app on localhost behind Apache, run by systemd.

```
  Node                     Apache, gw :80          Registry service         SQLite
  linbpq-flexnet  --POST-> /flexnet/register  --->  FastAPI, 127.0.0.1  --->  one row per node
  FLEXNETREGISTER YES      exempt from redirect     validate, rate limit     greyed 30 d, gone 90 d
  (daily)                                                  |
                                                           | render
                                                           v
  Sysops and visitors  ------------- HTTPS ----------->  Public community page
  browser or script                                      gw.iw2ohx.net/flexnet/
  linked from iw2ohx.net                                 HTML list + nodes.json
```

The node posts on port 80. Apache relays the report to the service, which stores one row per node and renders the page that sysops read over HTTPS.

**Apache.** Port 80 redirects every request to HTTPS. A POST does not follow a redirect, so `/flexnet/register` must be exempt: a `RewriteCond` that skips that path, plus a `ProxyPass` to the service. Everything else keeps the redirect.

**Service (`flexnet-registry`)**

- `POST /flexnet/register` accepts at most 2 KB of JSON. It checks the callsign format and the field lengths, then upserts by callsign. It answers `ok latest=<version>`.
- **Rate limits:** one accepted report per callsign per hour, and 50 per source IP per day. Anything more gets HTTP 429 and is not stored.
- **Storage:** SQLite with callsign, the fields from the report, first seen, last seen and the source IP. The IP is kept only for rate limiting and is never shown.
- `GET /flexnet/` serves an HTML page in the iw2ohx.net theme: a table of nodes (callsign, alias, version, OS, links, roles, locator, info, last seen), sorted by last seen, with versions older than the current release marked. Optionally it adds a map from the locators.
- `GET /flexnet/nodes.json` serves the same list for scripts and dashboards.
- **Expiry:** a node not heard for 30 days is greyed out. After 90 days it is deleted.

## Privacy and opt-in

Under GDPR a callsign is personal data, because it identifies a licensed person. So the registry stores only what a sysop chooses to send, and says so publicly.

- **Opt-in only.** `FLEXNETREGISTER` defaults to `NO` and nothing is sent without it. The README and the release notes say exactly what is sent, to where and how often.
- **Minimal data.** Node facts only: no user callsigns, no heard lists, no traffic, and no neighbour callsigns. The locator and the info text appear only if the sysop sets them.
- **Source IP.** Kept only for the rate limit, never shown, and dropped with the row.
- **Retention.** Greyed out after 30 days without a report, deleted after 90.
- **Removal on request.** Set `FLEXNETREGISTER NO` and the row expires on its own. For immediate removal, a mail to the address on the page (or a packet message to the maintainer's BBS) deletes it at once.
- **Privacy note** on `gw.iw2ohx.net/flexnet/` covering what is stored, why, for how long, who runs it, and how to be removed.
- **No defaults that report.** The upstream map reports stay as LinBPQ ships them. The registry is a separate choice.

## Phases, risks and open questions

The work splits into four phases. Each one is useful on its own, so the plan can stop after any of them.

1. **Phase 0: tag on the existing maps.** linbpq-flexnet appends its version to the `software` field that LinBPQ already sends to the UK map. Done when the maintainer's own nodes show the tag in the [GeoJSON](https://nodes.ukpacketradio.network/api/nodegraph/geojson). Ask the map maintainer first.
2. **Phase 1: registry on gw.** Build the `flexnet-registry` service, the Apache exemption on port 80 and the public page, with the privacy note. Done when a `curl` POST shows up on the page and a second POST within the hour gets HTTP 429.
3. **Phase 2: node directive.** Add `FLEXNETREGISTER`, `FLEXNETREGISTERHOST` and `FLEXNETREGISTERINFO`, with the unit test and the README section, in the next release. Done when the maintainer's nodes report daily for a week with no console errors and no FL link resets.
4. **Phase 3: community.** Link the page from iw2ohx.net and the GitHub README, announce it with bulletins to BPQ.EU and BPQ.WW, and invite the users known from GitHub issues.

**Risks**

- **Low uptake.** Opt-in registries usually see a minority of users. Phase 0 counts nodes passively and gives the baseline.
- **Spoofed or junk entries.** Anyone can post any callsign. This is acceptable for a census; the rate limit and manual removal contain abuse.
- **Port 80 in clear.** The data is meant to be public, so this is acceptable. HTTPS from the node would need TLS in C, which is not justified for this.
- **RF-only and HAMNET-only nodes** cannot reach the Internet and will not appear.

**Open questions**

- [ ] Is the UK map maintainer happy with a FlexNet tag in the `software` field, and in which format?
- [ ] Should the registry also be reachable over HAMNET, so HAMNET-only nodes can report?
- [ ] Should the page show a map of locators, or a table only?
- [ ] Which contact address goes on the privacy note?
- [ ] Should the registry also go on the linbpq-flexnet ROADMAP as a candidate now, or wait until phase 1 works?
