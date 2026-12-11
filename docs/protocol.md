# Knobbi-Protokoll (Version 1)

Board und Mac sprechen über die serielle USB-Schnittstelle (CDC-ACM) des ESP32-S3
oder über WLAN (TCP, siehe unten). Beide Wege tragen dieselben Nachrichten.
Jede Nachricht ist **eine Zeile JSON** (UTF-8, abgeschlossen mit `\n`, höchstens 2048 Byte).
Das Feld `t` gibt den Nachrichtentyp an. Unbekannte Typen und Felder werden ignoriert,
damit Board und knobd unabhängig voneinander weiterentwickelt werden können.

Tastenkürzel und Medientasten schickt das Board **nicht** über dieses Protokoll, sondern
direkt als USB-Tastatur (HID). Dafür braucht der Mac keine Bedienungshilfen-Rechte.

Das Board meldet sich mit der Espressif-Hersteller-ID `0x303A`, dem Produktnamen
`Knobbi` und einer Seriennummer, die mit `knobbi-` beginnt. Daran erkennt knobd den Port
(unter macOS `/dev/cu.usbmodem…`).

## WLAN (TCP)

Ist das Board im WLAN, lauscht es auf Port **7180** und meldet sich per mDNS als
`knobbi.local` mit dem Dienst `_knobbi._tcp`. Es nimmt bis zu drei Verbindungen gleichzeitig an
(mehrere Macs); sind alle belegt, macht die älteste Platz (z. B. nach dem Aufwachen eines Macs).

Die erste Zeile muss der Kopplungscode sein, den das Board unter Einstellungen → Info zeigt:
```json
{"t":"auth","token":"1234-5678"}
```
Stimmt er, antwortet das Board mit `hello` und es geht weiter wie über USB. Sonst schickt
es `{"t":"auth_failed"}` und trennt. Kommt nach 10 Sekunden kein `auth`, trennt es ebenfalls.
Der Code schützt vor fremden Geräten im selben Netz; die Verbindung selbst ist nicht verschlüsselt.

## Mehrere Macs

Über USB und WLAN können mehrere Macs gleichzeitig verbunden sein, jeder mit seinem knobd. Einer hat
den Knopf: Nur seine Nachrichten zeigt das Board (Deck, Sitzungen, Widgets), nur ihm antwortet es,
und die Tasten gehen an ihn: per USB, wenn er am Kabel hängt, sonst per Bluetooth. Die anderen
bekommen nur `hello` und `owner`; schicken sie etwas anderes als `claim`, `host` oder `ping`,
verwirft das Board es. Den Knopf bekommt der erste Mac, der sich verbindet, danach jeder, der
`claim` schickt (knobd tut das, sobald an diesem Mac Tastatur, Maus oder Trackpad benutzt werden).
Wechselt der Knopf, vergisst das Board Sitzungen, Status, Timeline und Deck des vorigen Macs.
Geht der Mac mit dem Knopf weg, bekommt ihn der zuletzt aktive der übrigen. Am Board selbst:
Einstellungen → Mac.

Mac → Board:
```json
{"t":"claim","name":"MacBook Pro","bt":"A0:9A:8E:7A:77:06"}
{"t":"host","name":"MacBook Pro","bt":"A0:9A:8E:7A:77:06"}
```
`claim` holt den Knopf; `host` meldet nur Name und Bluetooth-Adresse (knobd schickt es, wenn es den
Knopf hat). Über `name` bzw. `bt` findet das Board die Bluetooth-Kopplung dieses Macs.

Board → Mac:
```json
{"t":"owner","you":true}
```
Nach dem Verbinden und bei jedem Wechsel. Wer `you:true` bekommt, schickt seinen Stand neu
(wie nach `hello`); mit `you:false` schweigt knobd bis zum nächsten `claim`.

## Bluetooth

Das Board ist zusätzlich eine Bluetooth-LE-Tastatur (HID over GATT, „Knobbi“) mit Tastatur- und
Medientasten. Gekoppelt wird am Board (Einstellungen → Bluetooth → Mac koppeln, zwei Minuten sichtbar),
dann am Mac in den Bluetooth-Einstellungen „Knobbi“ verbinden. Bis zu vier Macs bleiben gekoppelt;
verbunden ist immer der, der den Knopf hat. Ohne knobd gehen die Tasten an das Kabel, wenn eines
steckt, sonst an den per Bluetooth verbundenen Mac.

## Firmware-Update über WLAN

`POST http://knobbi.local/ota` mit dem App-Image (`build/knobbi.bin`) als Body und dem Kopplungscode im
Header `X-Knobbi-Code`. Antwort `200` und Neustart in die neue Firmware, `403` bei falschem Code, `400` bei
einem ungültigen Image. `knobctl ota` macht genau das.

