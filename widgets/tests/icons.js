// node widgets/tests/icons.js <output of firmware/test/test_icons> — checks that the C icons
// (firmware/main/icons.c) draw the same shapes as widgets/icons.js.
const fs = require('fs');
const I = require('../icons.js');
const names = ['sonne', 'mond', 'heiter', 'heiter-nacht', 'wolke', 'nebel', 'niesel', 'regen', 'schnee',
  'gewitter', 'sonnenaufgang', 'sonnenuntergang', 'pv', 'laden', 'akku-voll', 'auto', 'blitz',
  ' Sonne-Nacht ', 'heiter-nacht', 'regen-nacht', 'xyz', ''];
const times = [0, 0.05, 0.37, 1.234, 2.65, 7.9, 1234.567];
const out = [];
const rec = (kind) => (...a) => out.push([kind, ...a]);
const ops = { circle: rec('circle'), line: rec('line'), box: rec('box'), frame: rec('frame') };
for (const n of names) {
  out.push(['icon', `[${n}] -> ${I.resolve(n)}`]);
  for (const t of times) { out.push(['t', t]); I.draw(n, t, ops); }
}
const want = fs.readFileSync(process.argv[2], 'utf8').trim().split('\n');
let fail = 0;
if (want.length !== out.length) { console.log(`FAIL icons: C has ${want.length} lines, JS ${out.length}`); fail++; }
for (let i = 0; i < Math.min(want.length, out.length) && fail < 10; i++) {
  const c = want[i], j = out[i];
  let ok;
  if (j[0] === 'icon') ok = c === 'icon ' + j[1];
  else {
    const f = c.split(' ');
    ok = f[0] === j[0] && f.length === j.length && f.slice(1).every((x, k) => Math.abs(Number(x) - j[k + 1]) < 1e-3);
  }
  if (!ok) { fail++; console.log(`FAIL icons line ${i + 1}\n  C  ${c}\n  JS ${j.join(' ')}`); }
}
const shapes = out.filter((r) => r[0] !== 'icon' && r[0] !== 't').length;
console.log(fail ? `icons: ${fail} differences` : `icons: C and JS agree (${shapes} shapes)`);
process.exit(fail ? 1 : 0);
