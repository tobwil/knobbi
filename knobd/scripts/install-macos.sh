#!/bin/bash
# Installiert knobd für den aktuellen Benutzer und startet es automatisch per launchd.
#   ./knobd/scripts/install-macos.sh            installieren oder aktualisieren
#   ./knobd/scripts/install-macos.sh --uninstall entfernen (Konfiguration bleibt)
set -euo pipefail

APP_DIR="$HOME/Library/Application Support/Knobbi"
VENV="$APP_DIR/venv"
PLIST="$HOME/Library/LaunchAgents/com.knobbi.knobd.plist"
LOG="$HOME/Library/Logs/knobd.log"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
DOMAIN="gui/$(id -u)"

if [[ "${1:-}" == "--uninstall" ]]; then
  launchctl bootout "$DOMAIN" "$PLIST" 2>/dev/null || true
  rm -f "$PLIST"
  rm -rf "$VENV"
  echo "knobd entfernt. Konfiguration in ~/.config/knobbi bleibt erhalten."
  exit 0
fi

# Python 3.11 oder neuer finden (das System-Python von macOS ist zu alt).
PY=""
for candidate in python3.13 python3.12 python3.11 python3; do
  if command -v "$candidate" >/dev/null && "$candidate" -c 'import sys; sys.exit(sys.version_info < (3, 11))'; then
    PY="$(command -v "$candidate")"; break
  fi
done
if [[ -z "$PY" ]]; then
  echo "Python 3.11 oder neuer fehlt. Zum Beispiel mit: brew install python" >&2
  exit 1
fi

mkdir -p "$APP_DIR" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs" "$HOME/.config/knobbi"
"$PY" -m venv "$VENV"
"$VENV/bin/pip" install --quiet --upgrade pip
"$VENV/bin/pip" install --quiet "$HERE"

if [[ ! -f "$HOME/.config/knobbi/config.toml" ]]; then
  cp "$HERE/config.example.toml" "$HOME/.config/knobbi/config.toml"
fi

sed -e "s|__KNOBD__|$VENV/bin/knobd|" -e "s|__LOG__|$LOG|" "$HERE/launchd/com.knobbi.knobd.plist" > "$PLIST"
launchctl bootout "$DOMAIN" "$PLIST" 2>/dev/null || true
launchctl bootstrap "$DOMAIN" "$PLIST"

mkdir -p "$HOME/.local/bin"
ln -sf "$VENV/bin/knobctl" "$HOME/.local/bin/knobctl"

echo "knobd läuft. Log: $LOG"
echo "knobctl: $HOME/.local/bin/knobctl (ggf. ~/.local/bin zum PATH hinzufügen)"
echo
echo "Für die Claude-Code-Hooks den Inhalt von knobd/claude-hooks.json in ~/.claude/settings.json übernehmen."
echo "Pfad für \"command\": $VENV/bin/knobctl"
