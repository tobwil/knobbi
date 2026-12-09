# Ein Widget von Claude bauen lassen

Mit dieser Vorlage baut Claude aus deiner Idee und einer Beispielantwort deiner API ein fertiges
Knobbi-Widget.

**Am einfachsten im Editor:** [`widgets/editor/`](editor/index.html) öffnen, unter „Mit Claude bauen“
Idee, API-Adresse und Beispielantwort eintragen und „Prompt kopieren“ drücken. Den kopierten Text
an Claude schicken, das JSON aus der Antwort in den Editor einfügen und in der Vorschau prüfen.

**Von Hand:** Den Block unten kopieren und die drei Platzhalter ersetzen:

- `{{IDEE}}`: was das Widget zeigen soll, in ein paar Sätzen
- `{{API_URL}}`: die Adresse der API, gern mit Link zur Doku
- `{{BEISPIEL}}`: eine echte Antwort der API (im Browser öffnen und kopieren; lange Listen auf
  wenige Einträge kürzen)

Das Format selbst beschreibt [`docs/widgets.md`](../docs/widgets.md). Der Editor baut die Vorlage
beim Erzeugen (`python3 widgets/editor/build.py`) aus dieser Datei ein; nach Änderungen hier also
neu bauen.

````text
Bau mir ein Widget für den Knobbi. Der Knobbi ist ein runder Drehknopf mit 360×360-Display
(ESP32-S3). Ein Widget ist eine JSON-Datei im Format 1: Der Knobbi ruft die API selbst über WLAN ab,
füllt Vorlagen mit Platzhaltern aus der Antwort und zeigt das Ergebnis als eigene Seite. Es gibt
keinen Code im Widget, nur die Felder und Vorlagen unten.

## Meine Idee
{{IDEE}}

## API
{{API_URL}}

## Beispielantwort der API
```json
{{BEISPIEL}}
```

