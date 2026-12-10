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
`knobbi.local` mit dem Dienst `_knobbi._tcp`. Es nimmt eine Verbindung gleichzeitig an;
eine neue ersetzt die alte (z. B. nach dem Aufwachen des Macs).

Die erste Zeile muss der Kopplungscode sein, den das Board unter Einstellungen → Info zeigt:
```json
{"t":"auth","token":"1234-5678"}
```
Stimmt er, antwortet das Board mit `hello` und es geht weiter wie über USB. Sonst schickt
es `{"t":"auth_failed"}` und trennt. Kommt nach 10 Sekunden kein `auth`, trennt es ebenfalls.
Der Code schützt vor fremden Geräten im selben Netz; die Verbindung selbst ist nicht verschlüsselt.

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
{"t":"context","app":"Zoom","actions":[
  {"id":"mute","label":"Mikrofon stumm","kind":"keys","keys":"cmd+shift+a"},
  {"id":"next","label":"Nächster Titel","kind":"media","media":"next"},
  {"id":"test","label":"Tests starten","kind":"run"}
]}
```
- `kind:"keys"`: Das Board sendet das Tastenkürzel selbst als USB-Tastatur.
  Erlaubt sind `cmd`, `shift`, `alt` (Option), `ctrl` plus eine Taste
  (`a`–`z`, `0`–`9`, `f1`–`f12`, `space`, `enter`, `esc`, `tab`, `backspace`,
  `up`, `down`, `left`, `right`).
- `kind:"media"`: Das Board sendet eine Medientaste: `play_pause`, `next`, `prev`,
  `vol_up`, `vol_down`, `mute`.
- `kind:"run"`: Das Board meldet `action`, knobd führt den hinterlegten Befehl aus.

Höchstens 8 Aktionen, Beschriftung höchstens 32 Zeichen.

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
| `claude-nutzung` | `fuenf_h`, `woche` (Prozent), `fuenf_h_reset`, `woche_reset` (Unix-Zeit), `farbe`, `updated` | wenn `knobctl statusline` oder die Nutzungs-API (alle 5 Min.) neue Werte bringt; jede Minute nach Neuverbindung oder Ablauf eines Fensters |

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
