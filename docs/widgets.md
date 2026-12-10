# Knobbi-Widgets (Format 1)

Ein Widget ist eine kleine JSON-Datei. Der Knobbi lädt die Daten selbst über WLAN, rechnet die
Anzeige aus und zeigt sie als eigene Seite. Dafür braucht er keinen Mac. Es gibt kein Skript und
keinen Code im Widget, nur Vorlagen mit Platzhaltern. Deshalb kann ein Widget auf dem Board nichts
anderes tun als Daten abrufen und anzeigen.

```json
{
  "knobbi_widget": 1,
  "id": "wetter",
  "name": "Wetter",
  "color": "blue",
  "settings": [
    { "key": "lat", "label": "Breitengrad", "default": "52.52" },
    { "key": "lon", "label": "Längengrad", "default": "13.41" },
    { "key": "ort", "label": "Ort", "default": "Berlin" }
  ],
  "source": {
    "url": "https://api.open-meteo.com/v1/forecast?latitude={{cfg.lat}}&longitude={{cfg.lon}}&current=temperature_2m,weather_code&timezone=auto",
    "every": 900
  },
  "view": {
    "type": "big",
    "label": "{{cfg.ort}}",
    "value": "{{current.temperature_2m | round}}",
    "unit": "°",
    "sub": "{{current.weather_code | map:0=Klar,1=Heiter,2=Wolkig,3=Bedeckt,*=Regen}}"
  }
}
```

## Felder

| Feld | Pflicht | Bedeutung |
|---|---|---|
| `knobbi_widget` | ja | immer `1` |
| `id` | ja | Kleinbuchstaben, Ziffern, `-`; höchstens 15 Zeichen. Gleiche `id` ersetzt ein installiertes Widget. |
| `name` | ja | Seitentitel, höchstens 24 Zeichen |
| `color` | nein | Akzentfarbe: `orange`, `blue`, `green`, `red`, `yellow`, `gray`, `white` |
| `settings` | nein | Eingabefelder für die Installation, siehe unten |
| `source` | nein | Woher die Daten kommen; ohne `source` gibt es nur `cfg` |
| `view` | ja | Was angezeigt wird |
| `ring` | nein | Segment im Statusring der Uhr |
| `alert` | nein | Karte und Vibration, wenn sich etwas ändert |
| `values` | nein | Eingetragene Einstellungen (setzt der Editor beim Exportieren) |

Ein Widget darf als JSON höchstens 4096 Byte groß sein. Der Knobbi hält bis zu 24 Widgets.

### `settings`

```json
{ "key": "token", "label": "Zugriffstoken", "secret": true, "hint": "Unter Profil → Sicherheit" }
```
`key` (Buchstaben, Ziffern, `_`), `label`, optional `default`, `hint` und `secret`. Geheime Werte
zeigt das Board nach der Installation nicht mehr an. In Vorlagen heißen Einstellungen `cfg.<key>`.

### `source`

| Feld | Bedeutung |
|---|---|
| `url` | `https://` oder `http://`, Vorlage mit `cfg.*` |
| `headers` | Objekt mit Kopfzeilen, Werte sind Vorlagen (z. B. `"Authorization": "Bearer {{cfg.token}}"`). Sind alle Platzhalter einer Kopfzeile leer, wird sie weggelassen; so bleibt ein Token optional. |
| `every` | Abrufabstand in Sekunden, mindestens 60, Standard 300 |
| `push` | `true` statt `url`: Daten kommen von knobd (`knobctl widget data <id> <json>`) |
| `local` | `"energie"` statt `url`: Werte, die der Knobbi selbst im Heimnetz misst (siehe unten) |
| `format` | `"json"` (Standard) oder `"rss"` für RSS- und Atom-Feeds |

Die Antwort muss JSON sein und darf höchstens 96 KB groß sein. Weiterleitungen (bis zu fünf,
z. B. bei Google Apps Script) folgt der Knobbi. Bei Fehlern zeigt die Seite den
letzten Stand mit dem Hinweis, seit wann er alt ist.

