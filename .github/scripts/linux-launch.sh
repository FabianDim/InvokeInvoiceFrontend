#!/usr/bin/env bash
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y --no-install-recommends ./out/*.deb xvfb xauth xdotool imagemagick fonts-dejavu-core
xvfb-run -a -s '-screen 0 1280x1024x24' bash -eu -o pipefail <<'EOF'
export QT_QPA_PLATFORM=xcb INVOICE_API_URL=http://127.0.0.1:1
invoke-ibms > /tmp/ibms.log 2>&1 &
pid=$!
trap 'kill "$pid" || true' EXIT
window=$(timeout 30 xdotool search --sync --onlyvisible --pid "$pid" --name 'Invoke Business Management System' | head -1)
sleep 2
kill -0 "$pid"
import -window "$window" out/IBMS-Linux.png
EOF
