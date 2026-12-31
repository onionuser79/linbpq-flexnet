# flexnet-registry

The service behind the public list of linbpq-flexnet nodes. Nodes with
`FLEXNETREGISTER YES` post a small JSON report about themselves once a
day; this service validates it, keeps one row per callsign in SQLite and
shows the list. Node side: README, "Node registry". Plan and privacy
terms: [plans/node-registry/](../plans/node-registry/README.md).

| Path (behind Apache) | What |
|---|---|
| `POST /flexnet/register` | A node's report, at most 2 KB of JSON. Answers `ok latest=<version>` |
| `GET /flexnet/` | The public page, with the privacy note |
| `GET /flexnet/nodes.json` | The same list for scripts |

Rules: one accepted report per callsign per hour and 50 requests per
source address per day (HTTP 429 beyond). A report whose `flexnet_version`
or `linbpq_version` differs from the stored one is accepted inside the hour:
a node restarted on a new build reports only once, 120 s after start, and
then not for a day. A row is greyed out after 30
days without a report and deleted after 90. The source address is kept
only for the per-address limit and is never shown.

## Running it

FastAPI app on `127.0.0.1:8780`, run by systemd (`flexnet-registry.service`)
behind Apache (`apache-flexnet.conf`). Nodes post in clear on port 80, so
the port-80 virtual host must exempt `/flexnet/register` from its HTTPS
redirect: a POST does not follow a redirect.

`deploy-gw.sh` installs or updates all of it on the maintainer's server
and writes the current release (from `FLEXNET_VERSION_STR`) to
`latest.txt`; run it after every release. Environment:

| Variable | Default | |
|---|---|---|
| `REGISTRY_DB` | `registry.db` | SQLite file |
| `REGISTRY_LATEST_FILE` | `latest.txt` | Current release, returned to nodes |
| `REGISTRY_CONTACT_HTML` | GitHub issues + BBS | Removal contact on the privacy note |

Another group can run its own copy and point its nodes at it with
`FLEXNETREGISTERHOST`.

## Tests

```sh
pip install -r registry/requirements-dev.txt
pytest -q registry/
```
