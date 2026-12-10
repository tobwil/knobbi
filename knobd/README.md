# knobd und knobctl

`knobd` läuft auf dem Mac im Hintergrund und verbindet Claude Code, das Programm im Vordergrund und
ntfy mit dem Knobbi. `knobctl` ist das Kommandozeilen-Werkzeug dazu; Claude Code ruft es aus den
Hooks auf, und du kannst es in eigenen Skripten verwenden.

Voraussetzung: macOS und Python 3.11 oder neuer (`brew install python`).

## Installieren

Direkt vom Knobbi, ohne Repository (der Mac muss im selben Netz sein):

```bash
curl -fsSL http://knobbi.local/install.sh | bash
```

Oder aus dem Repository:

```bash
./knobd/scripts/install-macos.sh
```

Das Skript legt eine eigene Python-Umgebung in `~/Library/Application Support/Knobbi` an, startet
knobd per launchd bei jeder Anmeldung und verlinkt `knobctl` nach `~/.local/bin`. Log:
`~/Library/Logs/knobd.log`. Entfernen mit `--uninstall` (die Konfiguration bleibt).

Prüfen:

```bash
~/.local/bin/knobctl ping
```

## Konfiguration

Optional, unter `~/.config/knobbi/config.toml`. Eine kommentierte Vorlage liegt in
[`config.example.toml`](config.example.toml). Nach Änderungen knobd neu starten:

```bash
launchctl kickstart -k gui/$(id -u)/com.knobbi.knobd
```

**Board ins WLAN bringen:** `knobctl wifi "Heimnetz"` (Board am USB-Kabel). knobctl fragt das
Passwort verdeckt ab, gibt es per USB ans Board und wartet, bis es online ist; klappt es nicht, nennt
es den Grund (z. B. falsches Passwort oder ein 5-GHz-Netz, der Knobbi kann nur 2,4 GHz).
`knobctl wifi` ohne Namen zeigt den Zustand, `knobctl wifi --forget` vergisst das Netz.
`knobctl wifi --keychain "Heimnetz"` nimmt das Passwort aus dem macOS-Schlüsselbund (macOS fragt
vorher); ohne Namen das Netz, in dem der Mac gerade ist. Am Knobbi selbst geht es auch: Einstellungen
→ WLAN → Netz wählen → Passwort mit dem Zeichenrad.

**Über WLAN statt USB:** Unter `[device]` `host = "knobbi.local"` und den `pair_code` eintragen.
Beides zeigt das Board unter Einstellungen → Info. Tastenkürzel und Medientasten funktionieren nur
per USB, weil das Board dafür als USB-Tastatur auftritt.

## Claude Code lokal

`python3 knobd/scripts/install-hooks.py` trägt die Hooks aus [`claude-hooks.json`](claude-hooks.json)
in `~/.claude/settings.json` ein, mit Sicherung und ohne Doppelte (das Installationsskript vom Knobbi
fragt danach). Von Hand: den Block `"hooks"` einfügen oder mit vorhandenen Hooks zusammenführen.

Was dann passiert:

| Ereignis | Am Knobbi |
|---|---|
| Sitzung startet, Prompt abgeschickt | Sitzung erscheint, Zustand „arbeitet“ |
| Freigabe nötig | Anfrage mit Befehl; drehen wählt, tippen bestätigt |
| keine Antwort am Knopf innerhalb von 45 s | Claude fragt wie gewohnt im Terminal |
| Claude ist fertig | orange Karte mit der letzten Antwort, Vibration |
| API-Fehler | rote Karte |

Läuft knobd nicht, beendet sich `knobctl hook` sofort und ohne Ausgabe; Claude Code arbeitet normal
weiter.

### Abo-Nutzung (Widget `claude-nutzung`)

Wie viel vom 5-Stunden- und vom Wochenlimit deines Claude-Abos (Pro/Max) verbraucht ist, gibt
Claude Code nur an einer dokumentierten Stelle heraus: im JSON, das es dem
[Statuszeilen-Befehl](https://code.claude.com/docs/en/statusline) übergibt (`rate_limits.five_hour`
und `rate_limits.seven_day` mit `used_percentage` und `resets_at`). Darum ist `knobctl statusline`
ein solcher Befehl. Er schickt nur `rate_limits` an knobd (keinen Pfad, keine Sitzung, keinen
Prompt), knobd füllt damit das Widget, und Claude Code zeigt als Statuszeile z. B.
„Opus · 5 h 23 % · Woche 41 %“. Eintragen in `~/.claude/settings.json` (macht kein Skript für dich):

```json
"statusLine": { "type": "command", "command": "~/.local/bin/knobctl statusline" }
```

Hast du schon eine eigene Statuszeile, bleibt sie mit `--then` erhalten; sie bekommt dieselbe
Eingabe, und ihre Ausgabe wird angezeigt:

