# Hardware: Waveshare ESP32-S3-Knob-Touch-LCD-1.8

Quellen: [Waveshare-Wiki](https://www.waveshare.com/wiki/ESP32-S3-Knob-Touch-LCD-1.8), Waveshare-Beispielcode
(ESP-IDF und Arduino), Datenblätter von ST77916, CST816S und DRV2605L. Wo der Beispielcode und
die Datenblätter abweichen, gilt hier das Datenblatt (siehe Haptik).

| Teil | Chip | Anschluss |
|---|---|---|
| SoC | ESP32-S3R8, 16 MB Flash, 8 MB Octal-PSRAM | – |
| Zweiter Chip | ESP32-U4WDH (Audio, Bluetooth Classic), eigener Encoder-Eingang | per USB-C nur in der anderen Steckrichtung, über USB-Seriell-Wandler |
| Display 1,8″ rund, 360 × 360 | ST77916 | QSPI an SPI2: CS 14, CLK 13, D0–D3 15–18, RST 21 |
| Hintergrundlicht | – | GPIO 47, PWM (aktiv high) |
| Touch | CST816S, I²C 0x15 | SDA 11, SCL 12, INT 9, RST 10 |
| Vibration | DRV2605L, I²C 0x5A, mit LRA-Motor | am selben I²C-Bus |
| Drehknopf | Encoder ohne Taster | A = GPIO 8, B = GPIO 7 |
| Audio | DAC über I²S, umgeschaltet per CH445P | GPIO 0 schaltet |
| Akku-Messung | Spannungsteiler 10k/10k (halbe Spannung) | GPIO 1 (ADC1, Kanal 0) |

## Eigenheiten

- **Display:** 40 MHz QSPI, 32-Bit-Befehle. Farben als RGB565 mit vertauschten Bytes.
  Zeichenbereiche müssen auf einem geraden Pixel beginnen und auf einem ungeraden enden; die
  Firmware rundet jeden Bereich entsprechend. Es gibt keine Tearing-Leitung.
- **Drehknopf:** Kein Quadratur-Encoder. Jede Raste erzeugt einen Puls auf genau einer der beiden
  Leitungen (Puls auf A = +1, auf B = −1). Die Firmware fragt alle 3 ms ab und entprellt über zwei Abfragen.
  Einen Druck-Taster hat der Knopf nicht; „Bestätigen“ ist deshalb ein Tipp auf den Bildschirm.
- **Haptik:** Der Motor ist ein LRA. Der Waveshare-Beispielcode stellt den DRV2605L auf ERM ein;
  richtig ist der LRA-Modus (FEEDBACK Bit 7) mit Effekt-Bibliothek 6.
- **USB-C:** Je nach Steckrichtung ist ein anderer Chip mit dem Port verbunden: das native USB des
  ESP32-S3 (Knobbi-Firmware) oder ein USB-Seriell-Wandler zum ESP32-U4WDH. Für die Knobbi-Firmware
  ggf. den Stecker am Board drehen.
- **Tasten:** Es gibt eine BOOT-Taste und einen Ein/Aus-Schalter, aber keine RESET-Taste.
  Flash-Modus: BOOT halten und dabei einschalten, oder `knobctl bootloader`.
- **Strom:** Es gibt keinen Selbsthalte-Pin; das Board läuft, solange Strom anliegt.
- **Akku:** GPIO 1 misst hinter dem Teiler den Akku, mit USB-Strom aber rund 4,6 V. Die Firmware
  nimmt alles über 4,35 V als „lädt“. Ohne Kabel misst sie den Akku (voll 4,2 V, leer 3,3 V) und
  rechnet mit der üblichen LiPo-Kurve in Prozent um. Wird das Kabel im Akkubetrieb gezogen, meldet
  der USB-Bus nicht immer ein Suspend; die Firmware erkennt das Abziehen deshalb am Spannungssprung.