## Farben

Farben werden als Namen übertragen, passend zur Pebble-Palette auf dem Display:

| Name     | Hex       | Bedeutung (Konvention)         |
|----------|-----------|--------------------------------|
| `orange` | `#FF5500` | Claude arbeitet                |
| `blue`   | `#00AAFF` | wartet auf dich                |
| `green`  | `#00AA55` | erfolgreich                    |
| `red`    | `#FF0055` | fehlgeschlagen                 |
| `yellow` | `#FFAA00` | Termin, Hinweis                |
| `gray`   | `#555555` | inaktiv, erledigt              |
| `white`  | `#FFFFFF` | neutral                        |

## Vibration

`haptic` ist die Effektnummer aus der Bibliothek des DRV2605 (1–123), `0` heißt keine
Vibration. Konvention: `1` Klick (Bestätigung), `10` Doppelklick (Claude fertig),
`12` Dreifachklick (wartet auf dich), `14` starkes Summen (Fehler), `52` Pulsieren (Termin).

## Mac → Board

### `sync`: Uhrzeit setzen
Wird nach jedem Verbindungsaufbau und danach stündlich geschickt.
```json
{"t":"sync","v":1,"epoch":1797000000,"tz_min":60}
```
`epoch` sind Sekunden seit 1970 (UTC), `tz_min` die Abweichung der Ortszeit von UTC in Minuten.

### `session`: Claude-Sitzung anlegen oder aktualisieren
```json
{"t":"session","id":"5f1c…","name":"knobbi","where":"local","state":"working","since":1796999160,"text":"Schreibt den Displaytreiber."}
```
- `where`: `local` oder `cloud`
- `state`: `idle` (bereit), `working`, `waiting`, `done` oder `ended` (entfernen)
- `since`: Beginn des aktuellen Zustands (Epoch-Sekunden), optional
- `text`: letzte Zeile, die das Board in der Detailansicht zeigt, optional

Das Board zeigt höchstens 8 Sitzungen; die älteste erledigte fällt bei Bedarf heraus.

### `status`: Statusquelle für den Ring
```json
{"t":"status","key":"ci","label":"knobbi · main","color":"red"}
```
Jede Quelle (`key`) bekommt ein Segment im Ring am Ziffernblatt. `color` `""` entfernt sie.
knobd selbst setzt `{"key":"meeting","label":"Meeting läuft","color":"red"}`, solange am Mac ein
Meeting in Zoom, Teams oder Google Meet läuft, und entfernt es danach.

### `notify`: Benachrichtigung anzeigen
```json
{"t":"notify","kind":"claude_done","color":"orange","cap":"Claude Code · lokal","title":"knobbi ist fertig","body":"Treiber kompiliert, 3 Tests grün.","foot":"14 Min","haptic":10}
```
Das Board zeigt die Karte 8 Sekunden lang (Tippen schließt sie) und trägt sie in die Timeline ein.

### `ask`: Freigabe-Anfrage
```json
{"t":"ask","id":"a7","session":"5f1c…","title":"knobbi","tool":"Bash","detail":"npm test","timeout_s":110,"haptic":12}
```
Das Board zeigt *Ablehnen* und *Erlauben*; Vorauswahl ist immer *Ablehnen*.
Die Antwort kommt als `decision` zurück. Läuft `timeout_s` ab, schließt das Board die Karte
ohne Antwort.

### `ask_cancel`: Anfrage zurückziehen
```json
{"t":"ask_cancel","id":"a7"}
```
Wenn die Anfrage anders beantwortet wurde (z. B. im Terminal) oder abgelaufen ist.

### `timeline`: kommende Termine ersetzen
```json
{"t":"timeline","items":[{"at":1797001200,"color":"yellow","title":"Weekly Sync","sub":"Zoom · 30 Min"}]}
```
Ersetzt alle zukünftigen Einträge; vergangene Einträge und Benachrichtigungen bleiben.

### `context`: aktives Programm und Deck-Aktionen
```json
{"t":"context","app":"Mac","actions":[
  {"id":"play","label":"Play / Pause","kind":"media","media":"play_pause","icon":"play","color":"green"},
  {"id":"volume","label":"Lautstärke","kind":"dial","left":"vol_down","right":"vol_up","icon":"volume","color":"orange"},
  {"id":"hand","label":"Hand heben","kind":"keys","keys":"alt+z","icon":"hand","color":"yellow"},
  {"id":"mic","label":"Mikrofon","kind":"mic","icon":"mic","color":"green"}
]}
```
Das Board zeigt die Aktionen als Tasten im Kreis. `icon` ist ein Symbol aus `protocol.ICONS` (sonst
die ersten Buchstaben der Beschriftung), `color` eine Farbe wie bei `status`.