```json
"statusLine": { "type": "command", "command": "~/.local/bin/knobctl statusline --then '~/.claude/statusline.sh'" }
```

Dann das Widget installieren: `knobctl widget add widgets/claude-nutzung.json`.

Die Statuszeile läuft nur in Claude Code im Terminal, nicht in der Desktop-App. Darum fragt knobd
außerdem alle 5 Minuten selbst nach, und zwar bei derselben Stelle, die auch Claude Codes `/usage`
anzeigt (`https://api.anthropic.com/api/oauth/usage`). Diese Schnittstelle ist nicht dokumentiert,
und Antworten, die knobd nicht versteht, ignoriert es. knobd liest dafür ein Token aus dem
Schlüsselbund. Es erneuert das Token nie, speichert es nirgends sonst und schreibt es in kein Log.
Am zuverlässigsten ist ein eigenes, langlebiges Token für Knobbi:

```bash
claude setup-token          # meldet dich im Browser an und gibt ein Token aus
security add-generic-password -U -a knobbi -s "Knobbi Claude-Token" -w   # fragt nach dem Token
```

Ohne diesen Eintrag nimmt knobd das Login von Claude Code, solange es nicht abgelaufen ist. Im Log
steht nur, ob es geklappt hat (`claude usage api: ok`, `no-token`, `http-401` …).

Grenzen: Die Zahlen kommen nur, solange eine Claude-Code-Sitzung läuft, und erst nach ihrer ersten
Antwort. Ohne Abo (API-Schlüssel) fehlen sie ganz. Ist ein Zeitfenster vorbei, zeigt das Widget 0 %
bis zur nächsten Meldung. Eine andere offizielle Quelle gibt es nicht: Hooks bekommen die Werte
nicht, `/usage` ist nur zum Ansehen, und die Usage-API von Anthropic gilt für API-Organisationen,
nicht für Abos.

## Claude Code in der Cloud

