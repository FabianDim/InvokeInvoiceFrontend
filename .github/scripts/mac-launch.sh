#!/usr/bin/env bash
set -euo pipefail
test "$(uname -m)" = arm64
mount="$RUNNER_TEMP/ibms-dmg"
mkdir -p "$mount"
hdiutil attach -readonly -nobrowse -mountpoint "$mount" out/*.dmg
trap 'hdiutil detach "$mount"' EXIT
app="$mount/InvokeInvoiceSystem.app"
codesign --verify --deep --strict "$app"
while IFS= read -r -d '' binary; do
  if file "$binary" | grep -q 'Mach-O'; then
    references=$(otool -L "$binary" | tail -n +2)
    if grep -Eq '/opt/homebrew|/usr/local/(Cellar|opt)|/Users/runner/' <<<"$references"; then echo "Unbundled dependency in $binary"; echo "$references"; exit 1; fi
  fi
done < <(find "$app" -type f -print0)
export INVOICE_API_URL=http://127.0.0.1:1 QT_QPA_PLATFORM=cocoa
"$app/Contents/MacOS/InvokeInvoiceSystem" &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; wait "$pid" || true; hdiutil detach "$mount"' EXIT
swift .github/scripts/mac-window.swift "$pid" > "$RUNNER_TEMP/ibms-window"
screencapture -x -o -l "$(cat "$RUNNER_TEMP/ibms-window")" out/IBMS-macOS.png
