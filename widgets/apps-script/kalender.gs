/**
 * Knobbi-Kalender: gibt die nächsten Termine aus Google Kalender als JSON aus, für das Widget
 * widgets/kalender.json. Läuft in deinem Google-Konto, der Knobbi ruft es direkt über WLAN ab.
 *
 * Einrichtung (einmal, etwa 3 Minuten):
 * 1. script.google.com → „Neues Projekt“, diesen Code einfügen, SCHLUESSEL unten ändern
 *    (eine lange Zufallszeichenfolge, z. B. aus: openssl rand -hex 16).
 * 2. „Bereitstellen“ → „Neue Bereitstellung“ → Typ „Web-App“.
 *    Ausführen als: „Ich“. Zugriff: „Jeder“. Bereitstellen, Zugriff auf den Kalender erlauben.
 * 3. Die Web-App-URL (endet auf /exec) und den Schlüssel im Widget eintragen.
 *
 * „Jeder“ heißt: wer URL und Schlüssel kennt, sieht Titel, Zeit und Ort deiner nächsten Termine.
 * Ohne den richtigen Schlüssel antwortet das Skript nur mit einem Fehler.
 */
const SCHLUESSEL = 'bitte-aendern';
const TAGE = 7;        // so weit voraus
const MAX = 8;         // so viele Termine
const BALD_MIN = 10;   // „bald“: Erinnerung am Knobbi so viele Minuten vorher

function doGet(e) {
  const p = (e && e.parameter) || {};
  if (SCHLUESSEL === 'bitte-aendern' || p.key !== SCHLUESSEL) {
    return json({ error: 'Schlüssel fehlt oder falsch', events: [] });
  }
  const tz = Session.getScriptTimeZone();
  const now = new Date();
  const end = new Date(now.getTime() + TAGE * 864e5);
  const ids = String(p.kalender || '').split(',').map(s => s.trim()).filter(String);
  const cals = ids.length ? ids.map(id => CalendarApp.getCalendarById(id)).filter(Boolean)
                          : [CalendarApp.getDefaultCalendar()];
  const day = d => Utilities.formatDate(d, tz, 'yyyy-MM-dd');
  const today = day(now), tomorrow = day(new Date(now.getTime() + 864e5));
  const hm = d => Utilities.formatDate(d, tz, 'HH:mm');
  const tag = d => day(d) === today ? 'heute' : day(d) === tomorrow ? 'morgen'
                 : ['So', 'Mo', 'Di', 'Mi', 'Do', 'Fr', 'Sa'][Number(Utilities.formatDate(d, tz, 'u')) % 7] + ' ' +
                   Utilities.formatDate(d, tz, 'd.M.');

  let events = [];
  cals.forEach(c => c.getEvents(now, end).forEach(ev => {
    if (ev.getMyStatus && ev.getMyStatus() === CalendarApp.GuestStatus.NO) return;  // abgesagt
    const s = ev.getStartTime(), f = ev.getEndTime(), allday = ev.isAllDayEvent();
    events.push({
      id: ev.getId(),
      title: ev.getTitle() || '(ohne Titel)',
      start: Math.floor(s.getTime() / 1000),
      end: Math.floor(f.getTime() / 1000),
      allday: allday,
      tag: s < now ? 'jetzt' : tag(s),
      zeit: allday ? 'ganztägig' : hm(s) + '–' + hm(f),
      ort: ev.getLocation() || '',
      kalender: c.getName(),
      laeuft: s <= now && now < f,
    });
  }));
  events.sort((a, b) => (a.allday - b.allday) || (a.start - b.start));
  events = events.slice(0, MAX);

  const next = events.find(x => !x.allday && x.start * 1000 > now.getTime());
  const minutes = next ? Math.round((next.start * 1000 - now.getTime()) / 60000) : null;
  return json({
    updated: Math.floor(now.getTime() / 1000),
    events: events,
    next: next || null,
    bald: next && minutes <= BALD_MIN ? Object.assign({ minuten: minutes }, next) : null,
  });
}

function json(o) {
  return ContentService.createTextOutput(JSON.stringify(o)).setMimeType(ContentService.MimeType.JSON);
}