- `kind:"keys"`: Das Board sendet das Tastenkürzel selbst als USB-Tastatur.
  Erlaubt sind `cmd`, `shift`, `alt` (Option), `ctrl` plus eine Taste
  (`a`–`z`, `0`–`9`, `f1`–`f12`, `space`, `enter`, `esc`, `tab`, `backspace`,
  `up`, `down`, `left`, `right`). Die Tasten sind Positionen auf der Tastatur; knobd rechnet
  US-Kürzel auf die Tastaturbelegung des Macs um (bei QWERTZ tauschen `y` und `z`).
- `kind:"media"`: Das Board sendet eine Medientaste: `play_pause`, `next`, `prev`,
  `vol_up`, `vol_down`, `mute`.
- `kind:"dial"`: Tippen macht den Knopf zum Drehrad fürs Programm: Jede Raststufe sendet `left`
  bzw. `right` (ein Tastenkürzel oder eine Medientaste), bis zum nächsten Tippen oder Zurück.
- Jede andere Art (`run`, `open`, `shortcut`, `mic`, `multi`, `http`): Das Board meldet `action`,
  knobd erledigt sie auf dem Mac.

Höchstens 8 Aktionen, Beschriftung höchstens 32 Zeichen.

### `deck_state`: Zustand der Tasten
```json
{"t":"deck_state","states":{"play":{"on":true,"icon":"pause","label":"Pause"},
  "mic":{"on":true,"icon":"mic-off","color":"red","label":"Mikrofon ist aus"}}}
```
Für Tasten mit `state` in der Konfiguration. `icon`, `color` und `label` ersetzen die der Taste,
solange der Zustand gilt; ohne `color` ist eine Taste mit `on:false` grau. Ein neues `context`
löscht alle Zustände; knobd schickt sie danach neu.

### `press`: eine Taste für knobd tippen
```json
{"t":"press","keys":"cmd+t"}
{"t":"press","media":"next"}
```
Ein Schritt eines Ablaufs (`kind:"multi"`): knobd kann selbst nicht tippen, das Board schon.

### `knobd_res`: Antwort an den Deck-Editor
```json
{"t":"knobd_res","ref":"3","res":{"ok":true,"profiles":[…]}}
```
Antwort auf `knobd_req` (siehe unten). Darf wie `widget_*` bis 8 KB lang sein.

knobd schickt `context`, wenn ein anderes Programm nach vorne kommt und dadurch ein anderes Profil
gilt. Läuft ein Meeting, gilt stattdessen das Profil des Meetings (`app` ist dann `Zoom`, `Teams`
oder `Google Meet`), egal welches Programm vorne ist. Die Tasten gehen trotzdem an das Programm
im Vordergrund, weil das Board sie als USB-Tastatur sendet.

### `volume`: Lautstärke des Macs
```json
{"t":"volume","level":35,"muted":false}
```
knobd schickt sie bei jeder Änderung; die Seite „Lautstärke“ zeigt den echten Wert. Ändern tut der
Knopf sie mit den Lautstärketasten seiner USB-Tastatur.

### `energy_cfg`: Wechselrichter und Wallbox setzen
```json
{"t":"energy_cfg","wr1":"192.168.1.51:502","wr2":"","goe":"192.168.1.60","unit":1}
```
Wie Gerät → Energie in der Web-App (`knobctl energie`). Das Board antwortet mit einem `log`.

### `haptic`: nur vibrieren
```json
{"t":"haptic","effect":1}
```

### `ping`
```json
{"t":"ping"}
```

### `wifi`: WLAN setzen (nur USB)
```json
{"t":"wifi","ssid":"Heimnetz","pass":"geheim123"}
```
Das Board speichert das Netz und verbindet sich sofort, ohne Neustart und ohne Hotspot. `ssid` höchstens
32 Zeichen, `pass` leer (offenes Netz) oder 8 bis 64 Zeichen. Leere `ssid` vergisst das Netz. Das Board
antwortet mit `wifi_status` und meldet danach jede Änderung von selbst. knobd schickt `wifi` nur über USB,
weil ein Wechsel die WLAN-Verbindung kappen würde, über die es gerade spricht (`knobctl wifi`).

### `wifi_status`: WLAN-Zustand abfragen
```json
{"t":"wifi_status"}
```

### `net_key`: WLAN-Zugang abfragen (nur USB)
```json
{"t":"net_key"}
```
Das Board antwortet nur über USB mit Adresse und Kopplungscode, damit knobd ohne Kabel über
WLAN weitermachen kann:
```json
{"t":"net_key","host":"knobbi.local","ip":"192.168.1.50","code":"1234-5678"}
```
Wer das Kabel hat, könnte das Board ohnehin neu flashen; über WLAN gibt es den Code nicht.

