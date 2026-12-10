// Knobbi widget engine (format 1). Reference implementation used by the editor and the tests;
// firmware/main/widget_tpl.c implements the same rules in C. See docs/widgets.md.
(function (root) {
  'use strict';

  const COLORS = {
    orange: '#FF5500', blue: '#00AAFF', green: '#00AA55', red: '#FF0055',
    yellow: '#FFAA00', gray: '#555555', white: '#FFFFFF',
  };
  const VIEW_TYPES = ['big', 'list', 'gauge', 'timer', 'image'];
  const MAX_ROWS = 6;
  const MAX_SPEC = 4096;

  // ---- values -------------------------------------------------------------------------

  function fmtNum(n) {
    if (!isFinite(n)) return '';
    if (Object.is(n, -0)) return '0';
    return String(Number(n.toPrecision(15)));
  }

  function str(v) {
    if (v === null || v === undefined) return '';
    if (typeof v === 'number') return fmtNum(v);
    if (typeof v === 'boolean') return v ? 'true' : 'false';
    if (typeof v === 'string') return v;
    return '';
  }

  function num(v) {
    if (typeof v === 'number') return isFinite(v) ? v : null;
    if (typeof v === 'boolean') return v ? 1 : 0;
    if (typeof v === 'string') {
      const t = v.trim();
      if (t === '' || !/^[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$/.test(t)) return null;
      return Number(t);
    }
    return null;
  }

  function roundTo(x, digits) {
    const p = Math.pow(10, digits);
    const r = Math.sign(x) * Math.round(Math.abs(x) * p) / p;
    const s = r.toFixed(digits);
    return /^-0(\.0+)?$/.test(s) ? s.slice(1) : s;
  }

  const chars = (s) => Array.from(s);

  // ---- time ---------------------------------------------------------------------------

  function daysFromCivil(y, m, d) {
    y -= m <= 2 ? 1 : 0;
    const era = Math.floor(y / 400);
    const yoe = y - era * 400;
    const doy = Math.floor((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5) + d - 1;
    const doe = yoe * 365 + Math.floor(yoe / 4) - Math.floor(yoe / 100) + doy;
    return era * 146097 + doe - 719468;
  }

  const ISO = /^(\d{4})-(\d{2})-(\d{2})(?:[T ](\d{2}):(\d{2})(?::(\d{2})(?:\.\d+)?)?)?\s*(Z|[+-]\d{2}:?\d{2})?$/;

  // Epoch seconds from seconds, milliseconds or an ISO-8601 string; null if not a time.
  const WEEKDAYS = ['So', 'Mo', 'Di', 'Mi', 'Do', 'Fr', 'Sa'];

  function toEpoch(v) {
    const n = num(v);
    if (n !== null) return n > 1e11 ? n / 1000 : n;
    if (typeof v !== 'string') return null;
    const m = ISO.exec(v.trim());
    if (!m) return null;
    const [y, mo, d, h, mi, s] = [1, 2, 3, 4, 5, 6].map((i) => Number(m[i] || 0));
    if (!m[7]) return new Date(y, mo - 1, d, h, mi, s).getTime() / 1000;  // local time
    let off = 0;
    if (m[7] !== 'Z') {
      const z = m[7].replace(':', '');
      off = (z[0] === '-' ? -1 : 1) * (Number(z.slice(1, 3)) * 3600 + Number(z.slice(3, 5)) * 60);
    }
    return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s - off;
  }

  function clock(epoch) {
    const d = new Date(Math.floor(epoch) * 1000);
    return String(d.getHours()).padStart(2, '0') + ':' + String(d.getMinutes()).padStart(2, '0');
  }

  function ago(epoch, now) {
    const delta = now - epoch;
    const a = Math.abs(delta);
    if (a < 60) return 'jetzt';
    let n, u;
    if (a < 3600) { n = Math.floor(a / 60); u = 'min'; }
    else if (a < 86400) { n = Math.floor(a / 3600); u = 'h'; }
    else { n = Math.floor(a / 86400); u = 'T'; }
    return (delta >= 0 ? 'vor ' : 'in ') + n + ' ' + u;
  }

  // ---- paths and filters ----------------------------------------------------------------

  function walk(base, segs) {
    let cur = base;
    for (const seg of segs) {
      if (cur === null || cur === undefined) return undefined;
      if (Array.isArray(cur)) {
        if (!/^-?\d+$/.test(seg)) return undefined;
        let i = Number(seg);
        if (i < 0) i += cur.length;
        cur = cur[i];
      } else if (typeof cur === 'object') {
        cur = Object.prototype.hasOwnProperty.call(cur, seg) ? cur[seg] : undefined;
      } else {
        return undefined;
      }
    }
    return cur;
  }

  function lookup(path, ctx) {
    if (path === 'now') return ctx.now;
    if (path.startsWith('cfg.')) {
      const v = (ctx.cfg || {})[path.slice(4)];
      return v === undefined ? undefined : String(v);
    }
    if (path === '$') return ctx.root;
    if (path.startsWith('$.')) return walk(ctx.root, path.slice(2).split('.'));
    const base = ctx.item !== undefined ? ctx.item : ctx.root;
    return path === '' ? base : walk(base, path.split('.'));
  }

  function applyFilter(v, name, arg, ctx) {
    switch (name) {
      case 'round': {
        const n = num(v);
        const d = arg === undefined || arg === '' ? 0 : Math.max(0, Math.min(6, parseInt(arg, 10) || 0));
        return n === null ? '' : roundTo(n, d);
      }
      case 'comma': return str(v).replace('.', ',');
      case 'add': case 'mul': case 'div': {
        const n = num(v), a = num(arg === undefined ? '' : arg);
        if (n === null || a === null) return '';
        if (name === 'add') return n + a;
        if (name === 'mul') return n * a;
        return a === 0 ? '' : n / a;
      }
      case 'gt': case 'lt': {
        const n = num(v), a = num(arg === undefined ? '' : arg);
        if (n === null || a === null) return '';
        return name === 'gt' ? n > a : n < a;
      }
      case 'default': return str(v) === '' ? (arg || '') : v;
      case 'map': {
        const s = str(v);
        let fallback;
        for (const pair of (arg || '').split(',')) {
          const eq = pair.indexOf('=');
          if (eq < 0) continue;
          const k = pair.slice(0, eq).trim(), out = pair.slice(eq + 1).trim();
          if (k === '*') fallback = out;
          else if (k === s) return out;
        }
        return fallback !== undefined ? fallback : v;
      }
      case 'upper': return str(v).replace(/[a-z]/g, (c) => c.toUpperCase());
      case 'lower': return str(v).replace(/[A-Z]/g, (c) => c.toLowerCase());
      case 'trim': {
        const n = parseInt(arg, 10);
        const c = chars(str(v));
        if (!(n > 0) || c.length <= n) return c.join('');
        return c.slice(0, Math.max(0, n - 1)).join('') + '…';
      }
      case 'len':
        if (Array.isArray(v)) return v.length;
        if (v && typeof v === 'object') return Object.keys(v).length;
        if (typeof v === 'string') return chars(v).length;
        return '';
      case 'time': { const e = toEpoch(v); return e === null ? '' : clock(e); }
      case 'weekday': { const e = toEpoch(v); return e === null ? '' : WEEKDAYS[new Date(e * 1000).getDay()]; }
      case 'ago': { const e = toEpoch(v); return e === null ? '' : ago(e, ctx.now); }
      default: return v;  // unknown filters are ignored, like unknown fields
    }
  }

  function evalExpr(expr, ctx) {
    const parts = expr.split('|').map((p) => p.trim());
    let v = lookup(parts[0], ctx);
    for (const f of parts.slice(1)) {
      const c = f.indexOf(':');
      v = c < 0 ? applyFilter(v, f, undefined, ctx) : applyFilter(v, f.slice(0, c).trim(), f.slice(c + 1), ctx);
    }
    return str(v);
  }

  // Render a template string; non-strings render as themselves (numbers) or empty.
  function render(tpl, ctx) {
    if (typeof tpl === 'number') return fmtNum(tpl);
    if (typeof tpl !== 'string') return '';
    let out = '', i = 0;
    while (i < tpl.length) {
      const a = tpl.indexOf('{{', i);
      if (a < 0) { out += tpl.slice(i); break; }
      const b = tpl.indexOf('}}', a + 2);
      if (b < 0) { out += tpl.slice(i); break; }
      out += tpl.slice(i, a) + evalExpr(tpl.slice(a + 2, b), ctx);
      i = b + 2;
    }
    return out;
  }

  // ---- RSS / Atom -----------------------------------------------------------------------
  // "source": {"format": "rss"} turns a feed into {title, items: [{title, link, date, summary}]}.
  // firmware/main/feed.c follows exactly the same rules (shared cases in tests/vectors.json).

  const FEED_ITEMS = 15, FEED_TITLE = 200, FEED_SUMMARY = 4000;
  const FEED_TEXTS = ['description', 'summary', 'content:encoded', 'content'];
  const MONTHS = ['jan', 'feb', 'mar', 'apr', 'may', 'jun', 'jul', 'aug', 'sep', 'oct', 'nov', 'dec'];

  function utf8(cp) { return String.fromCodePoint(cp); }

  function decodeEntities(s) {
    return s.replace(/&(#x[0-9a-fA-F]{1,6}|#[0-9]{1,7}|amp|lt|gt|quot|apos|nbsp);/g, (m, e) => {
      if (e[0] === '#') {
        const cp = e[1] === 'x' ? parseInt(e.slice(2), 16) : parseInt(e.slice(1), 10);
        return cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF) ? utf8(cp) : m;
      }
      return { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: ' ' }[e];
    });
  }

  function stripTags(s) { return s.replace(/<[^>]*>/g, ' '); }

  function cleanText(raw, max) {
    let s = raw.split('<![CDATA[').join('').split(']]>').join('');
    s = stripTags(decodeEntities(stripTags(s)));
    s = s.replace(/[ \t\n\r\f\v]+/g, ' ').replace(/^ | $/g, '');  // ASCII only, like feed.c
    const c = chars(s);
    return c.length > max ? c.slice(0, max).join('') : s;
  }

  // Index of the opening tag <name followed by '>', '/', or whitespace; -1 if none.
  function findTag(s, name, from, to) {
    let i = from;
    while (true) {
      i = s.indexOf('<' + name, i);
      if (i < 0 || i >= to) return -1;
      const c = s[i + 1 + name.length];
      if (c === '>' || c === '/' || c === ' ' || c === '\t' || c === '\n' || c === '\r') return i;
      i += 1;
    }
  }

  // {text, attrs} of the first element <name> in s[from, to), or null.
  function element(s, name, from, to) {
    const a = findTag(s, name, from, to);
    if (a < 0) return null;
    const gt = s.indexOf('>', a);
    if (gt < 0 || gt >= to) return null;
    const attrs = s.slice(a + 1 + name.length, gt);
    if (s[gt - 1] === '/') return { text: '', attrs };
    const end = s.indexOf('</' + name + '>', gt);
    if (end < 0 || end > to) return null;
    return { text: s.slice(gt + 1, end), attrs };
  }

  function attr(attrs, key) {
    const m = new RegExp('(?:^|[ \\t\\n\\r])' + key + '="([^"]*)"').exec(attrs);
    return m ? decodeEntities(m[1]) : '';
  }

  function rfc822(s) {
    const m = /^(?:[A-Za-z]{3},[ ]*)?([0-9]{1,2})[ ]+([A-Za-z]{3})[ ]+([0-9]{4})[ ]+([0-9]{2}):([0-9]{2})(?::([0-9]{2}))?[ ]*([+-][0-9]{4}|[A-Za-z]{1,5})?$/.exec(s);
    if (!m) return null;
    const mon = MONTHS.indexOf(m[2].toLowerCase());
    if (mon < 0) return null;
    let off = 0;
    if (m[7] && (m[7][0] === '+' || m[7][0] === '-')) {
      off = (m[7][0] === '-' ? -1 : 1) * (Number(m[7].slice(1, 3)) * 3600 + Number(m[7].slice(3, 5)) * 60);
    }
    return daysFromCivil(Number(m[3]), mon + 1, Number(m[1])) * 86400 + Number(m[4]) * 3600 + Number(m[5]) * 60 + Number(m[6] || 0) - off;
  }

  function feedDate(raw) {
    const s = cleanText(raw, 64);
    if (s === '') return '';
    const r = rfc822(s);
    if (r !== null) return r;
    if (ISO.test(s)) return toEpoch(s);
    return s;
  }

  function parseFeed(text) {
    const s = String(text);
    const atom = findTag(s, 'entry', 0, s.length);
    const rss = findTag(s, 'item', 0, s.length);
    const tag = rss >= 0 && (atom < 0 || rss < atom) ? 'item' : 'entry';
    const first = tag === 'item' ? rss : atom;
    const head = element(s, 'title', 0, first < 0 ? s.length : first);
    const out = { title: head ? cleanText(head.text, FEED_TITLE) : '', items: [] };
    let pos = first;
    while (pos >= 0 && out.items.length < FEED_ITEMS) {
      const end = s.indexOf('</' + tag + '>', pos);
      if (end < 0) break;
      const t = element(s, 'title', pos, end);
      const l = element(s, 'link', pos, end);
      let link = l ? cleanText(l.text, 300) : '';
      if (l && link === '') link = attr(l.attrs, 'href');
      let d = null;
      for (const n of ['pubDate', 'published', 'updated', 'dc:date']) if (!d) d = element(s, n, pos, end);
      let sum = null;
      for (const n of FEED_TEXTS) {  // the longest: content:encoded / content often hold the whole article
        const e = element(s, n, pos, end);
        if (e && (!sum || e.text.length > sum.text.length)) sum = e;
      }
      out.items.push({
        title: t ? cleanText(t.text, FEED_TITLE) : '',
        link,
        date: d ? feedDate(d.text) : '',
        summary: sum ? cleanText(sum.text, FEED_SUMMARY) : '',
      });
      pos = findTag(s, tag, end, s.length);
    }
    return out;
  }

  // ---- widgets ------------------------------------------------------------------------

  function settingValues(spec, values) {
    const cfg = {};
    for (const s of spec.settings || []) {
      if (s && s.key !== undefined) cfg[s.key] = s.default !== undefined ? String(s.default) : '';
    }
    for (const [k, v] of Object.entries(Object.assign({}, spec.values || {}, values || {}))) cfg[k] = String(v);
    return cfg;
  }

  function color(name, fallback) {
    const n = (name || '').trim();
    return COLORS[n] ? n : fallback;
  }

  // Request to make for a widget: {url, headers} or null (push / timer widgets).
  function request(spec, values) {
    const src = spec.source;
    if (!src || !src.url || src.push || src.local) return null;
    const ctx = { cfg: settingValues(spec, values), now: Math.floor(Date.now() / 1000) };
    const headers = {};
    for (const [k, v] of Object.entries(src.headers || {})) {
      const val = render(v, ctx);
      // A header whose placeholders are all empty is left out (e.g. an optional token).
      if (typeof v === 'string' && v.includes('{{') && val === render(v.replace(/\{\{[^}]*\}\}/g, ''), ctx)) continue;
      headers[k] = val;
    }
    return { url: render(src.url, ctx), headers, every: Math.max(60, Number(src.every) || 300), format: src.format === 'rss' ? 'rss' : 'json' };
  }

  // Everything the screen shows for `data` (the parsed API response).
  function evaluate(spec, data, values, now) {
    const ctx = { root: data, cfg: settingValues(spec, values), now: now === undefined ? Math.floor(Date.now() / 1000) : now };
    const accent = color(spec.color, 'white');
    const v = spec.view || {};
    const out = { type: v.type, name: spec.name || spec.id || '', accent };
    const r = (t) => render(t, ctx);
    if (v.type === 'big' || v.type === 'gauge') {
      out.label = r(v.label);
      out.icon = r(v.icon);
      out.value = r(v.value);
      out.text = v.text !== undefined ? r(v.text) : out.value;
      out.unit = r(v.unit);
      out.sub = r(v.sub);
      out.color = color(r(v.color), accent);
      if (v.details !== undefined) out.details = r(v.details);
      if (Array.isArray(v.rows)) out.rows = v.rows.slice(0, MAX_ROWS).map((row) => ({ title: r(row && row.title), sub: r(row && row.sub), color: accent }));
      if (v.type === 'gauge') {
        const lo = num(r(v.min === undefined ? 0 : v.min)), hi = num(r(v.max === undefined ? 100 : v.max));
        const x = num(out.value);
        out.fraction = x === null || lo === null || hi === null || hi === lo ? 0 : Math.max(0, Math.min(1, (x - lo) / (hi - lo)));
      }
    } else if (v.type === 'list') {
      const arr = lookup(String(v.items || ''), ctx);
      const max = Math.max(1, Math.min(MAX_ROWS, Number(v.max) || 5));
      out.rows = [];
      for (const item of Array.isArray(arr) ? arr : []) {
        if (out.rows.length >= max) break;
        const ic = Object.assign({}, ctx, { item });
        if (v.where !== undefined && render(v.where, ic) === '') continue;
        const row = { title: render(v.title, ic), sub: render(v.sub, ic), color: color(render(v.color, ic), accent) };
        if (v.text !== undefined) row.text = render(v.text, ic);
        out.rows.push(row);
      }
      out.empty = r(v.empty);
    } else if (v.type === 'image') {
      out.src = r(v.src);
      out.label = r(v.label);
      out.sub = r(v.sub);
      if (v.progress !== undefined) out.progress = Math.max(0, Math.min(1, num(r(v.progress)) || 0));
      if (v.time !== undefined) out.time = r(v.time);
      if (v.controls === 'media') out.controls = 'media';
    } else if (v.type === 'timer') {
      out.minutes = Math.max(1, Math.min(180, num(r(v.minutes)) || 25));
    }
    if (spec.ring) out.ring = { color: color(r(spec.ring.color), ''), label: r(spec.ring.label) };
    if (spec.alert) {
      out.alert = {
        on: r(spec.alert.on), title: r(spec.alert.title), body: r(spec.alert.body),
        color: color(r(spec.alert.color), 'red'), haptic: Number(spec.alert.haptic) || 12,
      };
    }
    return out;
  }

  // Problems that would make the board refuse or misshow the widget; [] if fine.
  function validate(spec) {
    const errs = [];
    if (!spec || typeof spec !== 'object' || Array.isArray(spec)) return ['Das Widget muss ein JSON-Objekt sein.'];
    if (spec.knobbi_widget !== 1) errs.push('"knobbi_widget": 1 fehlt.');
    if (typeof spec.id !== 'string' || !/^[a-z0-9-]{1,15}$/.test(spec.id)) errs.push('"id": 1–15 Zeichen aus a–z, 0–9 und -.');
    if (typeof spec.name !== 'string' || !spec.name || chars(spec.name).length > 24) errs.push('"name": 1–24 Zeichen.');
    if (spec.color !== undefined && !COLORS[spec.color]) errs.push('"color": unbekannte Farbe ' + JSON.stringify(spec.color) + '.');
    const v = spec.view;
    if (!v || !VIEW_TYPES.includes(v.type)) errs.push('"view.type" muss big, list, gauge, image oder timer sein.');
    else if (v.type === 'list' && typeof v.items !== 'string') errs.push('"view.items": Pfad zum Array fehlt.');
    else if ((v.type === 'big' || v.type === 'gauge') && v.value === undefined) errs.push('"view.value" fehlt.');
    else if (v.type === 'image' && typeof v.src !== 'string') errs.push('"view.src": Adresse des Bildes fehlt.');
    const src = spec.source;
    if (src !== undefined && (src === null || typeof src !== 'object' || Array.isArray(src))) {
      errs.push('"source" muss ein Objekt sein.');
    } else if (src !== undefined) {
      const url = typeof src.url === 'string' ? render(src.url, { cfg: settingValues(spec, {}), now: 0 }) : '';
      if (src.local !== undefined && src.local !== 'energie') errs.push('"source.local": nur "energie" gibt es.');
      else if (!src.push && !src.local && !/^https?:\/\/[^/{}\s]+/.test(url)) errs.push('"source.url" muss mit https:// oder http:// beginnen.');
      if (src.every !== undefined && !(Number(src.every) >= 60)) errs.push('"source.every": mindestens 60 Sekunden.');
      if (src.format !== undefined && src.format !== 'json' && src.format !== 'rss') errs.push('"source.format" muss json oder rss sein.');
    } else if (v && v.type !== 'timer') {
      errs.push('"source" fehlt (nur der Timer kommt ohne Datenquelle aus).');
    }
    for (const s of spec.settings || []) {
      if (!s || typeof s.key !== 'string' || !/^[A-Za-z0-9_]{1,15}$/.test(s.key)) errs.push('Einstellung ohne gültigen "key".');
    }
    const size = new TextEncoder().encode(JSON.stringify(spec)).length;
    if (size > MAX_SPEC) errs.push('Zu groß: ' + size + ' Byte, erlaubt sind ' + MAX_SPEC + '.');
    return errs;
  }

  const api = { COLORS, MAX_SPEC, render, lookup, evaluate, request, validate, settingValues, toEpoch, parseFeed };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.KnobbiWidget = api;
})(typeof window !== 'undefined' ? window : globalThis);
