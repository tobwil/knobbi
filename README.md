# Knobbi

Ein runder Drehknopf mit Bildschirm für den Schreibtisch, im Stil der Pebble-Uhren: Er zeigt, was
Claude Code gerade tut, lässt dich Freigaben am Knopf erteilen und dient nebenbei als kleines
Stream Deck für den Mac. Gebaut für das
[Waveshare ESP32-S3-Knob-Touch-LCD-1.8](https://www.waveshare.com/esp32-s3-knob-touch-lcd-1.8.htm)
(360 × 360 Pixel, Touch, Drehknopf, Vibrationsmotor, WLAN).

```
 Claude Code (lokal) ──hooks──▶ knobctl ──▶ knobd ──USB oder WLAN──▶ Knobbi
 Claude Code (Cloud) ──hook──▶ ntfy ─────────────────────────────────▲
 eigene Skripte, Server, Smart Home ──▶ ntfy ───────────────────────┘
```

## So sieht er aus

Screenshots direkt vom Board (`knobctl screenshot`), jede Seite gegen den runden Rand geprüft.

| <img src="docs/screenshots/deck.png" width="180" alt="Deck mit Tasten im Kreis (Profil Claude)"> | <img src="docs/screenshots/deck-drehrad.png" width="180" alt="Deck im Drehrad-Modus (Lautstärke)"> | | |
|---|---|---|---|
| Deck: Tasten im Kreis (Claude) | Deck: Drehrad für die Lautstärke | | |
| <img src="docs/screenshots/uhr.png" width="180" alt="Ziffernblatt „Fenster“"> | <img src="docs/screenshots/wetter.png" width="180" alt="Wetter mit Vorhersage"> | <img src="docs/screenshots/augen.png" width="180" alt="Augen im Standby"> | <img src="docs/screenshots/claude.png" width="180" alt="Claude-Sitzungen"> |
| Ziffernblatt „Fenster“ | Wetter mit Vorhersage | Augen im Standby | Claude-Sitzungen |
| <img src="docs/screenshots/timeline.png" width="180" alt="Timeline"> | <img src="docs/screenshots/nachrichten.png" width="180" alt="Nachrichten (RSS)"> | <img src="docs/screenshots/lesemodus.png" width="180" alt="Lesemodus mit ganzem Artikel"> | <img src="docs/screenshots/hacker-news.png" width="180" alt="Hacker News"> |
| Timeline | Nachrichten (RSS) | Lesemodus mit ganzem Artikel | Hacker News |
| <img src="docs/screenshots/spotify.png" width="180" alt="Spotify"> | <img src="docs/screenshots/mac.png" width="180" alt="Mac-Auslastung"> | <img src="docs/screenshots/lautstaerke.png" width="180" alt="Lautstärke"> | |
| Spotify | Mac-Auslastung | Lautstärke | |

## Was es kann

- **Ziffernblatt „Fenster“:** oben ein Fenster aufs Live-Wetter (Regen fällt, Schnee treibt,
  Wolken ziehen, Sonne und Mond stehen dort, wo sie gerade wirklich stehen), unten die Uhrzeit groß
  auf dem Horizont, tagsüber hell, abends dunkel. Claude-Status als kleine Pille im Himmel.
- **Augen im Standby:** Nach der eingestellten Zeit schauen zwei Augen aus dem Dunkel. Farbe und
  Bewegung zeigen, was los ist: Claude arbeitet, wartet, ist fertig, Musik läuft, oder einfach
  Ruhe. Drehen lässt sie folgen, Tippen weckt.
- **Claude-Seite:** alle Sitzungen, lokal und in der Cloud, mit Zustand (arbeitet, wartet, fertig)
  und der letzten Antwort.
- **Freigaben am Knopf:** Fragt eine lokale Sitzung nach einer Erlaubnis, erscheint die Anfrage am
  Board. Drehen wählt, Tippen bestätigt. Antwortest du nicht, fragt Claude wie gewohnt im Terminal.
- **Benachrichtigungen** über [ntfy](https://ntfy.sh), mit Vibration je nach Art; lange Texte im
  Lesemodus, der Knopf scrollt.
- **Deck wie ein Stream Deck:** bis zu 8 farbige Tasten mit Symbol im Kreis, passend zum Programm
  vorne (Claude, Browser, Terminal, Zoom, Teams, Meet, Musik, sonst Mac). Antippen löst aus, Drehen
  wählt. Drehrad-Tasten geben den Knopf ans Programm (Lautstärke, Tabs, Scrollen). Tasten zeigen
  Live-Zustände (spielt, Ton aus, Mikrofon aus). Aktionen: Tastenkürzel, Medientasten, App oder
  Link öffnen, Apple-Kurzbefehle, Mikrofon an/aus, Abläufe aus mehreren Schritten, Befehle und
  Web-Anfragen (z. B. an die Wallbox). Eingerichtet wird im Reiter „Deck“ der Web-App. Die Tasten
  tippt das Board als USB- oder Bluetooth-Tastatur. Die Seite Lautstärke zeigt und regelt die des Macs.
- **Ohne Kabel und mit mehreren Macs:** Daten über WLAN, Tasten über Bluetooth. Mehrere Macs sind
  gleichzeitig verbunden; der Knopf folgt dem Mac, an dem du gerade arbeitest.
- **Widgets:** Wetter mit Vorhersage, Spotify (Cover, Laufzeit, Steuerung, auch der Webplayer),
  Claude-Status, GitHub Actions, Abfahrten, Strompreis, Home Assistant, Hacker News, Nachrichten
  aus jedem RSS- oder Atom-Feed (ganz lesbar), amtliche Warnungen (NINA), Flusspegel,
  Luftqualität, Krypto, Sonne, Kalender, PV-Anlage und Wallbox, Bild und GIF des Tages und ein
  Fokus-Timer. PV und Wallbox liest der Knobbi selbst im Heimnetz (Sungrow per Modbus, go-e per
  HTTP), nur lesend. Eigene Widgets sind kleine JSON-Dateien; ein Editor zeigt sie live auf einem
  runden Vorschau-Display, und Claude kann sie bauen.
- **Web-App auf dem Knobbi** (`http://knobbi.local`): Widgets aus dem Katalog installieren,
  sortieren, ein- und ausschalten, eigene bauen; Helligkeit, Standby, WLAN, ntfy, Energie mit
  Netzsuche, und knobd für jeden Mac per `curl … | bash`.
- **Einstellungen am Gerät:** WLAN suchen und mit dem Zeichenrad verbinden, Helligkeit, Standby,
  Vibration, QR-Code zur Web-App.
- **Updates** über WLAN (`knobctl ota`) oder per Kabel ohne BOOT-Taste (`firmware/flash.sh`).

## Auch ohne Computer

Das Board braucht im Alltag keinen Mac. Es wählt sich in dein bestehendes WLAN ein; eingerichtet
wird das einmal vom Mac aus über das USB-Kabel:

```bash
knobctl wifi "Heimnetz"      # fragt das Passwort verdeckt ab
```

Danach holt sich der Knobbi die Uhrzeit aus dem Netz und abonniert ntfy selbst. Cloud-Sitzungen von
Claude Code und alle anderen ntfy-Meldungen kommen dann direkt an, auch wenn der Mac aus ist.

Oder direkt am Knobbi: Einstellungen → WLAN → Netz wählen, Passwort mit dem Zeichenrad eingeben
(drehen wählt das Zeichen, tippen übernimmt es).

Für ntfy und die Zeitzone gibt es außerdem den Einrichtungs-Hotspot (Einstellungen → Hotspot) (Name
und Passwort stehen auf dem Display). Mit dem Handy verbinden, `http://192.168.4.1` öffnen und dort
WLAN, optional einen ntfy-Kanal (Server, Kanal, Token) und die Zeitzone eintragen.

Ist knobd auf dem Mac installiert, verbindet es sich per USB oder per WLAN (`knobbi.local`, mit dem
Kopplungscode vom Display). Hat das Board schon einen eigenen ntfy-Kanal, überlässt knobd ihm die
Meldungen, damit nichts doppelt erscheint.

Noch nicht fertig: Medientasten über Bluetooth. Bis dahin laufen Tastenkürzel und Medientasten über USB.

## Web-App auf dem Knobbi

Ist der Knobbi im WLAN, erreichst du ihn im Browser unter `http://knobbi.local` (oder über die IP,
die er unter Einstellungen → Web-App zusammen mit einem QR-Code zeigt). Anmelden mit dem
Kopplungscode vom Display. Dort: Widgets aus dem Katalog installieren, ein- und ausschalten,
sortieren und bearbeiten; eigene Widgets im Editor bauen und mit einem Klick installieren;
Helligkeit, Standby, Vibration, Zeitzone, WLAN und ntfy einstellen.

## Bestandteile

| Ordner | Inhalt |
|---|---|
| [`firmware/`](firmware/) | ESP-IDF-Firmware (C, LVGL 9): Display, Touch, Knopf, Vibration, USB, WLAN, ntfy |
| [`knobd/`](knobd/) | Mac-Dienst und `knobctl` (Python): Claude-Code-Hooks, Deck-Profile, ntfy |
| [`widgets/`](widgets/) | empfohlene Widgets, Editor, Vorlagen-Engine und Tests |
| [`simulator/`](simulator/) | Browser-Vorschau der Oberfläche mit Protokoll-Log |
| [`docs/protocol.md`](docs/protocol.md) | Nachrichten zwischen Mac und Board |
| [`docs/widgets.md`](docs/widgets.md) | Widget-Format |
| [`docs/hardware.md`](docs/hardware.md) | Pins, Chips und Eigenheiten des Boards |

## Schnellstart

1. **Firmware flashen:** siehe [`firmware/README.md`](firmware/README.md).
2. **Mac:** `./knobd/scripts/install-macos.sh`, danach die Hooks eintragen, siehe
   [`knobd/README.md`](knobd/README.md).
3. **WLAN einrichten:** `knobctl wifi "Heimnetz"`, wie oben unter „Auch ohne Computer“ beschrieben.
4. **Cloud-Sitzungen:** den Cloud-Hook ins Repository legen und `KNOBBI_NTFY_TOPIC` in der
   Cloud-Umgebung setzen, ebenfalls in [`knobd/README.md`](knobd/README.md).

## Lizenz der Schriften

Barlow Condensed steht unter der SIL Open Font License (`firmware/main/fonts/OFL-BarlowCondensed.txt`),
JetBrains Mono (`OFL-JetBrainsMono.txt`) und Anton (`OFL-Anton.txt`) ebenfalls.