#### Energie (`"local": "energie"`)

Der Knobbi liest alle 2 Sekunden die Sungrow-Wechselrichter über Modbus TCP und die go-e
Wallbox über ihre lokale HTTP-API v2. Er liest nur und schaltet und regelt nichts. Eingerichtet wird
das in der Web-App (`http://knobbi.local`, Gerät → Energie): IP-Adressen von Wechselrichter 1 (mit
Akku und Zähler), Wechselrichter 2 (optional), go-e und die Modbus Unit-ID. „Im Netz suchen“ findet
die Geräte, „Testen“ liest einmal Werte. Dieselben
Werte gibt es als JSON unter `http://knobbi.local/api/energie`. Die Vorlagen sehen:

| Feld | Bedeutung |
|---|---|
| `pv`, `pv_wr1`, `pv_wr2` | PV-Leistung in W, gesamt und je Wechselrichter |
| `haus` | Hausverbrauch ohne Wallbox in W |
| `netz` | Netz in W, + Einspeisung, − Bezug; `bezug`, `einspeisung` jeweils ≥ 0; `netz_betrag` (≥ 0) und `netz_richtung` (`Bezug` oder `Einspeisung`) |
| `akku`, `akku_laedt` | Akku in W, + entlädt, − lädt |
| `wallbox.status` | 1 kein Auto, 2 lädt, 3 wartet aufs Auto, 4 fertig, 5 Fehler; `wallbox.text` als Wort („Lädt seit 14:05“) |
| `wallbox.laedt`, `wallbox.leistung` | lädt gerade (true/false), Ladeleistung in W |
| `wallbox.phasen`, `wallbox.ampere` | 1 oder 3 Phasen, eingestellter Strom in A |
| `wallbox.kwh`, `wallbox.seit` | geladene kWh seit dem Anstecken, Ladebeginn (Unix-Zeit) |
| `fehler` | leer oder z. B. „WR 1 nicht erreichbar“; steht unten auf der Seite |

Fehlen Werte (Gerät nicht erreichbar, Werte älter als eine Minute), fehlen auch die Felder; die
Widgets zeigen dann „–“.

#### RSS und Atom

Mit `"format": "rss"` liest der Knobbi die ersten 96 KB eines Feeds und macht daraus dieses
JSON, auf das sich die Vorlagen beziehen:

```json
{
  "title": "tagesschau.de",
  "items": [
    { "title": "…", "link": "https://…", "date": 1796831402, "summary": "…" }
  ]
}
```

- höchstens 15 Einträge (`<item>` bei RSS, `<entry>` bei Atom), in der Reihenfolge des Feeds
- `title` höchstens 200 Zeichen, `summary` höchstens 280, HTML-Tags und Entities sind entfernt
- `link` ist der Text von `<link>`, bei Atom das Attribut `href`
- `date` aus `pubDate`, `published`, `updated` oder `dc:date`: Unix-Zeit, wenn das Datum lesbar
  ist (RFC 822 oder ISO 8601), sonst der Text wie im Feed; passt also zu `| ago` und `| time`

Ein Feed-Widget ist fast immer eine Liste:

```json
"view": { "type": "list", "items": "$.items", "title": "{{title}}", "sub": "{{date | ago}}" }
```

### `view`

**`big`**: eine große Zahl oder ein kurzes Wort.
`label` (über dem Wert), `value`, `unit` (klein daneben), `sub` (darunter), `color`, `icon`.

**`list`**: bis zu 6 Zeilen aus einem Array.
`items` (Pfad zum Array), `where` (Vorlage, Zeile nur wenn nicht leer), `max` (Standard 5),
`title`, `sub`, `color` (Vorlagen je Zeile), `empty` (Text ohne Zeilen). Drehen blättert, Tippen
zeigt die Zeile groß.

**`gauge`**: Wert als Bogen.
`value` (Zahl), `min`, `max` (Zahlen oder Vorlagen), `text` (angezeigter Wert, Standard `value`;
z. B. mit `comma`), `unit`, `label`, `sub`, `color`, `icon`.

