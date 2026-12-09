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
| [`pv.json`](pv.json) | Solarleistung, Hausverbrauch, Netz; Ring wenn das Auto mit Sonne lädt | go-e PV Controller (Heimnetz) | nein |
| [`wallbox.json`](wallbox.json) | Ladeleistung und geladene kWh, Meldung wenn voll oder Fehler | go-e Wallbox, lokale API v2 | nein |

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

`pv.json` liest `/api/state` vom go-e PV Controller (Port 8088), `wallbox.json` die go-e direkt
(`/api/status`, in der go-e-App „Lokale HTTP API v2“ einschalten). Beides läuft im Heimnetz über
`http://`; unterwegs zeigen die Widgets den letzten Stand.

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
