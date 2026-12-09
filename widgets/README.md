# Widgets

Fertige Widgets für den Knobbi. Format und Vorlagen-Regeln: [`docs/widgets.md`](../docs/widgets.md).
Im [Editor](editor/) lassen sie sich mit Beispieldaten ansehen, anpassen und exportieren.

| Datei | Zeigt | Quelle | Schlüssel nötig |
|---|---|---|---|
| [`wetter.json`](wetter.json) | Temperatur, Wetterlage, Tiefst-/Höchstwert | Open-Meteo | nein |
| [`claude-status.json`](claude-status.json) | Störungen bei Claude (oder jeder Statuspage-Seite), Ring + Alarm | status.claude.com | nein |
| [`github-actions.json`](github-actions.json) | letzte CI-Läufe eines Repos, Ring + Alarm bei Rot | GitHub API | nur für private Repos |
| [`hacker-news.json`](hacker-news.json) | Titelseite | HN Algolia API | nein |
| [`home-assistant.json`](home-assistant.json) | Zustand einer Entität | Home Assistant | ja (Token) |
| [`abfahrten.json`](abfahrten.json) | nächste Abfahrten einer Haltestelle, Verspätung als Farbe | db.transport.rest | nein |
| [`strompreis.json`](strompreis.json) | Börsenstrompreis jetzt und nächste Stunde | aWATTar | nein |
| [`fokus.json`](fokus.json) | Fokus-Timer mit Vibration am Ende | – | – |
| [`nachrichten.json`](nachrichten.json) | Schlagzeilen aus jedem RSS- oder Atom-Feed | tagesschau.de (einstellbar) | nein |
| [`heise.json`](heise.json) | heise-online-Meldungen (Atom-Feed) | heise.de | nein |
| [`warnungen.json`](warnungen.json) | amtliche Warnungen für deinen Kreis (Wetter, Hochwasser, Bevölkerungsschutz), Ring + Alarm | NINA / warnung.bund.de | nein |
| [`pegel.json`](pegel.json) | Wasserstand eines Flusspegels als Bogen, Ring bei Hochwasser | Pegelonline (WSV) | nein |
| [`luftqualitaet.json`](luftqualitaet.json) | Europäischer Luftqualitätsindex und Feinstaub | Open-Meteo | nein |
| [`krypto.json`](krypto.json) | Bitcoin und Ethereum in Euro, Änderung in 24 h | CoinGecko | nein |
| [`sonne.json`](sonne.json) | Sonnenauf- und -untergang, Tageslicht | Open-Meteo | nein |
| [`bild-des-tages.json`](bild-des-tages.json) | Bing-Bild des Tages über den ganzen Bildschirm | Bing | nein |
| [`gif-des-tages.json`](gif-des-tages.json) | animiertes GIF aus den GIPHY-Trends, einmal am Tag | GIPHY | ja (kostenlos) |
| [`kalender.json`](kalender.json) | nächste Termine, Ring und Erinnerung 10 min vorher | Google Kalender über Apps Script | eigener Schlüssel |
| [`spotify.json`](spotify.json) | Cover, Titel und Band von Spotify oder Musik | knobd auf dem Mac | – |
| [`mac.json`](mac.json) | CPU-Last als Bogen, Arbeitsspeicher, Wärme bzw. Akkutemperatur | knobd auf dem Mac | – |
| [`claude-nutzung.json`](claude-nutzung.json) | verbrauchter Anteil am 5-Stunden- und Wochenlimit des Claude-Abos | Claude Code → `knobctl statusline` → knobd | – |
| [`pv.json`](pv.json) | Solarleistung, Einspeisung oder Bezug, Haus, Akku; Ring wenn das Auto lädt | Knobbi selbst: Sungrow per Modbus TCP | nein |
| [`wallbox.json`](wallbox.json) | lädt seit wann, Leistung, Phasen, Ampere, kWh; Meldung wenn voll oder Fehler | Knobbi selbst: go-e, lokale API v2 | nein |

## Installieren

```bash
knobctl widget add widgets/wetter.json --set ort=Hamburg --set lat=53.55 --set lon=9.99
knobctl widget list
knobctl widget remove wetter
```

Ohne Mac: `http://knobbi.local/widgets` öffnen, das JSON aus dem Editor einfügen und den
Kopplungscode vom Display eingeben.

## Testen

```bash
node widgets/tests/run.js       # Engine (JavaScript) und alle Widgets gegen ihre Beispieldaten
firmware/test/run.sh            # dieselben Testfälle gegen die C-Engine der Firmware
```

`samples/` enthält echte Antworten der APIs (Stand Dezember 2026); bei `abfahrten`, `github-actions`,
`home-assistant`, `gif-des-tages`, `kalender`, `spotify`, `pv` und `wallbox` sind es nachgebaute
Antworten im Format der API. Feeds liegen als `.xml` dort,
gekürzt auf sechs Einträge.

## Kalender (ohne Mac)

Der Knobbi liest Google Kalender über ein kleines Google-Apps-Script in deinem eigenen Konto, das
die nächsten Termine als JSON ausgibt: [`apps-script/kalender.gs`](apps-script/kalender.gs).
Einrichtung steht oben in der Datei (Web-App bereitstellen, Schlüssel setzen). Dann:

```bash
knobctl widget add widgets/kalender.json --set url=script.google.com/macros/s/…/exec --set key=…
```

## Spotify

Spotify kennt nur der Mac: knobd fragt Spotify (oder Musik) alle drei Sekunden nach dem Titel und
schickt ihn an das Widget, das Cover füllt den Bildschirm. Abschalten mit `[spotify] enabled =
false` in der knobd-Konfiguration. Ohne Mac bleibt das Widget beim letzten Stand.

## PV und Wallbox

Die Werte holt der Knobbi selbst (`"source": {"local": "energie"}`), ohne Raspberry Pi oder
anderen Rechner: die Sungrow-Wechselrichter über Modbus TCP (Port 502), die go-e über ihre lokale
HTTP-API v2 (in der go-e-App einschalten). Er liest nur, er regelt nichts. Einrichten in der
Web-App unter Gerät → Energie (mit Netzsuche und Test); Felder in [`docs/widgets.md`](../docs/widgets.md).

## Animierte Symbole

Wetter, Sonne, PV, Wallbox und Börsenstrom zeigen ein animiertes Symbol neben dem Wert
(`view.icon`): Regen fällt, Schnee rieselt, es blitzt, die Batterie füllt sich beim Laden.
Welche Symbole es gibt, steht in [`docs/widgets.md`](../docs/widgets.md).

## Bilder

`view.type: "image"` zeigt ein JPEG oder GIF über den ganzen Bildschirm (siehe
[`docs/widgets.md`](../docs/widgets.md)). Der Editor lädt Bilder direkt von ihrer Adresse; klappt
das nicht, lädt der Knobbi sie trotzdem.

## Nachrichten aus jedem Feed

`nachrichten.json` liest jeden RSS- oder Atom-Feed (`"format": "rss"`), die Adresse ist eine
Einstellung:

```bash
knobctl widget add widgets/nachrichten.json --set feed=www.spiegel.de/schlagzeilen/index.rss
```

Für mehrere Feeds die Datei kopieren und `id` und `name` ändern. Seiten ohne Feed brauchen
einen; eine reine JavaScript-Seite lässt sich nicht lesen.
