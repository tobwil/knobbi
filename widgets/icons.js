// Knobbi animated icons ("view.icon"). Each icon is a list of simple shapes in an 80×80 box that
// depend on the time t in seconds. firmware/main/icons.c draws the same shapes with LVGL; the test
// in widgets/tests/run.js compares both. See docs/widgets.md.
(function (root) {
  'use strict';

  const SIZE = 80;
  const NAMES = ['sonne', 'mond', 'heiter', 'heiter-nacht', 'wolke', 'nebel', 'niesel', 'regen', 'schnee',
    'gewitter', 'sonnenaufgang', 'sonnenuntergang', 'pv', 'laden', 'akku-voll', 'auto', 'blitz'];

  const YEL = 0xFFC21A, ORANGE = 0xFF8A1A, CLOUD = 0xD7DCE1, CLOUD2 = 0x8C949C, RAIN = 0xB8C0C8;
  const DARK = 0x6E767E, BLUE = 0x4DA3FF, WHITE = 0xFFFFFF, MOON = 0xF3E6A8, GREEN = 0x3DDC84;
  const BLACK = 0x000000, FOG = 0xAAB2BA;
  const PI = Math.PI;
  const frac = (x) => x - Math.floor(x);

  // The name to draw, or '' for none. "<name>-nacht" draws the night variant: the moon instead of
  // the sun (sonne, heiter); other icons look the same by night.
  function resolve(name) {
    let n = String(name === undefined || name === null ? '' : name).trim().toLowerCase();
    if (n.endsWith('-nacht')) {
      const base = n.slice(0, -6);
      n = base === 'sonne' ? 'mond' : base === 'heiter' ? 'heiter-nacht' : base;
    }
    return NAMES.includes(n) ? n : '';
  }

  // o: {circle(cx, cy, r, color, opa), line(x1, y1, x2, y2, w, color, opa),
  //     box(x1, y1, x2, y2, radius, color, opa), frame(x1, y1, x2, y2, radius, w, color, opa)}
  function draw(name, t, o) {
    const sun = (cx, cy, r, ri, ro, w, col) => {
      for (let i = 0; i < 8; i++) {
        const a = (i * 45 + t * 20) * PI / 180, ext = 2 * Math.sin(t * 3 + (i % 2) * PI);
        o.line(cx + Math.cos(a) * ri, cy + Math.sin(a) * ri, cx + Math.cos(a) * (ro + ext), cy + Math.sin(a) * (ro + ext), w, col, 1);
      }
      o.circle(cx, cy, r, col, 1);
    };
    const moon = (cx, cy, r) => {
      o.circle(cx, cy, r, MOON, 1);
      o.circle(cx + r * 0.45, cy - r * 0.35, r * 0.82, BLACK, 1);
    };
    const star = (x, y, ph) => o.circle(x, y, 2.5, WHITE, 0.35 + 0.65 * (0.5 + 0.5 * Math.sin(t * 1.7 + ph)));
    const cloud = (cx, cy, k, col) => {
      o.circle(cx - 14 * k, cy + 4 * k, 12 * k, col, 1);
      o.circle(cx + 2 * k, cy - 6 * k, 16 * k, col, 1);
      o.circle(cx + 16 * k, cy + 4 * k, 12 * k, col, 1);
      o.box(cx - 14 * k, cy + 4 * k, cx + 16 * k, cy + 16 * k, 0, col, 1);
    };
    const drop = (i, n, speed, x0) => {
      const p = frac(t * speed + i / n), x = x0 - p * 5, y = 48 + p * 22;
      o.line(x, y, x - 2, y + 8, 3, BLUE, 1 - p * 0.7);
    };
    const bolt = (pts, w, col, opa) => {
      for (let i = 0; i + 3 < pts.length; i += 2) o.line(pts[i], pts[i + 1], pts[i + 2], pts[i + 3], w, col, opa);
    };
    const battery = () => {
      o.frame(26, 18, 54, 70, 5, 3, CLOUD, 1);
      o.box(34, 13, 46, 18, 2, CLOUD, 1);
    };
    const horizon = (col, up) => {
      for (let i = 0; i < 5; i++) {
        const a = (180 + i * 45) * PI / 180, ext = 2 * Math.sin(t * 3 + i);
        o.line(40 + Math.cos(a) * 19, 58 + Math.sin(a) * 19, 40 + Math.cos(a) * (25 + ext), 58 + Math.sin(a) * (25 + ext), 3, col, 1);
      }
      o.circle(40, 58, 14, col, 1);
      o.box(4, 58, 76, 80, 0, BLACK, 1);
      o.line(8, 58, 72, 58, 3, col, 1);
      const p = frac(t * 0.6), y = up ? 18 - p * 8 : 10 + p * 8;
      if (up) bolt([34, y + 5, 40, y, 46, y + 5], 3, WHITE, 1 - p);
      else bolt([34, y, 40, y + 5, 46, y], 3, WHITE, 1 - p);
    };

    switch (resolve(name)) {
      case 'sonne': sun(40, 40, 15, 21, 29, 4, YEL); break;
      case 'mond':
        moon(40, 42, 20);
        star(14, 18, 0); star(66, 60, 2); star(64, 14, 4);
        break;
      case 'heiter':
        sun(30, 30, 11, 15, 21, 3, YEL);
        cloud(46 + 3 * Math.sin(t * 0.8), 50, 1, CLOUD);
        break;
      case 'heiter-nacht':
        moon(30, 30, 14);
        star(66, 14, 1);
        cloud(46 + 3 * Math.sin(t * 0.8), 50, 1, CLOUD);
        break;
      case 'wolke':
        cloud(30 + 4 * Math.sin(t * 0.6), 34, 0.75, CLOUD2);
        cloud(46 + 4 * Math.sin(t * 0.6 + 2.2), 50, 1, CLOUD);
        break;
      case 'nebel':
        for (let i = 0; i < 4; i++) {
          const y = 20 + i * 14, len = i % 2 ? 44 : 56, x = 40 - len / 2 + 6 * Math.sin(t * 0.9 + i * 1.3);
          o.line(x, y, x + len, y, 5, FOG, 1);
        }
        break;
      case 'niesel':
        cloud(40, 30, 1, CLOUD);
        for (let i = 0; i < 3; i++) {
          const p = frac(t * 0.7 + i / 3), x = 28 + i * 12, y = 52 + p * 20;
          o.line(x, y, x, y + 3, 3, BLUE, 1 - p);
        }
        break;
      case 'regen':
        cloud(40, 28, 1, RAIN);
        for (let i = 0; i < 4; i++) drop(i, 4, 1.4, 26 + i * 11);
        break;
      case 'schnee':
        cloud(40, 28, 1, CLOUD);
        for (let i = 0; i < 4; i++) {
          const p = frac(t * 0.5 + i / 4);
          o.circle(24 + i * 11 + 3 * Math.sin(t * 2 + i * 1.7), 50 + p * 24, 3, WHITE, 1 - p * 0.6);
        }
        break;
      case 'gewitter': {
        cloud(40, 28, 1, DARK);
        const m = t % 2.6, on = m < 0.1 || (m > 0.2 && m < 0.32);
        bolt([44, 44, 35, 58, 45, 58, 36, 74], 4, YEL, on ? 1 : 0.3);
        drop(0, 2, 1.4, 26);
        drop(1, 2, 1.4, 62);
        break;
      }
      case 'sonnenaufgang': horizon(YEL, true); break;
      case 'sonnenuntergang': horizon(ORANGE, false); break;
      case 'pv': {
        sun(16, 18, 7, 10, 14, 3, YEL);
        for (let i = 0; i < 3; i++) {
          const p = frac(t * 0.8 + i / 3);
          o.circle(24 + 20 * p, 26 + 28 * p, 2.5, YEL, Math.sin(p * PI));
        }
        bolt([22, 44, 66, 44, 74, 70, 14, 70, 22, 44], 2.5, BLUE, 1);
        for (const f of [1 / 3, 2 / 3]) o.line(22 + 44 * f, 44, 14 + 60 * f, 70, 2.5, BLUE, 1);
        o.line(18, 57, 70, 57, 2.5, BLUE, 1);
        break;
      }
      case 'laden': {
        battery();
        const h = 44 * Math.min(1, frac(t / 2.4) * 1.15);
        if (h > 1) o.box(31, 65 - h, 49, 65, 2, GREEN, 1);
        bolt([43, 30, 36, 45, 44, 45, 37, 60], 3, WHITE, 1);
        break;
      }
      case 'akku-voll':
        battery();
        o.box(31, 23, 49, 65, 2, GREEN, 0.75 + 0.25 * Math.sin(t * 2));
        bolt([34, 44, 39, 50, 47, 37], 3, WHITE, 1);
        break;
      case 'auto':
        o.box(20, 27, 56, 44, 9, CLOUD, 1);
        o.box(8, 40, 72, 58, 7, CLOUD, 1);
        o.box(25, 31, 37, 40, 3, BLACK, 1);
        o.box(40, 31, 51, 40, 3, BLACK, 1);
        for (const x of [24, 56]) { o.circle(x, 58, 8, BLACK, 1); o.circle(x, 58, 6, DARK, 1); }
        o.circle(69, 46, 2.5, YEL, 0.4 + 0.6 * (0.5 + 0.5 * Math.sin(t * 2)));
        break;
      case 'blitz':
        bolt([46, 10, 30, 42, 48, 42, 34, 72], 6, YEL, 0.6 + 0.4 * (0.5 + 0.5 * Math.sin(t * 4)));
        break;
      default: break;
    }
  }

  // Draws into a 2D canvas context with the icon's top-left corner at (x, y) and edge size px.
  function paint(c2d, name, t, x, y, px) {
    const k = px / SIZE, X = (v) => x + v * k, Y = (v) => y + v * k;
    const hex = (col) => '#' + col.toString(16).padStart(6, '0');
    draw(name, t, {
      circle(cx, cy, r, col, opa) {
        c2d.globalAlpha = opa; c2d.fillStyle = hex(col);
        c2d.beginPath(); c2d.arc(X(cx), Y(cy), r * k, 0, 2 * PI); c2d.fill();
      },
      line(x1, y1, x2, y2, w, col, opa) {
        c2d.globalAlpha = opa; c2d.strokeStyle = hex(col); c2d.lineWidth = w * k; c2d.lineCap = 'round';
        c2d.beginPath(); c2d.moveTo(X(x1), Y(y1)); c2d.lineTo(X(x2), Y(y2)); c2d.stroke();
      },
      box(x1, y1, x2, y2, r, col, opa) {
        c2d.globalAlpha = opa; c2d.fillStyle = hex(col);
        c2d.beginPath(); c2d.roundRect(X(x1), Y(y1), (x2 - x1) * k, (y2 - y1) * k, r * k); c2d.fill();
      },
      frame(x1, y1, x2, y2, r, w, col, opa) {
        // LVGL draws the border inside the box
        c2d.globalAlpha = opa; c2d.strokeStyle = hex(col); c2d.lineWidth = w * k;
        c2d.beginPath();
        c2d.roundRect(X(x1 + w / 2), Y(y1 + w / 2), (x2 - x1 - w) * k, (y2 - y1 - w) * k, Math.max(0, r - w / 2) * k);
        c2d.stroke();
      },
    });
    c2d.globalAlpha = 1;
  }

  const api = { SIZE, NAMES, resolve, draw, paint };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.KnobbiIcons = api;
})(typeof window !== 'undefined' ? window : globalThis);
