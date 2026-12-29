#!/bin/bash
# Deploy flexnet-registry on gw from macmini: code + venv + systemd + Apache.
# Idempotent: re-running updates the code and restarts the service; the
# Apache blocks are inserted only once (BEGIN/END markers).
#   usage: registry/deploy-gw.sh [latest-version]
set -euo pipefail
HOST=iw2ohx-gw
DIR=/home/iw2ohx/flexnet-registry
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LATEST="${1:-$(sed -n 's/^#define FLEXNET_VERSION_STR *"v\([0-9.]*\)".*/\1/p' "$HERE/../FlexNetCode.c")}"

ssh "$HOST" "mkdir -p $DIR/data"
rsync -a "$HERE/app.py" "$HERE/requirements.txt" "$HERE/flexnet-registry.service" \
    "$HOST:$DIR/"
ssh "$HOST" "printf '%s\n' '$LATEST' > $DIR/latest.txt"

ssh "$HOST" bash -s <<REMOTE
set -euo pipefail
cd $DIR
[ -x .venv/bin/uvicorn ] || python3 -m venv .venv
.venv/bin/pip install -q -r requirements.txt
sudo install -m 0644 flexnet-registry.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable -q flexnet-registry
sudo systemctl restart flexnet-registry

P80=/etc/apache2/sites-enabled/000-default.conf
P443=/etc/apache2/sites-enabled/gw.iw2ohx.net-ssl.conf
TS=\$(date +%Y%m%d-%H%M%S)
changed=0
if ! sudo grep -q 'BEGIN flexnet-registry (port 80)' \$P80; then
    sudo cp -p \$P80 \$P80.pre-flexnet-\$TS
    sudo python3 - \$P80 <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
anchor = "    RewriteRule ^ https://"
block = ("    # BEGIN flexnet-registry (port 80)\n"
         "    <Location \"/flexnet/register\">\n"
         "        LimitRequestBody 4096\n"
         "        ProxyPass http://127.0.0.1:8780/register\n"
         "    </Location>\n"
         "    RewriteCond %{REQUEST_URI} !^/flexnet/register$\n"
         "    # END flexnet-registry (port 80)\n")
assert s.count(anchor) == 1, "port 80 redirect not found exactly once"
open(p, "w").write(s.replace(anchor, block + anchor))
PY
    changed=1
fi
if ! sudo grep -q 'BEGIN flexnet-registry (port 443)' \$P443; then
    sudo cp -p \$P443 \$P443.pre-flexnet-\$TS
    sudo python3 - \$P443 <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
anchor = "</VirtualHost>"
block = ("    # BEGIN flexnet-registry (port 443)\n"
         "    RedirectMatch ^/flexnet$ /flexnet/\n"
         "    <Location \"/flexnet/\">\n"
         "        LimitRequestBody 4096\n"
         "        ProxyPass        http://127.0.0.1:8780/\n"
         "        ProxyPassReverse http://127.0.0.1:8780/\n"
         "    </Location>\n"
         "    # END flexnet-registry (port 443)\n")
assert s.count(anchor) == 1, "443 vhost end not found exactly once"
open(p, "w").write(s.replace(anchor, block + anchor))
PY
    changed=1
fi
if [ \$changed = 1 ]; then
    if sudo apache2ctl configtest 2>&1 | grep -q 'Syntax OK'; then
        sudo systemctl reload apache2
        echo "apache: blocks added, reloaded"
    else
        sudo apache2ctl configtest || true
        for f in \$P80 \$P443; do
            [ -e \$f.pre-flexnet-\$TS ] && sudo cp -p \$f.pre-flexnet-\$TS \$f
        done
        echo "apache: configtest FAILED - restored" >&2
        exit 1
    fi
fi
sleep 1
systemctl is-active flexnet-registry
curl -s -o /dev/null -w 'local page: %{http_code}\n' http://127.0.0.1:8780/
REMOTE