### `bootloader`: bereit zum Flashen per Kabel (nur USB)
```json
{"t":"bootloader"}
```
Das Board übergibt den USB-Port an den eingebauten USB-JTAG-Baustein des ESP32-S3 und läuft weiter,
ohne Antwort. Es meldet sich dann wie ab Werk als „USB JTAG/serial debug unit“; esptool bzw.
`idf.py flash` setzen es selbst in den Download-Modus und danach in die neue Firmware
(`knobctl bootloader`, `firmware/flash.sh`). Aus- und wieder Einschalten macht es rückgängig.
Über WLAN wird die Nachricht ignoriert.

### Widgets: `widget_install`, `widget_remove`, `widget_list`, `widget_data`
```json
{"t":"widget_install","ref":"w3","spec":{"knobbi_widget":1,"id":"wetter", "...": "..."}}
{"t":"widget_remove","ref":"w4","id":"wetter"}
{"t":"widget_list","ref":"w5"}
{"t":"widget_data","id":"build","data":{"status":"grün"}}
```
Format der Widgets: [widgets.md](widgets.md). Widget-Nachrichten dürfen bis zu 8192 Byte lang sein.
Die ersten drei beantwortet das Board mit `widget_result` bzw. `widget_list` und demselben `ref`.
`widget_data` füllt ein Widget mit `"source": {"push": true}` und hat keine Antwort.

knobd füllt diese Push-Widgets von selbst, ob sie installiert sind oder nicht (das Board zeigt
nur Daten für installierte Widgets):

| `id` | Daten | wann |
|---|---|---|
| `spotify` | laufender Titel aus Spotify, Musik oder dem Webplayer | bei Änderung, alle paar Sekunden |
| `mac` | `cpu`, `ram` (Prozent), `ram_gb`, `ram_total_gb`, `thermal` (0–3), `waerme`, `akku_temp`, `temp`, `farbe`, `updated` | alle 5 s bei Änderung, sonst jede Minute |

## Board → Mac

### `hello`: nach dem Start und nach jedem Öffnen des Ports
```json
{"t":"hello","v":1,"fw":"0.1.0","w":360,"h":360,"ntfy":true}
```
knobd antwortet mit `sync`, allen Sitzungen, Status-Quellen, `timeline` und `context`.
`ntfy: true` heißt: Das Board hat selbst einen ntfy-Kanal abonniert. knobd zeigt seine
eigenen ntfy-Meldungen dann nicht noch einmal an.

### `decision`: Antwort auf `ask`
```json
{"t":"decision","id":"a7","allow":true}
```

### `action`: Deck-Aktion ausgelöst
```json
{"t":"action","app":"Terminal","id":"test","kind":"run"}
```
Bei `keys` und `media` dient die Meldung nur dem Protokoll; das Board hat die Taste schon gesendet.
Drehräder melden nichts.

### `knobd_req`: Anfrage des Deck-Editors
```json
{"t":"knobd_req","ref":"3","req":{"op":"deck_list"}}
```
Die Web-App des Boards (Reiter „Deck“) schickt ihre Anfragen an `POST /api/deck`; das Board reicht
sie so an knobd weiter und gibt `res` aus `knobd_res` zurück (höchstens 4 Sekunden Wartezeit).
`op` ist `deck_list`, `deck_get` (`name`), `deck_put` (`profile`, `old_name`) oder `deck_reset`
(`name`). Gespeichert wird in `deck.json` neben `config.toml`. Aktionen, die einen Befehl oder eine
Web-Anfrage auf dem Mac ausführen (`run`, `http`, Abläufe damit, `state = "cmd:…"`), nimmt knobd
über diesen Weg nicht an; solche aus `config.toml` zeigt der Editor gesperrt und ohne Befehl.

### `pong`, `log`
```json
{"t":"pong"}
{"t":"log","level":"warn","msg":"Touch-Controller antwortet nicht"}
```

### `wifi_status`: WLAN-Zustand
```json
{"t":"wifi_status","state":"online","ssid":"Heimnetz","ip":"192.168.1.7","reason":0}
```
`state` ist `off`, `connecting` oder `online`. `reason` ist der Grund des letzten Fehlschlags
(`wifi_err_reason_t` von ESP-IDF, z. B. `15` falsches Passwort, `201` Netz nicht gefunden), `0` wenn online.

### `widget_result`, `widget_list`: Antwort auf Widget-Anfragen
```json
{"t":"widget_result","ref":"w3","id":"wetter","ok":true}
{"t":"widget_result","ref":"w4","id":"x","ok":false,"error":"Kein Widget mit dieser id."}
{"t":"widget_list","ref":"w5","widgets":[{"id":"wetter","name":"Wetter","type":"big","status":"vor 3 min","error":false}]}
```
