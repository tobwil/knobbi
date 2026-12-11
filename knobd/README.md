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

**Ohne Kabel:** Steckt der Knobbi einmal per USB am Mac, merkt sich knobd seine WLAN-Adresse
und den Kopplungscode (in `~/.config/knobbi/board.json`, nur für dich lesbar). Hängt der Knobbi
danach am Netzteil, verbindet sich knobd von selbst über WLAN: Sitzungen, Timeline und Deck laufen
weiter. Kommt das Kabel zurück, nimmt knobd wieder USB. Abschalten: `wifi_fallback = false` unter
`[device]`.

**Nur über WLAN:** Unter `[device]` `host = "knobbi.local"` und den `pair_code` eintragen.
Beides zeigt das Board unter Einstellungen → Info. Tastenkürzel und Medientasten tippt das Board
dann per **Bluetooth**: einmal am Knobbi Einstellungen → Bluetooth → Mac koppeln, dann am Mac unter
Systemeinstellungen → Bluetooth „Knobbi“ verbinden. Das Kabel braucht es dann nur noch für Strom.

**Mehrere Macs:** Auf jedem Mac knobd installieren und `host`/`pair_code` eintragen (einer darf
auch am Kabel hängen) und jeden Mac einmal per Bluetooth koppeln. Der Knopf gehört dem Mac, an dem
du gerade arbeitest: Sobald dort Tastatur, Maus oder Trackpad benutzt werden, übernimmt dessen knobd
(Deck, Claude-Sitzungen, Widgets, Tasten). Von Hand geht es am Knobbi unter Einstellungen → Mac.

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

## Claude Code in der Cloud

Cloud-Sitzungen laufen nicht auf deinem Mac und erreichen knobd deshalb nicht direkt. Sie melden
sich über einen [ntfy](https://ntfy.sh)-Kanal:

1. Einen langen, zufälligen Kanalnamen wählen, z. B. mit `openssl rand -hex 12`.
2. **Einmal für alle Projekte:** Unter [claude.ai/customize/plugins](https://claude.ai/customize/plugins)
   den Marktplatz `tobwil/knobbi` hinzufügen und dort das Plugin **knobbi-cloud** aktivieren. Neue
   Cloud-Sitzungen bringen den Hook dann in jedem Repository mit.
3. In der Cloud-Umgebung (Umgebung bearbeiten → Umgebungsvariablen) `KNOBBI_NTFY_TOPIC=<Kanal>`
   eintragen. Die Variable gilt für alle Projekte, die diese Umgebung nutzen (bei geschütztem
   Kanal zusätzlich `KNOBBI_NTFY_TOKEN`).
4. Denselben Kanal **entweder** am Board (Einrichtungs-Hotspot) **oder** in knobd unter `[ntfy]`
   eintragen. Am Board funktioniert es auch ohne Mac.

Ohne Plugin geht es auch je Repository: [`knobbi-cloud-hook.py`](../plugins/knobbi-cloud/hooks/knobbi-cloud-hook.py)
nach `.claude/hooks/` kopieren und den Block aus [`cloud-hooks.json`](cloud-hooks.json) in
`.claude/settings.json` des Repositorys eintragen.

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

## Deck

Das Deck zeigt bis zu 8 Tasten im Kreis, passend zum Programm vorne. Eingebaut sind Profile für
Claude, Chromium-Browser (Brave, Chrome, Arc, Edge, Vivaldi), Terminals, Zoom, Teams, Google Meet,
Musik und „Mac“ für alles andere. Am Knopf: eine Taste **antippen** löst sie aus; Tippen in die Mitte
und **Drehen** wählt eine Taste, Tippen führt sie aus. Eine **Drehrad**-Taste gibt den Knopf ans
Programm (z. B. Lautstärke, Tabs wechseln, Scrollen), bis du wieder tippst.

**Einrichten:** In der Web-App des Knobbi (`http://knobbi.local`) im Reiter **Deck**: Profile
anlegen, Programme zuordnen, Tasten mit Symbol, Farbe und Zustand belegen, mit runder Vorschau.
Gespeichert wird in `~/.config/knobbi/deck.json`; ein angepasstes Profil ersetzt das gleichnamige
eingebaute oder aus `config.toml`, „Änderungen verwerfen“ holt es zurück.

| Art | Was passiert | Felder |
|---|---|---|
| `keys` | Board tippt ein Tastenkürzel | `keys = "cmd+shift+t"` |
| `media` | Board drückt eine Medientaste | `media = "play_pause"` (`next`, `prev`, `vol_up`, `vol_down`, `mute`) |
| `dial` | Drehrad: je Raststufe ein Kürzel oder eine Medientaste | `left = "vol_down"`, `right = "vol_up"` |
| `open` | knobd öffnet eine App, Adresse oder Datei | `open = "Safari"` oder `"https://…"` |
| `shortcut` | knobd startet einen Apple-Kurzbefehl | `shortcut = "Fokus an"` |
| `mic` | knobd schaltet das Mikrofon des Macs stumm und wieder an (Eingangslautstärke) | – |
| `multi` | Ablauf aus Schritten: `keys`, `media`, `open`, `shortcut`, `delay` (`seconds`) | `steps = [ … ]` |
| `run` | knobd führt einen Befehl aus und meldet das Ergebnis | `run = "make"`, `cwd = "~/code"` |
| `http` | knobd ruft eine Adresse auf | `url`, `method` (`GET`), `body` |

Dazu für jede Taste `label`, `icon` (Symbol, z. B. `play`, `mic`, `hand`, `tabs`, `lock`, `search`,
`bolt`; ohne Angabe wählt knobd eines), `color` (`orange`, `blue`, `green`, `red`, `yellow`, `gray`,
`white`) und `state` für einen Live-Zustand: `music` (spielt), `mute` (Ton aus), `mic` (Mikrofon
aus) oder in `config.toml` auch `cmd:<Befehl>` (an, solange der Befehl mit 0 endet; alle 10 Sekunden
geprüft).

Kürzel schreibst du wie auf einer US-Tastatur. Das Board tippt Tastenpositionen; knobd erkennt die
Tastaturbelegung des Macs und tauscht bei QWERTZ `y` und `z`, damit z. B. Zooms ⌥Y wirklich ⌥Y ist.
Umlaut- und Satzzeichentasten gibt es (noch) nicht.

**Sicherheit:** Über die Web-App lassen sich keine Aktionen anlegen, die Befehle ausführen oder
Adressen aufrufen (`run`, `http`, Abläufe damit, `cmd:`-Zustände), denn dafür genügt dort der
Kopplungscode. Solche Tasten gehen nur in `config.toml`; der Editor zeigt sie gesperrt und ohne den
Befehl. Beispiel für die go-e-Wallbox (API v2 im lokalen Netz):

```toml
[[profiles]]
name = "Mac"
apps = ["*"]
actions = [
  { id = "laden", label = "Laden", kind = "http", url = "http://192.168.1.50/api/set?frc=0", icon = "bolt", color = "green",
    state = "cmd:curl -s 'http://192.168.1.50/api/status?filter=car' | grep -q '\"car\":2'" },
  { id = "stop", label = "Laden stoppen", kind = "http", url = "http://192.168.1.50/api/set?frc=1", icon = "stop", color = "red" },
  { id = "volume", label = "Lautstärke", kind = "dial", left = "vol_down", right = "vol_up", icon = "volume" },
]
```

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
