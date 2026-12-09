#!/bin/bash
# Installs knobd on a Mac, straight from the Knobbi:
#   curl -fsSL http://knobbi.local/install.sh | bash
# The board serves this script and knobd itself (knobd.tar.gz), so no repository is needed.
# Another address: KNOBBI_HOST=192.168.1.20 in front of bash.
set -euo pipefail
HOST="${KNOBBI_HOST:-@HOST@}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "Lade knobd vom Knobbi ($HOST) …"
curl -fsSL "http://$HOST/knobd.tar.gz" | tar -xz -C "$TMP"
"$TMP/knobd/scripts/install-macos.sh"

answer=""
if [[ -r /dev/tty ]]; then
  read -r -p "Claude-Code-Hooks eintragen (Sitzungen und Freigaben am Knobbi)? [j/N] " answer </dev/tty || true
fi
if [[ "$answer" =~ ^[jJyY] ]]; then
  "$HOME/Library/Application Support/Knobbi/venv/bin/python" "$TMP/knobd/scripts/install-hooks.py"
else
  echo "Hooks später eintragen: knobd/scripts/install-hooks.py aus dem Repository, oder dieses Skript noch einmal."
fi
