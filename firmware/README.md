# Knobbi-Firmware

ESP-IDF 5.4 · LVGL 9.2 · Ziel: ESP32-S3 (Waveshare ESP32-S3-Knob-Touch-LCD-1.8)

## Bauen und flashen

```bash
. ~/esp/esp-idf/export.sh        # oder wo ESP-IDF installiert ist
cd firmware
idf.py set-target esp32s3        # nur beim ersten Mal
idf.py build
idf.py -p /dev/cu.usbmodem1101 flash monitor
```

Die Komponenten (LVGL, ST77916-Treiber, TinyUSB, mDNS) lädt `idf.py` beim ersten Build selbst.

**Zum Flashen:** Der USB-C-Stecker des Boards ist je nach Ausrichtung mit einem anderen Chip
verbunden: in der einen mit dem ESP32-S3 (für die Knobbi-Firmware), in der anderen über einen
USB-Seriell-Wandler mit dem zweiten Chip, einem ESP32 für Audio und Bluetooth. Zeigt
`esptool chip-id` „ESP32“ statt „ESP32-S3“, den Stecker am Board umdrehen.

**Update über WLAN (OTA):** Ist der Knobbi im WLAN, braucht es kein Kabel:

```bash
idf.py build
knobctl ota firmware/build/knobbi.bin      # fragt nach dem Kopplungscode, falls nicht in der Konfiguration
```

Der Flash hat zwei App-Slots. Die neue Firmware landet im freien Slot; kommt sie nicht hoch, startet der
Bootloader beim nächsten Einschalten wieder die alte. Ab Firmware 0.2.0 (mit dieser Partitionstabelle).
Wer von 0.1.0 kommt, muss einmal per Kabel flashen; dabei gehen installierte Widgets verloren, WLAN und
Kopplungscode bleiben.

**Per Kabel:** Läuft schon die Knobbi-Firmware, kann esptool das Board nicht selbst in den Flash-Modus schalten,
weil der USB-Port dann von der Firmware (TinyUSB) bedient wird. Darum zuerst:

```bash
firmware/flash.sh                # knobctl bootloader + esptool, ohne BOOT-Taste
```

`knobctl bootloader` übergibt den USB-Port an den USB-JTAG-Baustein des Chips; danach geht auch
`idf.py -p /dev/cu.usbmodem… flash` wie bei einem neuen Board.

Ohne knobd oder mit älterer Firmware: BOOT-Taste gedrückt halten, das Board mit dem Schalter aus- und
wieder einschalten, BOOT loslassen. Eine eigene RESET-Taste hat das Board nicht.

Nach dem Flashen meldet sich das Board als „Knobbi“ mit serieller Schnittstelle (für knobd) und
Tastatur (für das Deck). Die Log-Ausgabe läuft über UART0, nicht über die USB-Schnittstelle der
Firmware; dafür den Stecker in der anderen Richtung einstecken (USB-Seriell-Wandler) oder die
UART-Pins nutzen.

## Aufbau

| Datei | Aufgabe |
|---|---|
| `main.c` | Start, Protokoll-Task (Zeilen von USB und WLAN) |
| `display.c` | ST77916 über QSPI, Hintergrundlicht, LVGL-Anbindung, Touch-Eingabe |
| `input.c` | I²C-Bus, Touch CST816S, Drehknopf |
| `haptics.c` | DRV2605L im LRA-Modus |
| `usb.c` | TinyUSB: CDC für knobd, HID für Tasten und Medientasten |
| `net.c` | WLAN, Einrichtungs-Hotspot mit Webformular, SNTP, mDNS, TCP für knobd, ntfy |
| `settings.c` | Einstellungen im NVS (WLAN, ntfy, Zeitzone, Kopplungscode) |
| `widget.c` | Widgets: Speicher (eigene NVS-Partition), Abruf, Statusring, Alarme, Timer |
| `widget_tpl.c` | Vorlagen-Engine der Widgets, Gegenstück zu `widgets/engine.js` |
| `model.c` | Zustand: Sitzungen, Status, Timeline, Overlays |
| `proto.c` | JSON-Nachrichten lesen und senden ([Protokoll](../docs/protocol.md)) |
| `ui.c` | Seiten und Overlays |
| `fonts/` | Barlow Condensed und JetBrains Mono, mit `lv_font_conv` erzeugt (inkl. Umlaute) |

## Tests ohne Board

```bash
firmware/test/run.sh     # Vorlagen-Engine gegen widgets/tests/vectors.json (gcc, mit ASan/UBSan)
```

## Bedienung

- **Drehen:** zwischen den Seiten wechseln (Uhr, Claude, Timeline, Widgets, Deck, Lautstärke, Verbindung),
  in Listen blättern, bei Anfragen wählen.
- **Tippen:** öffnen oder bestätigen. **Nach rechts wischen:** zurück.
- **Verbindung → Tippen:** Einrichtungs-Hotspot öffnen.

## Einstellungen zurücksetzen

```bash
idf.py -p /dev/cu.usbmodem1101 erase-flash flash
```
Danach startet das Board wieder im Einrichtungsmodus und erzeugt einen neuen Kopplungscode.
Widgets liegen in der Partition `widgets` und sind danach ebenfalls weg.