**`icon`** (bei `big` und `gauge`): Vorlage, die den Namen eines animierten Symbols ergibt; es
steht links neben dem Wert. Es gibt `sonne`, `mond`, `heiter`, `heiter-nacht`, `wolke`, `nebel`,
`niesel`, `regen`, `schnee`, `gewitter`, `sonnenaufgang`, `sonnenuntergang`, `pv`, `laden`,
`akku-voll`, `auto` und `blitz`. Mit `-nacht` am Ende zeigen `sonne` und `heiter` den Mond, die
anderen bleiben gleich; so passt `"{{code | map:…}}{{is_day | map:0=-nacht,*=}}"`. Ein leeres
oder unbekanntes Ergebnis heißt: kein Symbol. Die Symbole zeichnet der Knobbi selbst
(`firmware/main/icons.c`), der Editor zeichnet dieselben (`widgets/icons.js`).

`scene` (nur `big`, Vorlage): statt des Symbols eine Wetter-Animation über die ganze Seite, mit
denselben Namen wie die Wettersymbole (`sonne`, `heiter`, `wolke`, `nebel`, `niesel`, `regen`,
`schnee`, `gewitter`, jeweils auch mit `-nacht`): Regen fällt, Schnee treibt, Wolken ziehen, die
Sonne leuchtet, nachts funkeln Sterne. Das Ziffernblatt zeigt das Wetter-Widget (`id` `wetter`)
genauso innerhalb seines Rings, dazu Temperatur und Wetterlage.

`big` kann außerdem `details` haben (Vorlage, eine Zeile unter dem Wert) und `rows`: feste
Zusatzzeilen aus je `title` und `sub` (Vorlagen), z. B. eine Vorhersage. Der Filter `weekday` macht
aus einem Datum („2026-12-11“) oder einem Zeitstempel den Wochentag („Fr“).

Listen (`list`) können je Zeile einen `text` haben (Vorlage): den ganzen Lesetext, den der Knobbi
beim Öffnen einer Zeile zeigt (z. B. die Kurzfassung eines Feeds). Der Lesemodus zeigt Titel und
Text vollständig; der Knopf scrollt. Mit `link` (Vorlage, eine http(s)-Adresse) lädt der Knobbi
beim Öffnen die verlinkte Seite und zeigt den ganzen Artikel, sobald er da ist (der Text ihrer
Absätze); Seiten, die sich erst per JavaScript aufbauen, behalten den `text`.

**`image`**: ein Bild, das den runden Bildschirm füllt, mit einer Bildzeile darüber.
`src` (Vorlage, ergibt die Adresse des Bildes), `label`, `sub`. Der Knobbi lädt das Bild, wenn
`src` nach einem Abruf anders ist als beim letzten Bild. JPEG (nicht progressiv) wird einmal
dekodiert und auf 360 × 360 Pixel zugeschnitten; GIFs laufen animiert und werden auf
Bildschirmgröße skaliert. Höchstens 1,5 MB; kleine Bilder laden schneller (ein GIF mit
200 Pixeln Höhe reicht). Tippen blendet die Bildzeile aus.
Optional: `progress` (Vorlage, Zahl 0–1) zeichnet einen Fortschrittsring am Rand, `time` (Vorlage)
eine Zeile unter `sub`, z. B. „1:23 / 3:45“. Mit `"controls": "media"` wird das Bild zur
Musiksteuerung: Tippen links = zurück, Mitte = Play/Pause, rechts = weiter, als Medientasten der
USB-Tastatur; die Bildzeile bleibt dann stehen.

**`timer`**: Fokus-Timer ohne Datenquelle. `minutes` (Vorlage, z. B. `{{cfg.minuten}}`).
Am Board: Tippen, dann mit dem Knopf die Minuten stellen, erneut Tippen startet. Während er läuft,
pausiert Tippen; Wischen nach rechts setzt einen pausierten Timer zurück. Am Ende vibriert es.

