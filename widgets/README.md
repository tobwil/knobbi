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

`samples/` enthält echte Antworten der APIs (Stand Dezember 2026); bei `abfahrten`, `github-actions`
und `home-assistant` sind es nachgebaute Antworten im Format der API.