Cloud-Sitzungen laufen nicht auf deinem Mac und erreichen knobd deshalb nicht direkt. Sie melden
sich über einen [ntfy](https://ntfy.sh)-Kanal:

1. Einen langen, zufälligen Kanalnamen wählen, z. B. mit `openssl rand -hex 12`.
2. Im Repository [`scripts/knobbi-cloud-hook.py`](scripts/knobbi-cloud-hook.py) nach
   `.claude/hooks/knobbi-cloud-hook.py` kopieren und den Block aus
   [`cloud-hooks.json`](cloud-hooks.json) in `.claude/settings.json` des Repositorys eintragen.
3. In der Cloud-Umgebung die Variable `KNOBBI_NTFY_TOPIC` auf den Kanalnamen setzen (bei
   geschütztem Kanal zusätzlich `KNOBBI_NTFY_TOKEN`; den Token besser als Geheimnis der Umgebung).
4. Denselben Kanal **entweder** am Board (Einrichtungs-Hotspot) **oder** in knobd unter `[ntfy]`
   eintragen. Am Board funktioniert es auch ohne Mac.

Das Skript sendet nur, wenn es wirklich in einer Cloud-Sitzung läuft. Lokale Sitzungen im selben
Repository werden also nicht doppelt gemeldet. Prompts werden nicht übertragen, Antworten gekürzt.
Freigaben aus der Cloud kann der Knopf nicht erteilen; er zeigt sie an, beantwortet werden sie in
der Claude-App.

**Hinweis zum Datenschutz:** Auf ntfy.sh kann jeder mitlesen, der den Kanalnamen kennt. Darum ein
langer Zufallsname, ein geschützter Kanal oder ein eigener ntfy-Server.

## knobctl in eigenen Skripten

```bash
knobctl notify "Backup fertig" "312 GB in 41 min" --color green --cap "Time Machine"
knobctl status build --color red --label "CI rot"     # Segment im Statusring
knobctl status build --color ""                       # wieder entfernen
knobctl haptic 10
knobctl statusline                                     # Statuszeile für Claude Code (siehe oben)
knobctl ota firmware/build/knobbi.bin                  # Firmware-Update über WLAN
knobctl bootloader                                     # Board in den Flash-Modus (nur USB)
knobctl state                                          # was knobd gerade weiß
```

Farben: orange, blue, green, red, yellow, gray, white.

## Widgets

```bash
knobctl widget add widgets/wetter.json --set ort=Hamburg --set lat=53.55 --set lon=9.99
knobctl widget list
knobctl widget remove wetter
echo '{"offen": 3}' | knobctl widget data meine-zahl -    # für Widgets mit "source": {"push": true}
```

Das Board speichert die Widgets und lädt ihre Daten selbst; knobd wird danach nicht mehr gebraucht.
Push-Widgets sind für Daten, die nur auf dem Mac liegen (z. B. aus einem Skript per cron oder launchd).
Format und fertige Widgets: [`docs/widgets.md`](../docs/widgets.md), [`widgets/`](../widgets/).

**Spotify:** Ist das Widget `spotify` installiert, schickt knobd alle paar Sekunden den Titel aus
Spotify oder Musik dorthin, sonst aus dem Spotify-Webplayer in Brave, Chrome, Arc, Edge oder Safari
(aus dem Tab-Titel). macOS fragt einmal pro Programm, ob knobd es steuern darf.
Abschalten: `[spotify] enabled = false`.

**Mac-Auslastung:** Ist das Widget `mac` installiert, zeigt es die CPU-Last als Bogen, darunter den
belegten Arbeitsspeicher und die Wärme. knobd misst alle 5 Sekunden und schickt nur Änderungen
(spätestens jede Minute). Alles ohne sudo und ohne Rückfrage von macOS:

| Wert | Quelle |
|---|---|
| CPU | Tick-Zähler des Kernels (`host_statistics`, dieselben Zahlen wie `top`), Anteil seit der letzten Messung über alle Kerne |
| RAM | `vm_stat` wie „Belegter Speicher“ in der Aktivitätsanzeige: App-Speicher + fest zugeteilt + komprimiert, geteilt durch den eingebauten Speicher |
| Wärme | Wärmezustand von macOS (`NSProcessInfo.thermalState`: normal, erhöht, hoch, kritisch); Farbe des Bogens grün, bei „hoch“ gelb, bei „kritisch“ rot |
| Akku | Temperatur des Akkus aus `ioreg` (nur MacBooks); steht unten, solange die Wärme normal ist |

Eine CPU-Temperatur gibt es auf Apple-Silicon-Macs ohne Administratorrechte nicht
(`powermetrics` braucht sudo, `pmset -g therm` meldet nur Drosselung). Für eigene Widgets schickt
knobd außerdem `ram_gb`, `ram_total_gb`, `thermal` (0–3), `waerme`, `akku_temp` und `farbe`.

**Claude-Nutzung:** siehe [Abo-Nutzung](#abo-nutzung-widget-claude-nutzung).

## Meetings

knobd erkennt alle drei Sekunden ein laufendes Meeting in Zoom, Microsoft Teams oder Google Meet.
Beginnt eines, erscheint am Ziffernblatt ein roter Punkt („Meeting läuft“) und kurz eine Karte mit
dem Programm; endet es, verschwindet der Punkt. Solange es läuft, zeigt das Deck das Profil des
Meetings, auch wenn ein anderes Programm vorne ist:

| Aktion | Zoom | Teams | Google Meet |
|---|---|---|---|
| Mikrofon an/aus | ⌘⇧A | ⌘⇧M | ⌘D |
| Kamera an/aus | ⌘⇧V | ⌘⇧O | ⌘E |
| Hand heben/senken | ⌥Y | ⌘⇧K | ⌃⌘H |
| Verlassen | ⌘W (Zoom fragt nach) | ⌘⇧H (Auflegen) | ⌘W (schließt den Tab) |

Bei Zoom gibt es zusätzlich „Bildschirm teilen“ (⌘⇧S). Eigene Profile mit dem Namen `Zoom`,
`Teams` oder `Google Meet` in der Konfiguration ersetzen diese.

**Wichtig:** Die Tastenkürzel tippt das Board selbst als USB-Tastatur; sie landen deshalb beim
Programm, das gerade **vorne** ist. knobd erfährt erst danach davon und kann das Meeting-Programm
nicht vorher nach vorne holen. Also vor dem Drücken das Meeting-Fenster (bzw. den Meet-Tab)
anklicken. Ausnahme Zoom: In den Zoom-Einstellungen unter Tastenkombinationen lässt sich je Kürzel
„global“ einschalten (für Mikrofon und Kamera); dann wirkt es auch, wenn Zoom im Hintergrund ist.
Teams und Meet haben das nicht.

Woran knobd ein Meeting erkennt:

- **Zoom:** Der Prozess `CptHost` läuft nur während eines Meetings; außerdem, wenn Zoom das Mikrofon
  benutzt.
- **Teams:** wenn Teams das Mikrofon benutzt (CoreAudio meldet je Programm, ob es aufnimmt; ab
  macOS 14, ohne Rückfrage und ohne den Ton anzufassen). Teams nur offen zu haben zählt nicht.
- **Google Meet:** ein Tab auf `meet.google.com/abc-defg-hij` in Brave, Chrome, Arc, Edge oder
  Safari. Das zählt schon im Warteraum vor dem Beitreten. macOS fragt einmal pro Browser, ob knobd
  ihn steuern darf (wie beim Spotify-Webplayer).

Ein Meeting gilt erst als beendet, wenn es zweimal hintereinander nicht mehr zu sehen ist. Abschalten:
`[meeting] enabled = false`.

## Entwickeln

```bash
cd knobd
python3 -m venv .venv && .venv/bin/pip install -e . pytest
.venv/bin/pytest
.venv/bin/knobd --fake-device -v       # ohne Board, zeigt was gesendet würde
```