## Deine Aufgabe
- Antworte mit genau einem ```json-Codeblock, der ein gültiges Widget enthält. Kein weiterer Text.
- Wähle kurze, passende deutsche Beschriftungen (name, label, sub, empty, Einstellungen).
- Nutze nur Pfade, die in der Beispielantwort wirklich vorkommen. Erfinde keine Felder.
- Bleib unter 4096 Byte (kompaktes JSON).
- Bevorzuge APIs und Endpunkte ohne Schlüssel. Braucht die API einen Schlüssel, lege ihn als
  Einstellung mit "secret": true an und setze ihn mit {{cfg.<key>}} in URL oder Kopfzeile ein.
  Schreib nie echte Schlüssel ins Widget.
- Was Nutzer anpassen wollen (Ort, Haltestelle, Repository …), kommt in settings mit sinnvollem
  default. Nutze URL-Parameter der API, um die Antwort klein zu halten (höchstens 96 KB).
- Wähle die Ansicht, die am besten passt: eine Zahl → big oder gauge, mehrere Einträge → list.

## Format 1

Felder des Widgets:
- "knobbi_widget": immer 1 (Pflicht)
- "id": 1–15 Zeichen aus a–z, 0–9 und - (Pflicht)
- "name": Seitentitel, 1–24 Zeichen, besser höchstens 16 (Pflicht)
- "color": Akzentfarbe: orange, blue, green, red, yellow, gray oder white
- "settings": Liste von { "key", "label", "default", "hint", "secret" }. key: 1–15 Zeichen aus
  Buchstaben, Ziffern und _. Nur key und label sind Pflicht. In Vorlagen heißt eine Einstellung
  cfg.<key>.
- "source": { "url", "headers", "every" }. url beginnt mit https:// oder http:// und ist eine
  Vorlage (nur cfg.* und now). headers ist ein Objekt, die Werte sind Vorlagen. Sind alle
  Platzhalter einer Kopfzeile leer, wird sie weggelassen; so bleibt ein Token optional. every ist
  der Abrufabstand in Sekunden, mindestens 60, Standard 300. Die Antwort muss JSON sein.
  Ausnahme: "format": "rss" in source liest RSS- und Atom-Feeds. Der Knobbi macht daraus
  { "title", "items": [ { "title", "link", "date", "summary" } ] } mit höchstens 15 Einträgen;
  date ist Unix-Zeit (passt zu | ago), Texte sind ohne HTML.
- "view": was angezeigt wird (Pflicht), siehe unten
- "ring": { "color", "label" }: Segment im Statusring der Uhr. Ergibt color einen Farbnamen,
  erscheint das Segment; leer entfernt es.
- "alert": { "on", "title", "body", "color", "haptic" }: Wird on nach einem Abruf nicht leer und
  ist anders als beim vorigen Abruf, zeigt der Knobbi eine Karte mit title und body und vibriert
  (haptic, Standard 12; 14 = kräftig).

Ansichten ("view.type"):
- "big": eine große Zahl oder ein kurzes Wort. Felder: label (darüber, ca. 22 Zeichen), value
  (Pflicht), unit (klein rechts daneben, z. B. "°" oder " ct"), sub (darunter, bis 2 kurze Zeilen),
  color, icon. Werte nur aus Ziffern und : - . , % erscheinen sehr groß.
- "list": bis zu 6 Zeilen aus einem Array. Felder: items (Pfad zum Array, Pflicht, z. B. "hits"),
  where (Zeile nur, wenn das Ergebnis nicht leer ist), max (1–6, Standard 5), title (ca. 26
  Zeichen), sub (ca. 34 Zeichen), color (je Zeile), empty (Text, wenn keine Zeile übrig ist).
  In title, sub, color und where beziehen sich Pfade auf die Zeile; $. greift auf die ganze
  Antwort zu. Drehen blättert, Tippen zeigt die Zeile groß.
- "gauge": Wert als Bogen. Felder: value (Zahl, Pflicht), min und max (Zahlen oder Vorlagen,
  Standard 0 und 100), text (angezeigter Wert, Standard value, z. B. mit comma), unit, label,
  sub (eine Zeile), color, icon.
- "timer": Fokus-Timer ohne source. Feld: minutes (Vorlage, z. B. "{{cfg.minuten}}").
- icon (big und gauge, Vorlage): ein animiertes Symbol links neben dem Wert. Erlaubt sind nur
  sonne, mond, heiter, heiter-nacht, wolke, nebel, niesel, regen, schnee, gewitter,
  sonnenaufgang, sonnenuntergang, pv, laden, akku-voll, auto, blitz. Mit "-nacht" am Ende zeigen
  sonne und heiter den Mond. Leer oder unbekannt: kein Symbol. Nutze es, wo es passt, z. B.
  "{{weather_code | map:0=sonne,3=wolke,61=regen,*=wolke}}".
- "image": ein Bild über den ganzen runden Bildschirm, darunter eine Bildzeile. Felder: src
  (Vorlage, ergibt die Bildadresse, https://; JPEG oder GIF, höchstens 1,5 MB; kein progressives
  JPEG), label, sub. Ein neues Bild lädt der Knobbi, wenn src sich ändert.

Vorlagen: Text mit Platzhaltern {{ pfad | filter:argument | filter }}.
- Pfade: current.temperature_2m, hits.0.title, data.-1.price (negativ zählt vom Ende).
  cfg.<key> ist eine Einstellung, now die aktuelle Zeit in Sekunden, $. die ganze Antwort.
- Fehlt ein Wert, ist der Platzhalter leer. Zahlen erscheinen ohne überflüssige Nachkommastellen,
  true/false als Text, Objekte und Arrays als leerer Text.
- Farben (color) sind Vorlagen, die einen der Farbnamen ergeben; leer heißt Akzentfarbe.

Filter:
- round, round:N: auf N Nachkommastellen runden (4.56 → 5, round:1 → 4.6)
- comma: Dezimalpunkt durch Komma ersetzen
- add:N, mul:N, div:N: mit einer festen Zahl rechnen (nicht mit anderen Feldern)
- gt:N, lt:N: true, wenn größer bzw. kleiner als N, sonst false (weiter mit map)
- default:X: X, wenn leer
- map:a=b,c=d,*=e: Wert ersetzen; * für alles andere, sonst bleibt der Wert. Leere Ausgabe ist
  erlaubt (none=).
- upper, lower: Groß-/Kleinschreibung (nur A–Z)
- trim:N: auf N Zeichen kürzen, mit …
- len: Länge eines Arrays, Objekts oder Texts
- time: Uhrzeit HH:MM aus Sekunden, Millisekunden oder ISO-8601
- ago: jetzt, vor 5 min, vor 3 h, vor 2 T, in 10 min
Zahlen größer als 10^11 gelten bei time und ago als Millisekunden. ISO-Zeiten ohne Zone gelten
als Ortszeit. Unbekannte Filter werden ignoriert.

Wichtige Grenzen:
- Platzhalter lassen sich nicht verschachteln: default:{{…}} geht nicht.
- In map und default dürfen Argumente kein Komma, kein | und keine } enthalten.
- Es gibt keine Bedingungen, Schleifen oder Rechnungen zwischen zwei Feldern. Bedingungen baust
  du mit gt/lt und map oder mit where.

## Beispiel

```json
{
  "knobbi_widget": 1,
  "id": "wetter",
  "name": "Wetter",
  "color": "blue",
  "settings": [
    { "key": "ort", "label": "Ort (Anzeige)", "default": "Berlin" },
    { "key": "lat", "label": "Breitengrad", "default": "52.52", "hint": "z. B. aus Google Maps: Rechtsklick auf den Ort" },
    { "key": "lon", "label": "Längengrad", "default": "13.41" }
  ],
  "source": {
    "url": "https://api.open-meteo.com/v1/forecast?latitude={{cfg.lat}}&longitude={{cfg.lon}}&current=temperature_2m,weather_code,wind_speed_10m&daily=temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=1",
    "every": 900
  },
  "view": {
    "type": "big",
    "label": "{{cfg.ort}}",
    "value": "{{current.temperature_2m | round}}",
    "unit": "°",
    "sub": "{{current.weather_code | map:0=Klar,1=Heiter,2=Wolkig,3=Bedeckt,45=Nebel,48=Nebel,51=Niesel,53=Niesel,55=Niesel,61=Regen,63=Regen,65=Starkregen,71=Schnee,73=Schnee,75=Schnee,80=Schauer,81=Schauer,82=Schauer,*=Gewitter}} · {{daily.temperature_2m_min.0 | round}}° bis {{daily.temperature_2m_max.0 | round}}°"
  }
}
```
````
