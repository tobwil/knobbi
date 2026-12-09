// node widgets/tests/run.js — checks engine.js against the shared vectors and the bundled widgets.
process.env.TZ = 'UTC';
const fs = require('fs');
const path = require('path');
const W = require('../engine.js');
const I = require('../icons.js');
const v = JSON.parse(fs.readFileSync(path.join(__dirname, 'vectors.json'), 'utf8'));
let fail = 0;
const check = (got, want, label) => {
  if (got !== want) { fail++; console.log(`FAIL ${label}\n  got  ${JSON.stringify(got)}\n  want ${JSON.stringify(want)}`); }
};
for (const [tpl, want] of v.cases) check(W.render(tpl, { root: v.data, cfg: v.cfg, now: v.now }), want, tpl);
check(JSON.stringify(W.request({ source: { url: 'https://x/{{cfg.ort}}', headers: { Authorization: 'Bearer {{cfg.leer}}', A: 'b' } } }, v.cfg).headers), '{"A":"b"}', 'empty header dropped');
check(JSON.stringify(W.request({ source: { url: 'https://x', headers: { Authorization: 'Bearer {{cfg.ort}}' } } }, v.cfg).headers), '{"Authorization":"Bearer Berlin"}', 'header kept');
for (const [tpl, item, want] of v.item_cases) check(W.render(tpl, { root: v.data, item, cfg: v.cfg, now: v.now }), want, tpl);

for (const [xml, want] of v.feeds) {
  check(JSON.stringify(W.parseFeed(xml)), JSON.stringify(want), 'feed ' + xml.slice(0, 40).replace(/\n/g, ' '));
}

const dir = path.join(__dirname, '..');
for (const f of fs.readdirSync(dir).filter((f) => f.endsWith('.json'))) {
  const spec = JSON.parse(fs.readFileSync(path.join(dir, f), 'utf8'));
  const errs = W.validate(spec);
  check(errs.join(' '), '', `${f} validates`);
  check(spec.id + '.json', f, `${f} file name matches id`);
  const base = path.join(dir, 'samples', spec.id);
  const sample = ['.json', '.xml'].map((e) => base + e).find((f) => fs.existsSync(f));
  if (sample) {
    const text = fs.readFileSync(sample, 'utf8');
    const data = spec.source && spec.source.format === 'rss' ? W.parseFeed(text) : JSON.parse(text);
    const out = W.evaluate(spec, data, {}, v.now);
    const shown = out.type === 'list' ? out.rows.map((r) => r.title).join(' / ') || out.empty
      : out.type === 'image' ? `${out.label} · ${out.sub} [${out.src}]`
      : `${out.label} ${out.text}${out.unit} ${out.sub}${out.icon ? ` [${out.icon}]` : ''}`;
    if (spec.view.icon !== undefined) check(I.resolve(out.icon) !== '', true, `${f} draws an icon`);
    if (out.type === 'image') check(/^https?:\/\/\S+$/.test(out.src), true, `${f} renders an image address`);
    console.log(`${spec.id.padEnd(16)} ${shown}`);
    if (out.type === 'list') check(out.rows.length > 0 || out.empty !== '', true, `${f} shows something`);
    else check(out.value !== '', true, `${f} has a value`);
  }
}
console.log(fail ? `${fail} failed` : 'all passed');
process.exit(fail ? 1 : 0);