Farben (`color`) sind Vorlagen, die einen Farbnamen ergeben, z. B.
`"{{conclusion | map:success=green,failure=red,*=yellow}}"`. Ein leeres Ergebnis heißt Akzentfarbe.

### `ring` und `alert`

```json
"ring":  { "color": "{{status.indicator | map:none=,minor=yellow,*=red}}", "label": "Claude" },
"alert": { "on": "{{status.indicator | map:none=,*=1}}", "title": "Claude-Störung",
           "body": "{{status.description}}", "color": "red", "haptic": 14 }
```
`ring`: ergibt `color` etwas, zeigt die Uhr ein Segment in dieser Farbe; leer entfernt es.
`alert`: Wird `on` nach einem Abruf nicht leer und ist anders als beim vorigen Abruf, zeigt der
Knobbi eine Karte mit `title` und `body` (Vorlagen). Der erste Abruf nach dem Start merkt sich nur
den Stand. `haptic` ist die Vibration (Standard 12).

## Vorlagen

Text mit Platzhaltern `{{ pfad | filter:argument | filter }}`.

**Pfade:** `current.temperature_2m`, `hits.0.title`, `data.-1.price` (negativ zählt vom Ende).
Innerhalb einer Listenzeile beziehen sich Pfade auf die Zeile; `$.` greift auf die ganze Antwort zu.
`cfg.<key>` liest eine Einstellung, `now` ist die aktuelle Zeit in Sekunden.
Fehlt ein Wert, ist der Platzhalter leer. Zahlen erscheinen ohne überflüssige Nachkommastellen,
`true`/`false` als Text, Objekte und Arrays als leerer Text.

**Filter**

| Filter | Wirkung | Beispiel |
|---|---|---|
| `round` / `round:N` | runden auf N Nachkommastellen | `4.56 → 5`, `round:1 → 4.6` |
| `comma` | Dezimalpunkt durch Komma ersetzen | `4.6 → 4,6` |
| `add:N`, `mul:N`, `div:N` | rechnen | `marketprice \| div:10 → ct/kWh` |
| `gt:N`, `lt:N` | `true`, wenn größer bzw. kleiner als N, sonst `false` | `price \| gt:30 \| map:true=red,*=green` |
| `default:X` | X, wenn leer | |
| `map:a=b,c=d,*=e` | Wert ersetzen; `*` für alles andere, sonst bleibt der Wert | |
| `upper`, `lower` | Groß-/Kleinschreibung (ASCII) | |
| `trim:N` | auf N Zeichen kürzen, mit `…` | |
| `len` | Länge eines Arrays, Objekts oder Texts | |
| `time` | Uhrzeit `HH:MM` aus Sekunden, Millisekunden oder ISO-8601 | |
| `ago` | `jetzt`, `vor 5 min`, `vor 3 h`, `vor 2 T`, `in 10 min` | |

Zahlen größer als 10¹¹ gelten bei `time` und `ago` als Millisekunden. ISO-Zeiten ohne Zone gelten
als Ortszeit. In `map` und `default` dürfen Argumente keine `,`, `|` und `}` enthalten. Platzhalter lassen sich
nicht verschachteln (`default:{{…}}` geht nicht).

## Installieren

- **Am Board:** `http://knobbi.local/widgets` öffnen, Widget-JSON einfügen, Kopplungscode eingeben.
- **Mit knobd:** `knobctl widget add wetter.json --set lat=48.14 --set lon=11.58 --set ort=München`.
- **Editor:** [`widgets/editor/`](../widgets/editor/) zeigt das Widget live auf einem runden
  Vorschau-Display, füllt die Einstellungen aus und exportiert das fertige JSON.

## Ein Widget von Claude bauen lassen

Die Vorlage für den Prompt steht in [`widgets/PROMPT.md`](../widgets/PROMPT.md); der Editor kopiert
sie mit einem Klick, zusammen mit Beispieldaten deiner API.
