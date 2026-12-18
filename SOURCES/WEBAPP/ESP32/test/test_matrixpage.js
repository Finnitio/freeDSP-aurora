// Browser-facing contract checks for the hand-written Matrix page.
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
const assert = require("assert");
const fs = require("fs");
const vm = require("vm");

const header = fs.readFileSync(
  "SOURCES/WEBAPP/ESP32/aurora/matrixpage.h",
  "utf8"
);
const script = header.match(/<script>\n([\s\S]*?)<\/script>/);
assert(script, "matrix page script not found");

let request;
const context = {
  console,
  document: {
    body: { className: "" },
    addEventListener() {},
    getElementById() { return { innerHTML: "", textContent: "" }; },
  },
  fetch(url, options) {
    request = { url, options };
    return Promise.resolve({
      ok: true,
      status: 200,
      text: () => Promise.resolve("{}"),
    });
  },
  setTimeout,
  clearTimeout,
  AbortController,
};
vm.createContext(context);
vm.runInContext(script[1], context);

const realCoeffs = context.coeffs;
const realDraw = context.draw;
const realPlot = context.plot;
const realAbResult = context.abResult;

async function main() {
  context.activePreset = 2;
  context.draw = () => {};

  await context.send("out", 3, { gain: -2 });
  assert.deepStrictEqual(JSON.parse(request.options.body), {
    ch: "out",
    idx: 3,
    preset: 2,
    gain: -2,
  });

  context.st = {
    buses: [{ gain: 12, gainBypass: false, slots: [] }],
    outs: [{ gain: -7.5, gainBypass: false, slots: [] }],
  };
  context.cf = { fs: 48000, bq: [[1, 0, 0, 0, 0]] };
  context.view = { ch: "bus", idx: 0 };
  assert.strictEqual(context.mag(1000), 12,
    "an Input channel with no active filtering plots its positive Channel gain");

  context.view = { ch: "out", idx: 0 };
  assert.strictEqual(context.mag(1000), -7.5,
    "an Output channel with no active filtering plots its negative Channel gain");
  context.st.outs[0].gainBypass = true;
  assert.strictEqual(context.mag(1000), 0,
    "gain bypass plots unity without clearing the stored gain");
  assert.strictEqual(context.st.outs[0].gain, -7.5);
  context.st.outs[0].gainBypass = false;
  assert.strictEqual(context.mag(1000), -7.5,
    "disabling bypass restores the stored gain contribution");

  context.st.buses[0].gain = 3;
  context.view = { ch: "bus", idx: 0 };
  context.cf.bq = [[0.5000000596046448, 0, 0, 0, 0]];
  assert(Math.abs(context.mag(1000) - -3.0205988778409525) < 1e-12,
    "effective gain combines with the firmware-provided quantized Slot response");

  const scheduled = [];
  context.setTimeout = (fn, ms) => ms >= context.ASK_MS ? 0 : scheduled.push(fn);  // without ask()'s time limit
  context.coeffs = () => {};
  context.st.gainmin = -80;
  context.st.gainmax = 12;
  context.st.choices = [{ c: 1 }];
  context.st.peq = { fmin: 20, fmax: 20000 };
  context.drawF();
  scheduled.shift()();
  context.st.buses[0].gain = 4;
  context.drawF();
  assert.strictEqual(scheduled.length, 1,
    "a live gain state change schedules a fresh plot response without a Slot edit");
  scheduled.shift()();
  context.st.buses[0].gainBypass = true;
  context.drawF();
  assert.strictEqual(scheduled.length, 1,
    "toggling gain bypass schedules a fresh plot response without a Slot edit");

  // A coeffs reply still in flight when the user opens another Channel belongs to
  // the old Channel; plotting it would combine its biquads with the new Channel's gain.
  context.coeffs = realCoeffs;
  context.plot = () => {};
  context.document.getElementById = () => ({ innerHTML: "", textContent: "", style: {} });
  context.st.buses[0].name = "Input 1";
  Object.assign(context.st.outs[0], { name: "Out 1", delayUs: 0, delaySamples: 0, delayMm: 0 });
  let reply;
  context.fetch = (url) => {
    request = { url };
    return Promise.resolve({ ok: true, status: 200, text: () => new Promise((res) => { reply = (o) => res(JSON.stringify(o)); }) });
  };
  context.openF("bus", 0);
  context.coeffs();
  assert.strictEqual(request.url, "/matrix/coeffs?ch=bus&idx=0");
  await new Promise((res) => setImmediate(res));
  context.openF("out", 0);
  reply({ fs: 48000, bq: [[2, 0, 0, 0, 0]] });
  await new Promise((res) => setImmediate(res));
  assert.strictEqual(context.cf, null,
    "a coeffs reply for the previously opened Channel is not plotted for the new one");
  await commitTests();
  await switchTests();
  await exportImportTests();
  await filterFileTests();
  filterFileExportTests();
  filterLayoutTests();
  masterVolumeTests();
  await volumeWheelTests();
  await filterNameTests();
  headerLayoutTests();
  await clearTests();
  frameTests();
  await presetUsedTests();
  await presetNameTests();
  await presetTestTests();
  await connectionLostTests();
  evaluationTests();
  namingTests();
  filterOnlyInputTests();
  inputOneOneTests();
  await routeTests();
  await linksPageTests();
  await inputLinksGridTests();
  plotTests();
  plotAxisTests();
  plotGridTests();
  console.log("matrix page tests passed");
}

// ---- Filter view plot: draws on a canvas that records every stroked line, so the tests read
// the drawn grid and curve. The response comes from a stand-in mag(f) in dB.
const CURVE = "#60c060";
function drawPlot(curve, width) {
  const lines = [], texts = [];
  let path = [];
  const g = {
    strokeStyle: "", fillStyle: "", font: "", lineWidth: 1,
    clearRect() {}, save() {}, restore() {},
    beginPath() { path = []; },
    moveTo(x, y) { path.push([[x, y]]); },
    lineTo(x, y) { path[path.length - 1].push([x, y]); },
    stroke() { path.forEach((p) => lines.push({ style: g.strokeStyle, points: p })); },
    fillText(t, x, y) { texts.push({ text: t, x, y }); },
  };
  const cv = { width: width || 600, height: 200, clientWidth: width || 600, getContext: () => g };
  const saved = { plot: context.plot, mag: context.mag, cf: context.cf, byId: context.document.getElementById };
  context.plot = realPlot;
  context.mag = curve;
  context.cf = curve ? { fs: 48000, bq: [] } : null;
  context.document.getElementById = (id) => (id == "plot" ? cv : saved.byId(id));
  try { context.plot(); } finally { Object.assign(context, { plot: saved.plot, mag: saved.mag, cf: saved.cf }); context.document.getElementById = saved.byId; }
  return { cv, texts, lines, curve: lines.filter((l) => l.style == CURVE) };
}
function plotTests() {
  // A steep high-pass far below the shown range: the curve ends at the bottom edge, it does not
  // run along it. A notch that dips below the range and comes back is drawn up to the edge on both sides.
  const hp = drawPlot((f) => (f < 100 ? -80 : 0));
  const H = hp.cv.height, pts = hp.curve.flatMap((l) => l.points);
  assert(pts.length, "the curve is drawn");
  assert(pts.every(([, y]) => y >= 0 && y <= H), "every curve point lies inside the plot");
  for (const l of hp.curve)
    for (let i = 1; i < l.points.length; i++)
      assert(!(l.points[i - 1][1] == H && l.points[i][1] == H), "no curve segment runs along the bottom edge");
  const notch = drawPlot((f) => (f > 900 && f < 1100 ? -80 : 0));
  assert.strictEqual(notch.curve.length, 2, "a notch below the range splits the curve in two");
  assert.strictEqual(notch.curve[0].points.at(-1)[1], notch.cv.height, "the curve reaches the bottom edge going down");
  assert.strictEqual(notch.curve[1].points[0][1], notch.cv.height, "and starts there again coming back");
}
function plotAxisTests() {
  const near = (a, b, msg) => assert(Math.abs(a - b) < 1e-6, msg + ": " + a + " vs " + b);
  const ys = (p) => p.curve.flatMap((l) => l.points.map(([, y]) => y));
  const labels = (p) => p.texts.map((t) => t.text).filter((t) => / dB$/.test(t));
  // 20 dB per decade: 3 decades over the width, 18 dB over the height.
  const flat = drawPlot(() => 4.2);
  assert.strictEqual(flat.cv.height, 180, "600 px wide: 3 decades of 200 px, 18 dB of 180 px");
  assert.strictEqual(drawPlot(() => 0, 1568).cv.height, 470, "the height follows the shown width");
  // The top is the curve's maximum rounded up to the next 3 dB line, the range 18 dB below it.
  ys(flat).forEach((y) => near(y, 180 * 1.8 / 18, "4.2 dB lies 1.8 dB under the +6 dB top"));
  assert.deepStrictEqual(labels(flat), ["6 dB", "0 dB", "-6 dB", "-12 dB"]);
  ys(drawPlot(() => 3)).forEach((y) => near(y, 0, "a maximum on a 3 dB line is the top"));
  const neg = drawPlot(() => -7.5);
  ys(neg).forEach((y) => near(y, 180 * 1.5 / 18, "a negative maximum: the top is -6 dB"));
  assert.deepStrictEqual(labels(neg), ["-6 dB", "-12 dB", "-18 dB", "-24 dB"]);
  const peak = drawPlot((f) => (f > 900 && f < 1100 ? 10 : -3));
  assert.strictEqual(labels(peak)[0], "12 dB", "the top follows the highest point of the curve");
  // Labels stay inside the plot, the top one under its line.
  flat.texts.forEach((t) => assert(t.y > 0 && t.y <= 180, "label " + t.text + " inside the plot"));
  // No response yet: the default range has 0 dB as its top. The frequency axis stays 20 Hz - 20 kHz.
  const none = drawPlot(null);
  assert.deepStrictEqual(labels(none), ["0 dB", "-6 dB", "-12 dB", "-18 dB"]);
  const f100 = none.texts.find((t) => t.text === 100);
  assert(Math.abs(f100.x - 2 - 139.794) < 1e-3, "100 Hz lies log10(5) = 0.699 of 3 decades into 600 px");
}

// Grid: major lines (labelled) every 6 dB and at 100, 1k, 10k; minor lines (fainter, no label)
// every 3 dB in between and at 2-9 x each decade.
function plotGridTests() {
  const p = drawPlot(() => 4.2), H = p.cv.height, W = p.cv.width;  // top +6 dB, bottom -12 dB
  const grid = p.lines.filter((l) => l.style != CURVE);
  const styles = [...new Set(grid.map((l) => l.style))];
  assert.strictEqual(styles.length, 2, "major and minor lines look different: " + styles);
  const Hz = (x) => Math.round(20 * Math.pow(1000, x / W));
  const major = grid.find((l) => l.points[0][0] == l.points[1][0] && Hz(l.points[0][0]) == 100).style;
  const minor = styles.find((s) => s != major);
  const at = (style, horizontal) => grid.filter((l) => l.style == style && (l.points[0][1] == l.points[1][1]) == horizontal)
    .map((l) => (horizontal ? l.points[0][1] : l.points[0][0]));
  const dB = (y) => Math.round((6 - 18 * y / H) * 1000) / 1000;
  assert.deepStrictEqual(at(major, true).map(dB), [6, 0, -6, -12]);
  assert.deepStrictEqual(at(minor, true).map(dB), [3, -3, -9]);
  assert.deepStrictEqual(at(major, false).map(Hz), [100, 1000, 10000]);
  assert.deepStrictEqual(at(minor, false).map(Hz),
    [20, 30, 40, 50, 60, 70, 80, 90, 200, 300, 400, 500, 600, 700, 800, 900,
     2000, 3000, 4000, 5000, 6000, 7000, 8000, 9000, 20000]);
  assert.strictEqual(p.texts.length, 3 + 4, "only the major lines are labelled");
}

// ---- Naming (GLOSSARY): the page says Input channels and Output channels, never Bus.
// The visible text is what is left of the HTML once tags and attribute values are dropped.
function visibleText(html) { return html.replace(/<[^>]*>/g, " "); }
function namingTests() {
  const main = header.match(/<div id="main">([\s\S]*?)\n<\/div>\n<div id="flt"/);
  const headings = [...main[1].matchAll(/<h2>(.*?)<\/h2>/g)].map((m) => m[1]);
  assert.deepStrictEqual(headings.slice(0, 2), ["Input channels", "Output channels"]);
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.draw = realDraw;
  context.view = null;
  context.st = sample();
  context.draw();
  for (const id of ["buses", "outs"])
    assert(!/\bBus/.test(visibleText(element(id).innerHTML)), id + " shows no Bus: " + element(id).innerHTML);
  assert(!/\bBus/.test(visibleText(main[1])), "the matrix page markup shows no Bus");
}

// ---- Routes: an Output row offers the firmware's five routes in mux order, labelled by the
// Input channels' names (escaped); the select and each option carry the full label as tooltip.
async function routeTests() {
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.draw = realDraw;
  context.view = null;
  context.st = sample();
  context.st.routes = ["Main L", "Main R", "Main L + Main R", "Tops <L>", "Input 2.1"];
  context.st.outs[0].route = 3;
  context.draw();
  const out = element("outs").innerHTML;
  const route = out.match(/<select class='src' title="([^"]*)" onchange="send\('out',0,\{route:[^"]*\)">([\s\S]*?)<\/select>/);
  assert(route, "Output 1 has a route select: " + out);
  assert.strictEqual(route[1], "Tops &lt;L>", "the select's tooltip is the chosen route");
  const options = [...route[2].matchAll(/<option value='(\d+)'( selected)? title="([^"]*)">([^<]*)<\/option>/g)];
  assert.deepStrictEqual(options.map((m) => [m[1], m[4]]),
    [["0", "Main L"], ["1", "Main R"], ["2", "Main L + Main R"], ["3", "Tops &lt;L>"], ["4", "Input 2.1"]]);
  assert(options.every((m) => m[3] == m[4]), "each option's tooltip is its label");
  assert.deepStrictEqual(options.filter((m) => m[2]).map((m) => m[4]), ["Tops &lt;L>"]);

  // a refused rename (duplicate name) puts the field back, even while it keeps the focus
  assert(/onchange="rename\(this,'bus',0\)"/.test(element("buses").innerHTML), element("buses").innerHTML);
  const field = { value: "Input 2", closest: () => true, tagName: "INPUT" };
  context.document.activeElement = field;
  const name0 = context.st.buses[0].name;
  context.fetch = (url, options) => {
    request = { url, options };
    return Promise.resolve({ ok: false, status: 400,
      text: () => Promise.resolve('the name "Input 2" is already taken by Input 2') });
  };
  await context.rename(field, "bus", 0);
  assert.deepStrictEqual(JSON.parse(request.options.body), { ch: "bus", idx: 0, preset: context.activePreset, name: "Input 2" });
  assert.strictEqual(field.value, name0, "the field shows the model's name again");
  assert.strictEqual(element("msg").textContent, 'the name "Input 2" is already taken by Input 2');

  // a rename committed with Enter keeps the focus in the Input list: the Output list is still rebuilt
  element("buses").innerHTML = "old inputs";
  context.document.activeElement = { tagName: "INPUT", closest: (sel) => sel == "#buses" };
  context.st.routes[0] = "Main L";
  context.draw();
  assert.strictEqual(element("buses").innerHTML, "old inputs", "the list being typed in is not rebuilt");
  assert(/>Main L<\/option>/.test(element("outs").innerHTML), "the route selects show the new name");

  // a filter-only Input channel names the Input it follows by that one's name
  context.document.activeElement = null;
  context.st.buses[0].name = "Main L";
  context.st.buses.push({ name: "", after: 0, used: 0, budget: 10, free: 10, slots: [] });
  context.draw();
  assert(/<select class='src' disabled><option>Main L<\/option><\/select>/.test(element("buses").innerHTML), element("buses").innerHTML);
  context.st.buses[0].name = " ";
  context.draw();
  assert(/<select class='src' disabled><option>Input 1<\/option><\/select>/.test(element("buses").innerHTML), "a blank name shows the default");
  context.view = null;
}

// ---- Input 3/4 (ADR 0007): filter-only rows show their name, the Input they follow (a disabled
// select in the Source column) and the Filter button, but no Source, Mute or dB field; their Filter
// page has no gain block.
function filterOnlyInputTests() {
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.draw = realDraw;
  context.view = null;
  context.st = sample();
  context.st.buses.push({ name: "Mains L", after: 0, used: 0, budget: 10, free: 10, slots: [] });
  context.draw();
  const rows = element("buses").innerHTML.split("<div class='row crow'>").slice(1);
  assert.strictEqual(rows.length, 2);
  const in3 = rows[1];
  assert(/value="Mains L"/.test(in3), in3);
  const follows = in3.match(/<select class='src' disabled>([\s\S]*?)<\/select>/);
  assert(follows && follows[1] == "<option>Input 1</option>", "Input 3 says which Input it follows: " + in3);
  assert(/openF\('bus',1\)/.test(in3) && />Filter</.test(in3), "Input 3 has the Filter button");
  assert(!/source/.test(in3), "no Source dropdown");
  assert(!/>Muted?</.test(in3) && !/mute:/.test(in3), "no Mute button: " + in3);
  assert(!/>dB</.test(in3) && !/id='gbus1'/.test(in3), "no dB field");
  assert(/source:/.test(rows[0]) && /Mute/.test(rows[0]) && />dB</.test(rows[0]), "Input 1 keeps them");

  context.plot = () => {};
  context.coeffs = () => {};
  context.openF("bus", 1);
  assert(!/Gain/.test(element("top").innerHTML) && !/gain/.test(element("top").innerHTML),
    "the Filter page of Input 3 has no gain block: " + element("top").innerHTML);
  context.cf = { fs: 48000, bq: [[0.5000000596046448, 0, 0, 0, 0]] };
  assert(Math.abs(context.mag(1000) - -6.0205988778409525) < 1e-12, "the plot of Input 3 has no Channel gain");
  context.view = null;
}

// ---- Input 3/4 are shown as "Input 1.1"/"Input 2.1" (GLOSSARY: Input channel), their rows line up
// with Input 1/2: name, Source column, Mute column, Filter button in the same grid columns.
function inputOneOneTests() {
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.draw = realDraw;
  context.view = null;
  context.st = sample();
  const filterOnly = (after) => ({ name: "", after, used: 0, budget: 10, free: 10, slots: [] });
  context.st.buses = [context.st.buses[0], Object.assign({}, context.st.buses[0], { name: "Input 2" }),
    filterOnly(0), filterOnly(1)];
  assert.deepStrictEqual([0, 1, 2, 3].map((i) => context.defName("bus", i)),
    ["Input 1", "Input 2", "Input 1.1", "Input 2.1"]);
  assert.strictEqual(context.defName("out", 0), "Output 1");
  assert.strictEqual(context.defName("out", 7), "Output 8");

  context.draw();
  const rows = element("buses").innerHTML.split("<div class='row crow'>").slice(1);
  assert.strictEqual(rows.length, 4, "every Input row is a grid row: " + element("buses").innerHTML);
  // the cells of a row in order: an <option> list counts as part of its select
  const cellsOf = (row) => [...row.replace(/<option[^]*?<\/option>/g, "").matchAll(/<(input|select|button|span)\b([^>]*)>/g)]
    .map((m) => m[1] + (/class='(\w+)/.exec(m[2]) || ["", ""])[1]);
  assert.deepStrictEqual(cellsOf(rows[0]), ["inputname", "selectsrc", "buttonmute", "buttonmute", "inputnum", "span"]);
  for (const r of [2, 3]) {
    assert.deepStrictEqual(cellsOf(rows[r]), ["inputname", "selectsrc", "spannomute", "buttonmute"],
      "Input " + (r - 1) + ".1: the Filter button sits in Input 1/2's Filter column: " + rows[r]);
    assert(/>Filter</.test(rows[r]));
  }
  assert(/<select class='src' disabled><option>Input 2<\/option><\/select>/.test(rows[3]), rows[3]);

  const css = header.match(/<style>([\s\S]*?)<\/style>/)[1];
  assert(/\.crow\{display:grid;grid-template-columns:minmax\(0,1fr\) minmax\(0,1fr\) 56px 56px 76px 20px/.test(css),
    "name and Source columns share the width left by fixed Mute, Filter and dB columns");
  assert(/select\.src:disabled\{[^}]*opacity:1/.test(css), "the disabled select stays readable");
  assert(!/\.after\b/.test(css) && !/class='after'/.test(header), "no more \"after Input n\" text");

  context.plot = () => {};
  context.coeffs = () => {};
  context.openF("bus", 2);
  assert.strictEqual(input("ftitle").value, "");
  assert.strictEqual(input("ftitle").placeholder, "Input 1.1", "an unnamed Input 3 is titled Input 1.1");
  context.st.buses[3].name = "Mains R";
  context.openF("bus", 3);
  assert.strictEqual(input("ftitle").value, "Mains R");
  context.view = null;
}

// ---- Links page: a third view, drawn only from st.links (the firmware decides greying and holders).
function linksState() {
  const s = sample();
  s.outs = [0, 1, 2].map((i) => Object.assign({}, s.outs[0], { name: "Out " + (i + 1) }));
  s.links = {
    bus: { max: 4, aspects: ["mute", "filters", "gain"], links: [] },
    out: { max: 4, aspects: ["mute", "filters", "gain", "delay", "polarity"], links: [
      { name: "Mains", cells: { mute: [true, true, false], filters: [true, false, false],
        gain: [false, false, false], delay: ["n/a", false, false], polarity: [true, false, true] } },
      { name: "Output B", cells: { mute: ["held by Mains", "held by Mains", true],
        filters: ["held by Mains", true, true], gain: [false, false, false], delay: [false, false, false],
        polarity: ["held by Mains", false, "held by Mains"] } },
    ] },
  };
  return s;
}
// The checkboxes of a Links card as {aspect, ch, checked, disabled, title, change}.
function cells(html) {
  return [...html.matchAll(/<input\b([^>]*type='checkbox'[^>]*)>/g)].map((m) => {
    const a = attrs(m[1]);
    return { aspect: a["data-a"], ch: Number(a["data-ch"]), checked: /\schecked\b/.test(m[1]),
      disabled: /\sdisabled\b/.test(m[1]), title: a.title || "", change: handler(a.onchange) };
  });
}
async function linksPageTests() {
  const main = header.match(/<div id="main">([\s\S]*?)\n<\/div>\n<div id="flt"/)[1];
  assert(!/id="(buslinks|outlinks)"/.test(main), "the Matrix page has no Link group blocks");
  assert(/id="spdif"[^]*<button[^>]*onclick="openL\(\)"[^>]*>Links<\/button>/.test(main),
    "a Links button sits below SPDIF out");
  assert(!/linkPanel|linkOpts|sendLink|linkGroup/.test(script[1]), "the old Link group UI is gone");

  const posts = [];
  context.fetch = (url, options) => {
    posts.push({ url, body: JSON.parse(options.body) });
    return Promise.resolve({ ok: true, status: 200, text: () => Promise.resolve(JSON.stringify(context.st)) });
  };
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.draw = realDraw;
  context.view = null;
  context.activePreset = 2;
  context.st = linksState();
  context.draw();
  assert(!/Mains/.test(element("outs").innerHTML), "the Matrix page shows no Links");
  assert(!/<select[^>]*link/i.test(element("outs").innerHTML), "no per-row link dropdown");

  context.openL();
  assert.strictEqual(element("main").style.display, "none");
  assert.strictEqual(element("lnk").style.display, "");
  const html = element("lcards").innerHTML;
  assert(/value="Mains"/.test(html) && /value="Output B"/.test(html), "one card per Link with its name");
  assert(/<th[^>]*>Mute<\/th>[^]*<th[^>]*>Filters<\/th>[^]*<th[^>]*>Gain<\/th>[^]*<th[^>]*>Delay<\/th>[^]*<th[^>]*>Polarity<\/th>/.test(html),
    "the Outputs side has the columns Mute, Filters, Gain, Delay, Polarity");
  assert(/1 Out 1/.test(visibleText(html)), "a row names the Channel number and name");
  const c = cells(html);
  assert.strictEqual(c.length, 2 * 3 * 5);
  const at = (card, aspect, ch) => c[card * 15 + ch * 5 + ["mute", "filters", "gain", "delay", "polarity"].indexOf(aspect)];
  assert(at(0, "mute", 0).checked && !at(0, "mute", 2).checked && !at(0, "mute", 2).disabled);
  assert(at(0, "delay", 0).disabled && at(0, "delay", 0).title == "n/a", "a cell that does not exist is greyed out");
  const held = at(1, "filters", 0);
  assert(held.disabled && !held.checked && held.title == "held by Mains", "a held cell names its Link");
  assert(at(0, "polarity", 0).checked && at(0, "polarity", 2).checked && !at(0, "polarity", 1).checked);
  assert(at(1, "polarity", 2).disabled && at(1, "polarity", 2).title == "held by Mains");
  // a column with a single tick has no effect: marked incomplete
  const heads = (card) => [...html.split("<table")[card + 1].matchAll(/<th\b([^>]*)>(\w+)<\/th>/g)]
    .map((m) => [m[2], /\binc\b/.test(m[1])]);
  assert.deepStrictEqual(heads(0), [["Mute", false], ["Filters", true], ["Gain", false], ["Delay", false], ["Polarity", false]]);
  assert.deepStrictEqual(heads(1), [["Mute", true], ["Filters", false], ["Gain", false], ["Delay", false], ["Polarity", false]]);

  // ticks, rename and delete act at once
  const tickEl = { checked: true };
  at(0, "gain", 1).change.call(tickEl, {});
  await flush();
  assert.deepStrictEqual(posts.pop().body,
    { link: { side: "out", i: 0, aspect: "gain", ch: 1, on: true }, preset: 2 });
  at(0, "mute", 1).change.call({ checked: false }, {});
  await flush();
  assert.deepStrictEqual(posts.pop().body.link, { side: "out", i: 0, aspect: "mute", ch: 1, on: false });
  at(0, "polarity", 1).change.call({ checked: true }, {});
  await flush();
  assert.deepStrictEqual(posts.pop().body.link, { side: "out", i: 0, aspect: "polarity", ch: 1, on: true });
  const rename = [...html.matchAll(/<input\b([^>]*class='name'[^>]*)>/g)].map((m) => attrs(m[1]));
  handler(rename[1].onchange).call({ value: "Subs" }, {});
  await flush();
  assert.deepStrictEqual(posts.pop().body.link, { side: "out", i: 1, name: "Subs" });
  const del = buttons("lcards").filter((b) => b.text == "Delete");
  assert.strictEqual(del.length, 2);
  del[0].click({});
  await flush();
  assert.deepStrictEqual(posts.pop().body.link, { side: "out", i: 0, op: "del" });

  // + Add Link creates the next one; disabled at the side's limit from the firmware
  context.addLink();
  await flush();
  assert.deepStrictEqual(posts.pop().body, { link: { side: "out", op: "add" }, preset: 2 });
  assert.strictEqual(element("ladd").disabled, false);
  const someCells = context.st.links.out.links[0].cells;
  const outputLinks = (n) => [..."ABCDEFGH"].slice(0, n).map((c) => ({ name: "Output " + c, cells: someCells }));
  context.st.links.out.max = 8;
  context.st.links.out.links = outputLinks(7);
  context.draw();
  assert.strictEqual(element("ladd").disabled, false);
  context.st.links.out.links = outputLinks(8);
  context.draw();
  assert.strictEqual(element("ladd").disabled, true, "+ Add Link is disabled at 8 Output Links");
  assert.strictEqual(buttons("lcards").filter((b) => b.text == "Delete").length, 8);

  // the side selector: Inputs shows the Input channels' Links with their own columns
  context.linkSide("bus");
  context.st.links.bus.links = [{ name: "Input A", cells: { mute: [false], filters: [true], gain: [false] } }];
  context.draw();
  const bus = element("lcards").innerHTML;
  assert(/value="Input A"/.test(bus) && !/Delay|Polarity/.test(bus) && /1 Input 1/.test(visibleText(bus)));
  assert(/class='on'[^>]*>Inputs</.test(element("lsel").innerHTML));
  context.addLink();
  await flush();
  assert.deepStrictEqual(posts.pop().body.link, { side: "bus", op: "add" });

  // a rename being typed is not rebuilt away by a reply
  const typing = { tagName: "INPUT", closest: (sel) => sel == "#lcards" };
  context.document.activeElement = typing;
  element("lcards").innerHTML = "typing";
  context.draw();
  assert.strictEqual(element("lcards").innerHTML, "typing");
  context.document.activeElement = null;

  context.closeL();
  assert.strictEqual(element("main").style.display, "");
  assert.strictEqual(element("lnk").style.display, "none");
  assert(/<div id="lnk" style="display:none">/.test(header));
}

// The Inputs grid: Input 1-4 as rows; Input 3/4 offer only Filters, and the greying, holders
// and ticks come from st.links like on the Outputs side.
async function inputLinksGridTests() {
  const posts = [];
  context.fetch = (url, options) => {
    posts.push({ url, body: JSON.parse(options.body) });
    return Promise.resolve({ ok: true, status: 200, text: () => Promise.resolve(JSON.stringify(context.st)) });
  };
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.draw = realDraw;
  context.view = null;
  context.activePreset = 1;
  context.st = linksState();
  const filterOnly = (name, after) => ({ name, after, used: 0, budget: 10, free: 10, slots: [] });
  context.st.buses = [Object.assign({}, context.st.buses[0], { name: "Input 1" }),
    Object.assign({}, context.st.buses[0], { name: "Input 2" }), filterOnly("Mains L", 0), filterOnly("Mains R", 1)];
  context.st.links.bus.links = [
    { name: "System", cells: { mute: [true, true, "n/a", "n/a"], filters: [true, false, true, false],
      gain: [true, false, "n/a", "n/a"] } },
    { name: "Input B", cells: { mute: ["held by System", "held by System", "n/a", "n/a"],
      filters: ["held by System", false, "held by System", false], gain: ["held by System", false, "n/a", "n/a"] } },
  ];
  context.openL();
  context.linkSide("bus");
  const html = element("lcards").innerHTML;
  assert(/value="System"/.test(html) && /value="Input B"/.test(html), "one card per Input Link");
  const heads = (card) => [...html.split("<table")[card + 1].matchAll(/<th\b([^>]*)>(\w+)<\/th>/g)]
    .map((m) => [m[2], /\binc\b/.test(m[1])]);
  assert.deepStrictEqual(heads(0), [["Mute", false], ["Filters", false], ["Gain", true]],
    "the Inputs side has Mute, Filters, Gain; a single tick is incomplete");
  assert.deepStrictEqual(heads(1), [["Mute", false], ["Filters", false], ["Gain", false]]);
  const text = visibleText(html);
  assert(/1 Input 1[^]*2 Input 2[^]*1\.1 Mains L[^]*2\.1 Mains R/.test(text),
    "Input 1, 2, 1.1, 2.1 are the rows: " + text);
  const c = cells(html);
  assert.strictEqual(c.length, 2 * 4 * 3);
  const at = (card, aspect, ch) => c[card * 12 + ch * 3 + ["mute", "filters", "gain"].indexOf(aspect)];
  for (const ch of [2, 3])
    for (const a of ["mute", "gain"])
      assert(at(0, a, ch).disabled && !at(0, a, ch).checked && at(0, a, ch).title == "n/a",
        "Input " + (ch + 1) + " has no " + a + " cell");
  assert(at(0, "filters", 2).checked && !at(0, "filters", 2).disabled, "Input 3 shares filters with Input 1");
  assert(!at(0, "filters", 3).disabled && !at(0, "filters", 3).checked, "Input 4 can be ticked for filters");
  const held = at(1, "filters", 2);
  assert(held.disabled && held.title == "held by System", "a held Input 3 cell names its Link");
  assert(!at(1, "filters", 3).disabled);

  at(0, "filters", 3).change.call({ checked: true }, {});
  await flush();
  assert.deepStrictEqual(posts.pop().body, { link: { side: "bus", i: 0, aspect: "filters", ch: 3, on: true }, preset: 1 });
  at(0, "mute", 1).change.call({ checked: false }, {});
  await flush();
  assert.deepStrictEqual(posts.pop().body.link, { side: "bus", i: 0, aspect: "mute", ch: 1, on: false });
  context.closeL();
}

// ---- Connection lost: an action the DSP does not answer opens the dialog, the controls go back to
// the last confirmed state, and only Retry asks the DSP again.
async function connectionLostTests() {
  for (const m of script[1].matchAll(/\bfetch\("([^"]*)"/g))
    assert(["/wificonfig", "/wifi", "/pwdap", "/apoff"].includes(m[1]), m[1] + " is requested through ask()");
  assert(/id="lost" style="display:none"/.test(header), "the dialog starts closed");
  for (const id of ["export", "fexport"])
    assert(new RegExp('id="' + id + '"[^>]*onclick="probe\\(\\)"').test(header), id + " notices a lost connection");

  const sent = [];
  let state = sample(), up = true, status = 200;
  context.fetch = (url, options) => {
    const post = options && options.method == "POST";
    sent.push(url);
    if (!up) return Promise.reject(new TypeError("Failed to fetch"));
    const body = url == "/idle" ? "1" : url == "/mvol" ? '{"vol":-30}' : url == "/matrix" ? JSON.stringify(state)
      : post ? "" : JSON.stringify({ pre: state.preset, used: [true, true, true, true] });
    return Promise.resolve({ ok: status == 200, status, text: () => Promise.resolve(status == 200 ? body : "refused") });
  };
  const settle = async () => { for (let i = 0; i < 20; i++) await flush(); };
  const open = () => element("lost").style.display == "";
  const unanswered = async (what, f) => {
    up = false;
    f();
    await settle();
    assert(open(), what + " without an answer opens the dialog");
    up = true;
    context.lostClose();
  };
  element("lost").style.display = "none";
  Object.assign(context, { draw: realDraw, plot() {}, view: null, lnk: null, ab: null, switching: false, vt: 0, setTimeout, clearTimeout });
  context.document.activeElement = null;
  await context.load();
  await settle();
  assert(!open());

  // An error status is an answer.
  status = 400;
  await context.send("out", 0, { mute: true });
  assert(!open() && element("msg").textContent == "refused");
  status = 200;

  // A lost edit: the field shows the confirmed value again, also while it has the focus.
  const g = input("gout0");
  focus(g);
  type(g, "-3");
  up = false;
  key(g, "Enter");
  await settle();
  assert(open());
  assert.strictEqual(element("losttext").textContent, "Connection to the DSP lost. Your last change may not have been applied.");
  assert.strictEqual(context.document.activeElement.id, "lostretry", "Retry has the focus");
  assert.strictEqual(input("gout0").value, "-6", "the unconfirmed value is not shown");
  sent.length = 0;
  await context.send("out", 0, { mute: true });
  context.sendVol("-5");
  assert.deepStrictEqual(sent, [], "nothing is sent while the dialog is open");
  assert.strictEqual(element("vol").value, -30);

  // Retry: fails and stays open, then reloads the state without sending the change again.
  await context.lostRetry();
  assert(open() && element("losttext").textContent == "Still no answer from the DSP.");
  assert.strictEqual(element("lostretry").disabled, false);
  up = true;
  state.outs[0].gain = -9;
  sent.length = 0;
  await context.lostRetry();
  await settle();
  assert(!open(), "Retry closes the dialog once the state is read");
  assert.deepStrictEqual(sent.sort(), ["/idle", "/matrix", "/mvol", "/preset"]);
  assert.strictEqual(input("gout0").value, "-9", "the DSP's state is shown");
  assert.strictEqual(element("msg").textContent, "");

  // Close (or Esc): the next action without an answer opens it again; nothing stays locked.
  up = false;
  context.send("out", 0, { mute: true });
  await settle();
  context.clearKey({ key: "Escape", preventDefault() {} });
  assert(!open(), "Esc closes the dialog");
  await unanswered("an edit", () => context.send("out", 0, { mute: true }));
  await unanswered("the volume", () => context.sendVol("-10"));
  assert.strictEqual(element("vol").value, -30, "the slider goes back to the confirmed volume");
  await unanswered("a Preset switch", () => context.preset(1));
  await unanswered("a Preset import", () => context.importPreset("{}"));
  await unanswered("Clear", () => context.clearPreset());
  await unanswered("Export", () => context.probe());
  context.openF("out", 0);
  await unanswered("a Filter file import", () => context.importFilter("x"));
  context.coeffs = realCoeffs;
  context.csig = "shown";
  await unanswered("opening a Filter row", () => context.coeffs());
  assert.notStrictEqual(context.csig, "shown", "the plot is read again later");
  context.coeffs = () => {};
  context.closeF();
  assert(!context.editsBlocked(), "the page is not locked");

  // A Preset test that cannot start goes back to its setup instead of locking the page.
  context.abSel = [0, 1];
  await unanswered("the start of a Preset test", () => context.abStart());
  assert.strictEqual(context.ab, null);
  assert.strictEqual(element("tset").style.display, "");
  context.abClose();

  // No whole answer within the time limit counts as lost, also if it stops after the headers.
  for (const silent of [(o) => new Promise((y, n) => o.signal.addEventListener("abort", () => n(new Error("aborted")))),
                        (o) => Promise.resolve({ ok: true, status: 200, text: () => silent0(o) })]) {
    context.fetch = (url, o) => silent(o);
    await assert.rejects(context.ask("/idle", null, 10));
    assert(open());
    context.lostClose();
  }
}
function silent0(o) { return new Promise((y, n) => o.signal.addEventListener("abort", () => n(new Error("aborted")))); }

// ---- Commit: text fields send on Enter, Tab or click outside, never while typing.
// A tiny stand-in for the browser: the inputs the page renders are parsed from its HTML and
// their inline handlers run in the page's context, as a browser would run them.
const flush = () => new Promise((res) => setImmediate(res));
let made = {};
const els = {};
function element(id) {
  if (els[id]) return els[id];
  let html = "";
  return (els[id] = {
    id, textContent: "", style: {}, value: "", focus() { focus(this); },
    get innerHTML() { return html; },
    set innerHTML(h) {  // a rebuild replaces the inputs it held
      for (const m of html.matchAll(/<input\b([^>]*)>/g)) delete made[attrs(m[1]).id];
      html = h;
    },
  });
}
function attrs(tag) {
  const a = {};
  for (const m of tag.matchAll(/([\w-]+)=(['"])(.*?)\2/g)) a[m[1]] = m[3];
  return a;
}
function handler(code) {
  return code ? vm.runInContext("(function(event){" + code + "})", context) : null;
}
function rendered() {
  const all = [];
  for (const holder of Object.values(els))
    for (const m of holder.innerHTML.matchAll(/<input\b([^>]*)>/g)) all.push(attrs(m[1]));
  return all;
}
// The input with this id in the current DOM, created the way a browser would.
function input(id) {
  if (made[id]) return made[id];
  const a = rendered().find((x) => x.id === id);
  if (!a) throw new Error("no input " + id);
  const el = { id, tagName: "INPUT", type: a.type, value: a.value, dataset: {},
    placeholder: a.placeholder, className: a.class || "", closest: () => true,
    blur() { if (context.document.activeElement === this) focus(null); } };
  for (const k in a) if (k.startsWith("data-")) el.dataset[k.slice(5)] = a[k];
  el.onkeydown = handler(a.onkeydown);
  el.onblur = handler(a.onblur);
  return (made[id] = el);
}
function focus(el) {  // Tab or a click moves the focus; the field left behind gets blur
  const prev = context.document.activeElement;
  context.document.activeElement = el;
  if (prev && prev !== el && prev.onblur) prev.onblur.call(prev, {});
}
function key(el, k) { el.onkeydown.call(el, { key: k, preventDefault() {} }); }
function type(el, text) { el.value = text; }

function sample() {
  return {
    preset: 2, gainmin: -80, gainmax: 12, delaymax: 1920, slopemin: 0.1, slopemax: 1.5,
    types: ["peq"], choices: [{ t: "peq", c: 1 }],
    peq: { fmin: 20, fmax: 20000, qmin: 0.1, qmax: 20, gmin: -24, gmax: 12 },
    sources: [{ v: 0, n: "In 1" }], routes: ["Input 1"], spdifopts: [], spdifout: 0,
    links: { bus: { max: 4, aspects: ["mute", "filters", "gain"], links: [] },
      out: { max: 4, aspects: ["mute", "filters", "gain", "delay", "polarity"], links: [] } },
    buses: [{ name: "Input 1", source: 0, mute: false, gain: 0, gainBypass: false,
      used: 0, budget: 10, free: 10, slots: [] }],
    outs: [{ name: "Out 1", route: 0, mute: false, gain: -6, gainBypass: false,
      polarity: false, delayUs: 0, delaySamples: 0, delayMm: 0, delayBypass: false,
      used: 1, budget: 10, free: 9,
      slots: [{ type: "peq", freq: 1000, q: 0.7, gain: 0, bypass: false, avail: 10 }] }],
  };
}
// The firmware accepts a patch and applies it to the state.
function accept(body) {
  const s = JSON.parse(JSON.stringify(context.st));
  const c = (body.ch == "bus" ? s.buses : s.outs)[body.idx];
  if (body.slot) {
    for (const k of ["freq", "q", "gain", "slope"]) if (k in body.slot) c.slots[body.slot.i][k] = body.slot[k];
  } else {
    if ("gain" in body) c.gain = body.gain;
    if ("delayUs" in body)  // quantized to whole samples at 48 kHz
      Object.assign(c, { delayUs: 104.16666, delaySamples: 5, delayMm: 35.7 });
  }
  return { ok: true, status: 200, text: JSON.stringify(s) };
}

async function commitTests() {
  let posts = [], reply = accept;
  context.draw = realDraw;
  context.plot = () => {};
  context.coeffs = () => {};
  context.activePreset = 2;
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.document.querySelectorAll = (sel) => {
    assert.strictEqual(sel, "input.num");
    return rendered().filter((a) => /\bnum\b/.test(a.class || "")).map((a) => input(a.id));
  };
  context.fetch = (url, options) => {
    const body = JSON.parse(options.body);
    posts.push({ url, body });
    const r = url == "/matrix" ? reply(body) : { ok: true, status: 200, text: "" };
    return Promise.resolve({ ok: r.ok, status: r.status, text: () => Promise.resolve(r.text) });
  };

  context.st = sample();
  context.view = null;
  context.draw();
  for (const holder of ["buses", "outs"])
    assert(!/type='range'/.test(els[holder].innerHTML), "Channel gain on the Matrix is a text field");

  // Matrix page: Channel gain is sent on Enter, as typed, and not while typing.
  const g = input("gout0");
  assert.strictEqual(g.value, "-6");
  focus(g);
  type(g, "-3");
  assert.strictEqual(posts.length, 0, "typing sends nothing");
  key(g, "Enter");
  assert.deepStrictEqual(posts.pop().body, { ch: "out", idx: 0, preset: 2, gain: -3 });
  await flush();
  assert.strictEqual(context.st.outs[0].gain, -3);
  focus(null);
  assert.strictEqual(posts.length, 0, "clicking outside after Enter does not send the value again");

  // Filter page: frequency, Q and gain are text fields.
  context.openF("out", 0);
  assert(!/type='range'/.test(els.slots.innerHTML + els.top.innerHTML), "the filter page has no sliders");
  const freq = input("s0freq"), q = input("s0q"), sg = input("s0gain");
  assert.strictEqual(freq.value, "1000");
  assert.strictEqual(q.value, "0.7");

  focus(freq);
  type(freq, "1200.0");
  key(freq, "Enter");
  assert.deepStrictEqual(posts.pop().body,
    { ch: "out", idx: 0, preset: 2, slot: { op: "set", i: 0, freq: 1200 } });
  await flush();
  assert.strictEqual(context.st.outs[0].slots[0].freq, 1200);
  assert.strictEqual(freq.value, "1200", "the focused field shows the applied value");

  // Tab on: the frequency is not sent again, an unchanged Q is not sent at all.
  focus(q);
  type(q, "0.70");
  focus(sg);
  assert.strictEqual(posts.length, 0, "an unchanged value on Commit sends no request");

  // Escape restores the old value; the following Commit then sends nothing.
  type(sg, "5");
  key(sg, "Escape");
  assert.strictEqual(sg.value, "0");
  focus(null);
  assert.strictEqual(posts.length, 0, "Escape discards the typed value");

  // Tab commits; a decimal comma is read as a decimal point.
  context.openF("out", 0);
  const q2 = input("s0q");
  focus(q2);
  type(q2, "1,5");
  focus(input("s0gain"));
  assert.deepStrictEqual(posts.pop().body,
    { ch: "out", idx: 0, preset: 2, slot: { op: "set", i: 0, q: 1.5 } });
  await flush();
  assert.strictEqual(q2.value, "1.5");

  // A rejected value: the field shows the previous value again and the reply's reason.
  reply = () => ({ ok: false, status: 400, text: "gain out of range" });
  const sg2 = input("s0gain");
  type(sg2, "99");
  focus(input("s0freq"));
  assert.deepStrictEqual(posts.pop().body,
    { ch: "out", idx: 0, preset: 2, slot: { op: "set", i: 0, gain: 99 } });
  await flush();
  assert.strictEqual(sg2.value, "0", "a rejected value reverts the field");
  assert.strictEqual(els.msg.textContent, "gain out of range");

  // Text that is not a number goes to the firmware, which names the problem.
  reply = () => ({ ok: false, status: 400, text: "freq must be a number" });
  const f2 = input("s0freq");
  type(f2, "abc");
  key(f2, "Enter");
  assert.strictEqual(posts.pop().body.slot.freq, null);
  await flush();
  assert.strictEqual(f2.value, "1200");
  assert.strictEqual(els.msg.textContent, "freq must be a number");

  // A full worker queue (503) is shown like a rejected value: the field reverts.
  reply = () => ({ ok: false, status: 503, text: "busy" });
  const f3 = input("s0freq");
  type(f3, "800");
  key(f3, "Enter");
  assert.strictEqual(posts.pop().body.slot.freq, 800);
  await flush();
  assert.strictEqual(f3.value, "1200", "a busy reply reverts the field");
  assert.strictEqual(els.msg.textContent, "busy");
  assert.strictEqual(posts.length, 0, "a busy reply does not reload the state");

  // Channel gain and delay on the filter page.
  reply = accept;
  focus(null);
  context.openF("out", 0);
  const tg = input("tgout0"), td = input("tdout0");
  assert.strictEqual(tg.value, "-3");
  focus(tg);
  type(tg, "-4.5");
  focus(td);
  assert.deepStrictEqual(posts.pop().body, { ch: "out", idx: 0, preset: 2, gain: -4.5 });
  await flush();
  type(td, "100");
  key(td, "Enter");
  assert.deepStrictEqual(posts.pop().body, { ch: "out", idx: 0, preset: 2, delayUs: 100 });
  await flush();
  assert.strictEqual(td.value, "104.2", "the delay field shows the applied, sample-quantized delay");
  assert(/104\.2 &micro;s = 5 samples/.test(els.dapp.innerHTML), "the applied label follows the Commit");
  assert.strictEqual(posts.length, 0);

  // Master volume stays a live slider.
  context.sendVol("-20");
  assert.strictEqual(posts.pop().url, "/mvol");
}

// ---- Preset switch: from the click until the new Preset's state has loaded, no edit is sent.
async function switchTests() {
  const sent = [];  // edits that reached the network
  let timers = [], held = null, state = sample(), vol = -60;
  context.setTimeout = (fn, ms) => ms >= context.ASK_MS ? 0 : timers.push(fn);  // without ask()'s time limit
  context.clearTimeout = (id) => { if (id) timers[id - 1] = null; };
  const tick = () => { const t = timers; timers = []; t.forEach((fn) => fn && fn()); };
  const settle = async () => { for (let i = 0; i < 10; i++) await flush(); };
  const res = (ok, status, text) => ({ ok, status, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });
  context.fetch = (url, options) => {
    const post = options && options.method == "POST";
    if (url == "/preset" && post) return new Promise((r) => { held = r; });
    if (url == "/idle") return Promise.resolve(res(true, 200, "1"));
    if (!post) {
      if (url == "/matrix") return Promise.resolve(res(true, 200, JSON.stringify(state)));
      if (url == "/mvol") return Promise.resolve(res(true, 200, JSON.stringify({ vol })));
      return Promise.resolve(res(true, 200, JSON.stringify({ pre: state.preset })));
    }
    const body = JSON.parse(options.body);
    sent.push({ url, body });
    if (url == "/matrix" && body.preset != state.preset) return Promise.resolve(res(false, 409, "stale preset"));
    return Promise.resolve(res(true, 200, url == "/matrix" ? JSON.stringify(state) : ""));
  };
  context.vt = 0;  // the earlier slider test's throttle timer belonged to the old timer stub
  focus(null);
  context.closeF();
  context.st = sample();
  context.activePreset = 2;
  context.draw();

  // Matrix page: the master volume slider is being dragged when Preset B is clicked.
  // The volume is global (not part of a Preset), so the drag goes on through the switch.
  context.sendVol("-20");
  context.sendVol("-19");  // waits for the 100 ms throttle
  assert.deepStrictEqual(sent.map((x) => x.body.vol), [-20]);
  sent.length = 0;
  context.preset(1);
  tick();  // the throttle runs out during the switch
  assert.deepStrictEqual(sent.map((x) => x.body), [{ vol: -19 }],
    "the throttled volume is still sent during the switch");
  context.sendVol("-18");  // still dragging
  tick();
  vol = -18;
  assert.deepStrictEqual(sent.map((x) => x.body), [{ vol: -19 }, { vol: -18 }]);
  sent.length = 0;
  const g = input("gout0");
  focus(g);
  type(g, "-1");
  key(g, "Enter");  // a Commit during the switch
  focus(null);
  context.send("out", 0, { mute: true });  // a click during the switch
  assert.deepStrictEqual(sent, [], "no Preset edit is sent while the preset switches");

  state = sample();
  state.preset = 1;
  state.outs[0].gain = -10;
  held(res(true, 200, ""));
  await settle();
  tick();
  await settle();
  assert.deepStrictEqual(sent, [], "edits from before or during the switch are dropped, not replayed");
  assert.strictEqual(Number(els.vol.value), -18,"the switch leaves the dragged volume where it is");
  assert.strictEqual(input("gout0").value, "-10", "the field shows the new preset's gain");

  // After the reload, edits resume and are tagged with the new Preset.
  context.sendVol("-25");
  const g2 = input("gout0");
  focus(g2);
  type(g2, "-2");
  key(g2, "Enter");
  await settle();
  assert.deepStrictEqual(sent.map((x) => x.body),
    [{ vol: -25 }, { ch: "out", idx: 0, preset: 1, gain: -2 }]);
  assert(!sent.some((x) => x.url == "/matrix" && x.body.preset != 1), "the edit is accepted");
  state.outs[0].gain = -2;
  focus(null);
  tick();
  sent.length = 0;

  // Filter page: a Commit by blur and a click during a switch that fails.
  context.openF("out", 0);
  context.preset(3);
  const freq = input("s0freq");
  focus(freq);
  type(freq, "500");
  focus(null);  // blur commits
  context.bypass(0, true);
  assert.deepStrictEqual(sent, [], "no filter edit is sent while the preset switches");
  held(res(false, 409, "preset switch in progress"));
  await settle();
  assert.deepStrictEqual(sent, [], "the dropped Commit is not replayed after a failed switch");
  assert.strictEqual(context.activePreset, 1, "a failed switch keeps the old preset");
  assert.strictEqual(input("s0freq").value, "1000", "a failed switch keeps the old preset's values");

  // A failed switch re-enables edits.
  const f2 = input("s0freq");
  focus(f2);
  type(f2, "800");
  key(f2, "Enter");
  await settle();
  assert.deepStrictEqual(sent.map((x) => x.body),
    [{ ch: "out", idx: 0, preset: 1, slot: { op: "set", i: 0, freq: 800 } }]);
  focus(null);
}

// ---- Filter file export: the filter dialog downloads the open Channel's file from the firmware.
function filterFileExportTests() {
  const flt = header.match(/<div id="flt"[\s\S]*?<\/div>\n<div id="wifi"/);
  const link = flt && flt[0].match(/<a\b[^>]*id="fexport"[^>]*>/);
  assert(link && /\bdownload\b/.test(link[0]), "the filter dialog offers a Filter file download");
  context.document.getElementById = element;
  context.st = sample();
  context.coeffs = () => {};
  context.openF("out", 0);
  assert.strictEqual(element("fexport").href, "/matrix/filterfile?ch=out&idx=0");
  context.openF("bus", 0);
  assert.strictEqual(element("fexport").href, "/matrix/filterfile?ch=bus&idx=0",
    "the link follows the open Channel");
  context.closeF();
}

// ---- Matrix page header: the Preset name above the A-D row (larger font, constant height),
// Export/Import right-aligned in that row, WiFi/Links/Test in a row of their own below SPDIF out.
function headerLayoutTests() {
  const main = header.match(/<div id="main">([\s\S]*?)\n<\/div>\n<div id="flt"/)[1];
  const lines = main.split("\n");
  const at = (re) => lines.findIndex((l) => re.test(l));
  const pname = at(/id="pname"/), presets = at(/id="presets"/), spdif = at(/id="spdif"/);
  assert(pname >= 0 && pname < presets, "the Preset name sits on its own line above the A-D buttons");
  assert(!/id="presets"/.test(lines[pname]), "the Preset name is not in the A-D row");
  const abRow = lines[presets];
  assert(/id="export"[^]*>Import</.test(abRow), "Export and Import share the A-D row");
  assert(!/openL\(\)|abOpen\(\)|openWifi\(\)/.test(abRow), "Links/Test/WiFi left the A-D row");
  const tools = at(/openWifi\(\)/);
  assert(tools > spdif, "WiFi sits below SPDIF out");
  assert(/openWifi\(\)[^]*>WiFi<[^]*openL\(\)[^]*>Links<[^]*abOpen\(\)[^]*>Test</.test(lines[tools]),
    "WiFi, Links and Test form one row");
  const beforeMain = header.slice(header.indexOf("<body"), header.indexOf('<div id="main">'));
  assert(!/openWifi/.test(beforeMain), "WiFi left the page header");

  const css = header.match(/<style>([\s\S]*?)<\/style>/)[1];
  const size = css.match(/#presetname\{[^}]*font-size:(\d+)px/);
  assert(size && Number(size[1]) > 14, "the Preset name is larger than the 14 px body text");
  assert(/#presetname\{[^}]*height:\d+px/.test(css), "the Preset name has a fixed height, empty or not");
  assert(/#clear\{[^}]*margin-left:auto/.test(css), "Clear/Export/Import are pushed to the right of the A-D row");
  assert(/id="clear"[^>]*>Clear<\/button><a id="export"[^]*>Import</.test(abRow), "the order is Clear, Export, Import");
  assert(/<button id="clear" class="file danger"/.test(abRow) && /\.danger\{background-color:#802020\}/.test(css), "Clear is red");
}

// ---- Clear: a dialog asks first; Cancel has the focus, Esc and a click beside the box cancel; only
// its Clear button posts /matrix/clear for the active Preset. Not during a Preset test.
async function clearTests() {
  const els = {};
  const getEl = context.document.getElementById;
  context.document.getElementById = (id) => (els[id] = els[id] || { innerHTML: "", textContent: "", style: { display: "none" },
    focus() { focused = id; } });
  let focused = null;
  const posts = [];
  context.fetch = (url, o) => { posts.push([url, o && o.method]);
    return Promise.resolve({ ok: true, status: 200, text: () => Promise.resolve(JSON.stringify(Object.assign(sample(), { preset: 1 }))) }); };
  context.draw = () => {};
  context.activePreset = 1;
  context.presetNames = ["", "Living room"];
  context.switching = false;
  context.ab = null;

  context.clearOpen();
  assert.strictEqual(els.clr.style.display, "", "the dialog opens");
  assert.strictEqual(focused, "clrno", "Cancel has the focus");
  assert(/^Reset Preset B \u00b7 Living room to the Baseline\?/.test(els.clrtext.textContent), els.clrtext.textContent);
  assert(/cannot be undone/.test(els.clrtext.textContent));
  let prevented = false;
  context.clearKey({ key: "Enter", preventDefault() { prevented = true; } });
  assert.strictEqual(els.clr.style.display, "", "Enter does nothing by itself (it presses the focused Cancel)");
  context.clearKey({ key: "Escape", preventDefault() { prevented = true; } });
  assert(prevented && els.clr.style.display == "none", "Esc closes the dialog");
  assert.deepStrictEqual(posts, [], "nothing was cleared");

  const dlg = header.match(/<div id="clr"[^>]*>/)[0];
  assert(/onclick="if\(event.target==this\)clearClose\(\)"/.test(dlg), "a click beside the box cancels");
  assert(/<button id="clrno" onclick="clearClose\(\)">Cancel<\/button><button id="clryes" class="danger" onclick="clearPreset\(\)">Clear<\/button>/.test(header));

  context.clearOpen();
  await context.clearPreset();
  await new Promise((r) => setImmediate(r));
  assert.deepStrictEqual(posts, [["/matrix/clear?preset=1", "POST"]]);
  assert.strictEqual(els.clr.style.display, "none");
  assert.strictEqual(els.msg.textContent, "Preset cleared");
  assert.strictEqual(context.switching, false);

  // during a Preset test the dialog does not open
  context.ab = {};
  context.clearOpen();
  assert.strictEqual(els.clr.style.display, "none");
  context.ab = null;
  context.draw = realDraw;
  context.document.getElementById = getEl;
}

// ---- Matrix page frames: Presets+Vol, Input channels, Output channels and SPDIF out each sit in
// a frame (1 px white border, 8 px padding) with their heading inside; WiFi/Links/Test below them.
// The SPDIF out select does not stretch over the whole row (it has the Source select's size).
// ---- Master volume: the matrix Plugin reaches +20 dB; both sliders mark 0 dB and a boost shows its sign.
function masterVolumeTests() {
  const css = header.match(/<style>([\s\S]*?)<\/style>/)[1];
  for (const id of ["vol", "tvol"]) {
    const m = header.match(new RegExp('<span class="gain volw"><input type="range" id="' + id + '"([^>]*)></span>'));
    assert(m, id + " sits in the 0 dB marker wrapper");
    const a = attrs(m[1]);
    assert.deepStrictEqual([a.min, a.max, a.step], ["-80", "20", "0.5"], id + ": -80..+20 dB in 0.5 dB steps");
  }
  // The marker sits at 0 dB: (0 - min) / (max - min) = 80 % along the track.
  assert(/\.volw::after\{[^}]*left:calc\(8px \+ \(100% - 16px\) \* \.8\)/.test(css), "the 0 dB line is 80 % along the track");
  const shown = {};
  const getEl = context.document.getElementById;
  context.document.getElementById = (id) => (shown[id] = shown[id] || { value: "", textContent: "" });
  context.showVol("20");
  assert.strictEqual(shown.volv.textContent, "+20.0 dB");
  assert.strictEqual(shown.tvolv.textContent, "+20.0 dB");
  context.showVol("0");
  assert.strictEqual(shown.volv.textContent, "0.0 dB");
  context.showVol(-60);
  assert.strictEqual(shown.volv.textContent, "-60.0 dB");
  context.document.getElementById = getEl;
}

// The mouse wheel over either Vol slider: 0.5 dB per notch, clamped, the page does not scroll;
// touchpad pixels are summed to one step per 100 px.
async function volumeWheelTests() {
  for (const id of ["vol", "tvol"])
    assert(new RegExp('id="' + id + '"[^>]*onwheel="wheelVol\\(event,this\\)"').test(header), id + " takes the wheel");
  const shown = {};
  const getEl = context.document.getElementById;
  context.document.getElementById = (id) => (shown[id] = shown[id] || { value: "", textContent: "" });
  const sent = [];
  context.fetch = (url, o) => { sent.push(JSON.parse(o.body).vol); return Promise.resolve({ ok: true, text: () => Promise.resolve("") }); };
  const timers = [];
  context.setTimeout = (fn, ms) => ms >= context.ASK_MS ? 0 : timers.push(fn);  // without ask()'s time limit
  const el = { min: "-80", max: "20", step: "0.5", value: "-30" };
  const wheel = (deltaY, deltaMode = 0) => {
    let prevented = false;
    context.wheelVol({ deltaY, deltaMode, preventDefault() { prevented = true; } }, el);
    assert(prevented, "the page does not scroll");
    el.value = shown.vol.value;  // what showVol() put on the sliders
  };
  const flush = () => { while (timers.length) timers.shift()(); };
  wheel(-100);  // a notch up (Chrome)
  assert.strictEqual(String(el.value), "-29.5");
  flush();
  wheel(3, 1);  // a notch down in lines (Firefox)
  assert.strictEqual(String(el.value), "-30");
  flush();
  for (let i = 0; i < 9; i++) wheel(-30);  // touchpad: 270 px = 2 steps
  assert.strictEqual(String(el.value), "-29");
  flush();
  el.value = "19.5";
  context.vt = 0;
  wheel(-100); flush(); wheel(-100); flush();
  assert.strictEqual(String(el.value), "20", "stops at +20 dB");
  const n = sent.length;
  wheel(-100); flush();
  assert.strictEqual(sent.length, n, "nothing sent beyond the end");
  assert.strictEqual(sent[sent.length - 1], 20);
  // a fast spin is paced like a drag: one request at once, the latest value 100 ms later
  sent.length = 0;
  el.value = "0";
  for (let i = 0; i < 10; i++) wheel(-100);
  assert.deepStrictEqual(sent, [0.5]);
  flush();
  assert.deepStrictEqual(sent, [0.5, 5]);
  flush();
  context.setTimeout = setTimeout;
  context.document.getElementById = getEl;
}

function frameTests() {
  const main = header.match(/<div id="main">([\s\S]*?)\n<\/div>\n<div id="flt"/)[1];
  const css = header.match(/<style>([\s\S]*?)<\/style>/)[1];
  assert(/\.grp\{[^}]*border:1px solid #fff[;}]/.test(css), "a frame has a 1 px white border");
  assert(/\.grp\{[^}]*padding:8px[;}]/.test(css), "a frame has 8 px padding");
  // Each frame is one block: <div class="grp"> ... </div> on lines of its own.
  const frames = [...main.matchAll(/<div class="grp">\n([\s\S]*?)\n<\/div>(?=\n)/g)].map((m) => m[1]);
  assert.strictEqual(frames.length, 4, "four frames on the Matrix page");
  assert(/id="presets"/.test(frames[0]) && /id="vol"/.test(frames[0]) && /id="pname"/.test(frames[0]),
    "frame 1 holds the Preset name, A-D/Export/Import and Vol");
  assert(/^<h2>Input channels<\/h2>\n<div id="buses">/.test(frames[1]), "frame 2: Input channels with its heading");
  assert(/^<h2>Output channels<\/h2>\n<div id="outs">/.test(frames[2]), "frame 3: Output channels with its heading");
  assert(/^<h2>SPDIF out<\/h2>\n[^\n]*id="spdif"/.test(frames[3]), "frame 4: SPDIF out with its heading");
  assert(!frames.some((f) => /openWifi\(\)/.test(f)), "WiFi/Links/Test are in no frame");
  assert(main.indexOf("openWifi()") > main.lastIndexOf('<div class="grp">'), "WiFi/Links/Test sit below the frames");
  assert(/\.grp h2\{[^}]*margin-top:0/.test(css), "a heading starts at the top of its frame");
  assert(/<div class="row crow"><span><\/span><select id="spdif" class="src"/.test(frames[3]),
    "the SPDIF out select sits in a Channel-row grid in the Source column, so it has the Source select's size");
}

// ---- Filter page layout: only the Filter view drops the 640 px page width (body class "wide");
// the Slots sit in a grid of ~300 px cards. The Matrix page keeps its width after Back.
function filterLayoutTests() {
  const css = header.match(/<style>([\s\S]*?)<\/style>/)[1];
  assert(/body\{[^}]*max-width:640px/.test(css), "the Matrix page is limited to 640 px");
  assert(/body\.wide\{[^}]*max-width:none/.test(css), "body.wide lifts the 640 px limit");
  assert(/body\.wide #slots\{[^}]*grid-template-columns:repeat\(auto-fill,minmax\(min\(300px,100%\),1fr\)\)/.test(css),
    "the Slots fill ~300 px columns left to right and wrap");
  assert(/body\.wide #top\{[^}]*grid-template-columns:repeat\(auto-fill,minmax\(min\(300px,100%\),1fr\)\)/.test(css),
    "Gain, Polarity and Delay sit in one row on the Slots' grid, each a Slot card wide");
  assert(/body\.wide #top \.slot\{margin:0\}/.test(css), "the grid gap spaces the blocks");
  context.document.getElementById = element;
  context.st = sample();
  context.coeffs = () => {};
  const draw = context.draw;
  context.draw = () => {};
  const body = context.document.body;
  body.className = "";
  context.openF("out", 0);
  assert.strictEqual(body.className, "wide", "the Filter view uses the full width");
  context.openF("bus", 0);
  assert.strictEqual(body.className, "wide");
  // The plot draws at its shown width, so its labels are not stretched on a wide screen.
  const g = new Proxy({}, { get: (t, k) => (k in t ? t[k] : () => {}), set: (t, k, v) => ((t[k] = v), true) });
  const cv = { width: 600, height: 200, clientWidth: 1568, getContext: () => g };
  const plot = context.plot, byId = context.document.getElementById;
  context.plot = realPlot;
  context.document.getElementById = (id) => (id == "plot" ? cv : byId(id));
  context.plot();
  assert.strictEqual(cv.width, 1568, "the plot canvas follows its shown width");
  context.plot = plot;
  context.document.getElementById = byId;
  context.closeF();
  assert.strictEqual(body.className, "", "Back restores the 640 px Matrix page");
  context.draw = draw;
}

// ---- Filter page title: the Channel name is a text field like the name on the Matrix page.
// Commit on Enter or leaving the field (Back included), Escape restores, empty shows the default name.
async function filterNameTests() {
  context.document.getElementById = element;
  context.document.activeElement = null;
  context.draw = realDraw;
  context.plot = () => {};
  context.coeffs = () => {};
  context.view = null;
  context.activePreset = 2;
  context.st = sample();
  context.st.buses.push({ name: "", after: 0, used: 0, budget: 10, free: 10, slots: [] });
  const sent = [];
  context.fetch = (url, options) => {
    const body = JSON.parse(options.body);
    sent.push(body);
    const s = JSON.parse(JSON.stringify(context.st));
    (body.ch == "bus" ? s.buses : s.outs)[body.idx].name = body.name;
    return Promise.resolve({ ok: true, status: 200, text: () => Promise.resolve(JSON.stringify(s)) });
  };
  const title = () => input("ftitle");
  const settle = async () => { for (let i = 0; i < 5; i++) await flush(); };

  context.openF("bus", 1);
  assert.strictEqual(title().value, "", "an empty name stays empty");
  assert.strictEqual(title().placeholder, "Input 1.1", "the default name shows greyed out");
  assert.strictEqual(rendered().find((a) => a.id == "ftitle").maxlength, "16");
  const css = header.match(/<style>([\s\S]*?)<\/style>/)[1];
  assert(/#ftitle\{[^}]*font-size:18px/.test(css), "the field has the heading's size (dark.css sets 14px on *)");
  assert(/#ftitle\{[^}]*border:1px solid transparent/.test(css) && /#ftitle:hover,#ftitle:focus\{border-color:#808080\}/.test(css),
    "a border only on hover or focus");

  // Enter commits once, against the open Channel and the active Preset.
  context.openF("out", 0);
  assert.strictEqual(title().value, "Out 1");
  let el = title();
  focus(el);
  type(el, "Woofer L");
  key(el, "Enter");
  await settle();
  assert.deepStrictEqual(sent, [{ ch: "out", idx: 0, preset: 2, name: "Woofer L" }]);
  assert.strictEqual(title().value, "Woofer L");

  // Escape restores the old name and sends nothing.
  el = title();
  focus(el);
  type(el, "xyz");
  key(el, "Escape");
  await settle();
  assert.strictEqual(sent.length, 1, "Escape sends nothing");
  assert.strictEqual(context.document.activeElement, null, "Escape leaves the field");
  assert.strictEqual(title().value, "Woofer L");

  // A name is cut to 16 bytes, whole characters only; leaving the field commits.
  el = title();
  focus(el);
  type(el, "\u00c4".repeat(9));
  focus(null);
  await settle();
  assert.strictEqual(sent.pop().name, "\u00c4".repeat(8));

  // Not redrawn while typed in; follows the model (a Filter file import) once left.
  el = title();
  focus(el);
  type(el, "Typing");
  context.st.outs[0].name = "Imported";
  context.draw();
  assert.strictEqual(title().value, "Typing", "no rebuild under the typing user");
  key(el, "Escape");
  context.draw();
  assert.strictEqual(title().value, "Imported");

  // Left without a change, the field shows the model's name, even one changed while it had focus.
  el = title();
  focus(el);
  context.st.outs[0].name = "Renamed";
  context.draw();
  assert.strictEqual(title().value, "Imported", "no rebuild while it has focus");
  focus(null);
  assert.strictEqual(title().value, "Renamed", "redrawn from the model once left");
  context.st.outs[0].name = "Imported";
  context.draw();

  // A stray second blur of a committed field sends nothing.
  let before = sent.length;
  el = title();
  focus(el);
  type(el, "Once");
  key(el, "Enter");
  el.onblur.call(el, {});
  await settle();
  assert.deepStrictEqual(sent.slice(before).map((b) => b.name), ["Once"], "one commit per change");

  // Back while the field is being edited leaves it, which saves the name, once; the Matrix row shows it.
  before = sent.length;
  el = title();
  focus(el);
  type(el, "Mid");
  context.closeF();
  assert.notStrictEqual(context.document.activeElement, el, "Back leaves the field");
  focus(null);  // the hidden field loses the focus after Back
  el.onblur.call(el, {});  // a late blur of the closed page's field
  await settle();
  assert.deepStrictEqual(sent.slice(before), [{ ch: "out", idx: 0, preset: 2, name: "Mid" }], "Back saves once");
  assert(/value="Mid"/.test(element("outs").innerHTML), element("outs").innerHTML);

  // Input 1.1 can be renamed and cleared again.
  context.openF("bus", 1);
  el = title();
  focus(el);
  type(el, "Mains L");
  key(el, "Enter");
  await settle();
  el = title();
  focus(el);
  type(el, "");
  key(el, "Enter");
  await settle();
  assert.deepStrictEqual(sent.slice(-2).map((b) => [b.ch, b.idx, b.name]), [["bus", 1, "Mains L"], ["bus", 1, ""]]);
  assert.strictEqual(title().value, "");
  context.closeF();
}

// ---- Autosave is the only save: Export/Import of a Preset file is the only manual save/load.
async function exportImportTests() {
  const main = header.match(/<div id="main">([\s\S]*?)\n<\/div>\n<div id="flt"/);
  assert(main, "matrix main area not found");
  assert(!/\b(store|save)\b/i.test(main[1]), "the matrix page has no store/save control");
  assert(!/["']\/store["']/.test(script[1]), "the matrix page never posts /store");
  const exp = main[1].match(/<a\b[^>]*id="export"[^>]*>/);
  assert(exp, "the matrix page offers Export");
  assert(/href="\/preset\.param"/.test(exp[0]) && /\bdownload\b/.test(exp[0]),
    "Export downloads the active Preset from /preset.param");
  assert(/<input\b[^>]*type="file"[^>]*onchange="importFile\(this\)"/.test(main[1]),
    "the matrix page offers Import of a Preset file");

  const sent = [];
  let held = null, state = sample();
  const res = (ok, status, text) => ({ ok, status, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });
  context.fetch = (url, options) => {
    const post = options && options.method == "POST";
    if (url.startsWith("/matrix/import")) {
      sent.push({ url, body: options.body });
      return new Promise((r) => { held = r; });
    }
    if (!post) {
      if (url == "/matrix") return Promise.resolve(res(true, 200, JSON.stringify(state)));
      if (url == "/mvol") return Promise.resolve(res(true, 200, JSON.stringify({ vol: -18 })));
      return Promise.resolve(res(true, 200, JSON.stringify({ pre: state.preset })));
    }
    sent.push({ url, body: JSON.parse(options.body) });
    return Promise.resolve(res(true, 200, JSON.stringify(state)));
  };
  const settle = async () => { for (let i = 0; i < 10; i++) await flush(); };
  context.closeF();
  context.st = sample();
  context.activePreset = 2;
  context.draw();

  // Import: the file goes to the active Preset; no Preset edit is sent until it is applied.
  const file = '{"v":4,"buses":[],"outs":[]}';
  context.importPreset(file);
  assert.deepStrictEqual(sent, [{ url: "/matrix/import?preset=2", body: file }]);
  sent.length = 0;
  context.send("out", 0, { mute: true });
  assert.deepStrictEqual(sent, [], "no edit is sent while the import is applied");
  const imported = sample();
  imported.outs[0].gain = -12;
  held(res(true, 200, JSON.stringify(imported)));
  await settle();
  assert.strictEqual(input("gout0").value, "-12", "the page shows the imported Preset");
  assert.strictEqual(els.msg.textContent, "Preset imported");
  context.send("out", 0, { mute: true });
  await settle();
  assert.deepStrictEqual(sent.map((x) => x.body), [{ ch: "out", idx: 0, preset: 2, mute: true }],
    "edits resume after the import");
  sent.length = 0;

  // Imported, but the DSP had no memory for the state (empty reply): the page reads it itself.
  context.importPreset(file);
  sent.length = 0;
  state = sample();
  state.outs[0].gain = -9;
  held(res(true, 200, ""));
  await settle();
  assert.strictEqual(input("gout0").value, "-9", "the state is read after an empty reply");
  assert.strictEqual(els.msg.textContent, "Preset imported");
  state = sample();

  // A rejected file: the reason is shown and the state stays.
  context.st = sample();
  context.draw();
  context.importPreset("not json");
  sent.length = 0;
  held(res(false, 400, "preset is not valid JSON"));
  await settle();
  assert.strictEqual(els.msg.textContent, "Import failed: preset is not valid JSON");
  assert.strictEqual(input("gout0").value, "-6", "a rejected import keeps the shown state");
  context.send("out", 0, { mute: true });
  await settle();
  assert.strictEqual(sent.length, 1, "edits resume after a rejected import");
  sent.length = 0;

  // The file input hands the chosen file's text to the import and is cleared for the next one.
  const picker = { files: [{ text: () => Promise.resolve(file) }], value: "C:\\fakepath\\a.json" };
  context.importFile(picker);
  await settle();
  assert.deepStrictEqual(sent, [{ url: "/matrix/import?preset=2", body: file }]);
  assert.strictEqual(picker.value, "");
  held(res(true, 200, JSON.stringify(sample())));
  await settle();
  sent.length = 0;

  // A reply the page cannot read must not lock the page: edits resume.
  context.importPreset(file);
  sent.length = 0;
  held(res(true, 200, "<html>not the state</html>"));
  await settle();
  assert(/^Import failed/.test(els.msg.textContent), "an unreadable reply is reported");
  context.send("out", 0, { mute: true });
  await settle();
  assert.strictEqual(sent.length, 1, "edits resume after an unreadable import reply");
  sent.length = 0;

  // A file that cannot be read is reported and sends nothing.
  context.importFile({ files: [{ text: () => Promise.reject(new Error("unreadable")) }], value: "x" });
  await settle();
  assert.deepStrictEqual(sent, []);
  assert(/^Import failed/.test(els.msg.textContent), "an unreadable file is reported");
}

// ---- Filter file import: the filter dialog sends the file text for its Channel; the firmware
// answers with the new state or the errors with their line numbers.
async function filterFileTests() {
  const flt = header.match(/<div id="flt"[\s\S]*?\n<\/div>\n/);
  assert(/<input\b[^>]*type="file"[^>]*onchange="importFilterFile\(this\)"/.test(flt[0]),
    "the filter dialog offers Import of a filter file");
  const sent = [];
  let held = null, loads = 0;
  const res = (ok, status, text) => ({ ok, status, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });
  context.fetch = (url, options) => {
    if (url.startsWith("/matrix/filterfile")) {
      sent.push({ url, method: options.method, type: options.headers["Content-Type"], body: options.body });
      return new Promise((r) => { held = r; });
    }
    if (options && options.method == "POST") {
      sent.push({ url, body: JSON.parse(options.body) });
      return Promise.resolve(res(true, 200, JSON.stringify(context.st)));
    }
    if (url == "/matrix") loads++;
    return Promise.resolve(res(true, 200, JSON.stringify(url == "/matrix" ? sample() : { pre: 2, used: [], vol: -20 })));
  };
  const settle = async () => { for (let i = 0; i < 10; i++) await flush(); };
  context.document.activeElement = null;
  context.st = sample();
  context.activePreset = 2;
  context.openF("out", 0);
  const file = "# Aurora filter file v1\nPEQ 1000 0.7 -3\n";

  // The file text goes to the open Channel of the active Preset; edits wait for the reply.
  context.importFilter(file);
  // Not text/plain: ESPAsyncWebServer @1dde9cf takes some text/plain bodies for form data and
  // never passes them to the body handler (hardware-test/01: F02/F03/F05/F08 got no answer).
  assert.deepStrictEqual(sent, [{ url: "/matrix/filterfile?ch=out&idx=0&preset=2", method: "POST",
                                  type: "application/octet-stream", body: file }]);
  sent.length = 0;
  context.send("out", 0, { mute: true });
  assert.deepStrictEqual(sent, [], "no edit is sent while the filter file is applied");
  const imported = sample();
  imported.outs[0].gain = -3;
  held(res(true, 200, JSON.stringify(imported)));
  await settle();
  assert.strictEqual(input("tgout0").value, "-3", "the dialog shows the imported Channel");
  assert.strictEqual(els.msg.textContent, "Filter file imported");
  assert.strictEqual(els.ferr.innerHTML, "");
  context.send("out", 0, { mute: true });
  await settle();
  assert.strictEqual(sent.length, 1, "edits resume after the import");
  sent.length = 0;

  // The firmware numbers a taken name and may rename the Channel that had it: both are named.
  const was = sample();
  const numbered = sample();
  numbered.outs[0].name = "Woofer (2)";
  numbered.buses[0].name = "Main (1)";
  context.importFilter(file);
  held(res(true, 200, JSON.stringify(numbered)));
  await settle();
  assert.strictEqual(els.msg.textContent, "Filter file imported as Woofer (2); Input 1 is now Main (1)");
  sent.length = 0;
  // A Preset import compares with the names in the file; one that is no strict JSON names nothing.
  assert.strictEqual(context.renamedText(context.fileDoc(JSON.stringify(was))),
    "; Input 1 is now Main (1); Output 1 is now Woofer (2)");
  assert.strictEqual(context.renamedText(context.fileDoc("{// comment")), "");
  context.st = imported;
  context.draw();

  // A rejected file: every error is listed (escaped), the Channel stays as shown.
  context.importFilter("x");
  held(res(false, 400, JSON.stringify({ errors: ["line 3: an Input channel has no delay", 'line 5: unknown line "<b>"'] })));
  await settle();
  assert.strictEqual(els.msg.textContent, "Filter file rejected");
  assert.strictEqual(els.ferr.innerHTML,
    "<li>line 3: an Input channel has no delay</li><li>line 5: unknown line &quot;&lt;b>&quot;</li>");
  assert.strictEqual(input("tgout0").value, "-3", "a rejected file keeps the shown Channel");
  sent.length = 0;
  context.send("out", 0, { mute: true });
  await settle();
  assert.strictEqual(sent.length, 1, "edits resume after a rejected file");
  sent.length = 0;

  // A Preset conflict lists the reason and reloads the state.
  loads = 0;
  context.importFilter("x");
  held(res(false, 409, JSON.stringify({ errors: ["Preset changed"] })));
  await settle();
  assert.strictEqual(els.ferr.innerHTML, "<li>Preset changed</li>");
  assert.strictEqual(loads, 1, "a conflict reloads the state");

  // A reply that is not the expected JSON is reported and does not lock the page.
  context.importFilter("x");
  held(res(false, 500, "<html>oops</html>"));
  await settle();
  assert(/^Import failed/.test(els.msg.textContent), els.msg.textContent);
  sent.length = 0;
  context.send("out", 0, { mute: true });
  await settle();
  assert.strictEqual(sent.length, 1, "edits resume after an unreadable reply");
  sent.length = 0;

  // The file picker hands the chosen file's text over and is cleared for the next one.
  const picker = { files: [{ text: () => Promise.resolve(file) }], value: "C:\\fakepath\\f.txt" };
  context.importFilterFile(picker);
  await settle();
  assert.deepStrictEqual(sent.map((x) => x.url), ["/matrix/filterfile?ch=out&idx=0&preset=2"]);
  assert.strictEqual(picker.value, "");
  held(res(true, 200, JSON.stringify(sample())));
  await settle();
  sent.length = 0;

  // The errors belong to the Channel they were reported for.
  context.importFilter("x");
  held(res(false, 400, JSON.stringify({ errors: ["line 1: bad"] })));
  await settle();
  context.closeF();
  context.openF("bus", 0);
  assert.strictEqual(els.ferr.innerHTML, "", "another Channel starts without the old errors");
  sent.length = 0;

  // Blocked during a Preset test, like every other edit.
  context.ab = { pre: [0, 1] };
  context.importFilter(file);
  assert.deepStrictEqual(sent, [], "no filter file import during a Preset test");
  context.ab = null;
  context.closeF();
}

// ---- GET /preset says which slots have a Preset file; load() keeps it for the Preset test.
async function presetUsedTests() {
  const res = (text) => ({ ok: true, status: 200, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });
  context.fetch = (url) => {
    if (url == "/preset") return Promise.resolve(res(JSON.stringify({ pre: 1, used: [true, true, false, true] })));
    if (url == "/matrix") return Promise.resolve(res(JSON.stringify(sample())));
    return Promise.resolve(res(JSON.stringify({ vol: -20 })));
  };
  await context.load();
  for (let i = 0; i < 10; i++) await flush();
  assert.deepStrictEqual(Array.from(context.presetUsed), [true, true, false, true],
    "load() stores which Preset slots have a file");
}

// ---- Preset names: the A-D buttons keep their letters, the active Preset's name sits in a
// field next to the row and is committed like a Channel name, as a normal edit.
async function presetNameTests() {
  const sent = [];
  const state = sample();
  state.preset = 1;
  state.presetname = "Movie night";
  const res = (text) => ({ ok: true, status: 200, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });
  context.fetch = (url, options) => {
    if (options && options.method == "POST") {
      const body = JSON.parse(options.body);
      sent.push({ url, body });
      state.presetname = body.name;
      return Promise.resolve(res(JSON.stringify(state)));
    }
    if (url == "/preset") return Promise.resolve(res(JSON.stringify({ pre: 1, used: [true, true, false, true], names: ["", "Movie night", "", "Music"] })));
    if (url == "/matrix") return Promise.resolve(res(JSON.stringify(state)));
    return Promise.resolve(res(JSON.stringify({ vol: -20 })));
  };
  context.document.activeElement = null;
  await context.load();
  for (let i = 0; i < 10; i++) await flush();
  assert.deepStrictEqual(buttons("presets").map((b) => b.text), ["A", "B", "C", "D"], "the buttons show letters only");
  assert.deepStrictEqual(buttons("presets").filter((b) => b.on).map((b) => b.text), ["B"]);
  const field = () => rendered().find((a) => a.id == "presetname");
  assert.strictEqual(field().value, "Movie night", "the active Preset's name sits next to the row");
  assert.strictEqual(field().maxlength, "16");
  assert.deepStrictEqual(Array.from(context.presetNames), ["", "Movie night", "", "Music"],
    "load() stores the names of all slots for the Evaluation");

  // Commit (change: Enter or leaving the field) sends one edit against the active Preset.
  handler(field().onchange).call({ value: "Kino" });
  for (let i = 0; i < 10; i++) await flush();
  assert.deepStrictEqual(sent, [{ url: "/matrix", body: { ch: "preset", preset: 1, name: "Kino" } }],
    "a rename is a normal edit of the active Preset, not a Preset switch");
  assert.strictEqual(field().value, "Kino", "the field shows the name the firmware reports");
  assert.strictEqual(context.presetNames[1], "Kino", "the Evaluation gets the new name");

  // A reply landing while the field is being typed in does not overwrite it.
  context.document.activeElement = { id: "presetname", tagName: "INPUT", closest: () => null };
  state.presetname = "Other";
  context.st = state;
  context.draw();
  assert.strictEqual(field().value, "Kino", "no rebuild under the typing user");
  context.document.activeElement = null;
  context.draw();
  assert.strictEqual(field().value, "Other");

  // An unnamed Preset shows an empty field; a quote in a name stays inside the value.
  state.presetname = "";
  context.draw();
  assert.strictEqual(field().value, "");
  state.presetname = 'Say "hi"';
  context.draw();
  assert(/value="Say &quot;hi&quot;"/.test(element("pname").innerHTML), element("pname").innerHTML);
}

// ---- Preset test ("A/B test"): setup, blind Rounds, Votes, lock, switch back.
// The buttons the page rendered into a holder, clicked as a browser would.
function buttons(id) {
  return [...element(id).innerHTML.matchAll(/<button\b([^>]*)>(.*?)<\/button>/g)]
    .map((m) => ({ text: m[2], disabled: /\bdisabled\b/.test(m[1]), on: /class='[^']*\bon\b/.test(m[1]),
      click: handler(attrs(m[1]).onclick) }));
}
function click(id, text) {
  const b = buttons(id).find((x) => x.text == text);
  assert(b && !b.disabled, "button " + text + " in #" + id + " is clickable");
  b.click({});
}
async function presetTestTests() {
  // Setup: Preset C has no file, so it cannot be ticked; Start needs 2-4 ticks.
  context.presetUsed = [true, true, false, true];
  context.activePreset = 1;
  context.abOpen();
  assert.strictEqual(element("abt").style.display, "block", "the setup dialog covers the page");
  assert.deepStrictEqual(buttons("tpre").map((b) => [b.text, b.disabled]),
    [["A", false], ["B", false], ["C", true], ["D", false]], "an empty slot cannot be ticked");
  assert(element("tstart").disabled, "Start is disabled with no tick");
  click("tpre", "A");
  assert(element("tstart").disabled, "Start is disabled with 1 tick");
  click("tpre", "B");
  assert(!element("tstart").disabled, "Start is enabled with 2 ticks");
  click("tpre", "B");
  assert(element("tstart").disabled, "a second click unticks");
  click("tpre", "B");
  click("tpre", "D");
  assert(!element("tstart").disabled, "Start is enabled with 3 ticks");

  // The DSP: POST /preset switches (a slot listed in fail is refused), GET /matrix reports it.
  const sent = [], ended = [];
  let state = sample(), fail = -1, held = null;
  state.preset = 1;
  const res = (ok, status, text) => ({ ok, status, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });
  context.fetch = (url, options) => {
    if (options && options.method == "POST") {
      const body = JSON.parse(options.body);
      sent.push({ url, body });
      if (url != "/preset") return Promise.resolve(res(true, 200, JSON.stringify(state)));
      if (body.pre == fail) return Promise.resolve(res(false, 409, "preset switch in progress"));
      const done = () => { state.preset = body.pre; return res(true, 200, ""); };
      if (held === true) return new Promise((r) => { held = () => r(done()); });
      return Promise.resolve(done());
    }
    if (url == "/idle") return Promise.resolve(res(true, 200, "1"));
    if (url == "/matrix") return Promise.resolve(res(true, 200, JSON.stringify(state)));
    if (url == "/mvol") return Promise.resolve(res(true, 200, JSON.stringify({ vol: -30 })));
    return Promise.resolve(res(true, 200, JSON.stringify({ pre: state.preset, used: [true, true, false, true] })));
  };
  context.setTimeout = setTimeout;
  context.clearTimeout = clearTimeout;
  context.abResult = (pre, votes) => ended.push({ pre: Array.from(pre), votes: Array.from(votes), at: sent.length });
  const settle = async () => { for (let i = 0; i < 20; i++) await flush(); };
  const switches = () => sent.filter((x) => x.url == "/preset").map((x) => x.body.pre);
  const dips = () => sent.filter((x) => x.url == "/preset").map((x) => x.body.dip === true);
  // Clicks every label of the current Round and returns the Preset slot behind each.
  const reveal = async () => {
    const behind = [];
    for (const b of buttons("tlabels")) {
      sent.length = 0;
      click("tlabels", b.text);
      await settle();
      assert.deepStrictEqual(dips(), [true], "a label switch asks for the dip, even to the Preset playing");
      behind.push(switches()[0]);
    }
    return behind;
  };
  const vote = async (slot, behind) => {  // listen to the label that hides slot, then vote
    click("tlabels", String(behind.indexOf(slot) + 1));
    await settle();
    assert(buttons("tlabels")[behind.indexOf(slot)].on, "the current label is marked");
    assert(!element("tvote").disabled, "a Vote can be cast for the current label");
    context.abVote();
    await settle();
  };

  element("trounds").value = "3";
  context.abStart();
  await settle();
  assert.strictEqual(element("trun").style.display, "", "the Rounds are shown");
  assert.strictEqual(element("tround").textContent, "Round 1/3");
  assert.deepStrictEqual(buttons("tlabels").map((b) => b.text), ["1", "2", "3"],
    "the ticked Presets appear only as anonymous labels");
  assert(element("tvote").disabled, "no Vote before a label has been listened to");

  // Edits are blocked; the Master volume still works.
  sent.length = 0;
  context.send("out", 0, { mute: true });
  context.sendVol("-31");
  await settle();
  assert.deepStrictEqual(sent.map((x) => x.url), ["/mvol"], "no edit during the test, only the volume");

  // Round 1: every label plays one of the ticked Presets, each exactly once.
  let behind = await reveal();
  assert.deepStrictEqual([...behind].sort(), [0, 1, 3], "the labels are a permutation of the ticked Presets");
  assert(buttons("presets").every((b) => !b.on), "the hidden Preset row does not reveal the playing Preset");
  await vote(3, behind);
  assert.strictEqual(element("tround").textContent, "Round 2/3");
  assert(element("tvote").disabled, "a new Round starts with no current label");

  // Round 2: a refused switch shows its message, the test goes on. Label 1 is refused: the Preset
  // behind it is not the one playing (reveal() ended on label 3).
  behind = await reveal();
  fail = behind[0];
  sent.length = 0;
  click("tlabels", "1");
  await settle();
  assert.strictEqual(element("tmsg").textContent, "preset switch in progress", "the failure is shown in the test");
  assert(element("tvote").disabled, "no Vote for a label that did not play");
  fail = -1;
  await vote(0, behind);

  // Round 3, the last: the Vote ends the test; the remembered Preset B is switched back last.
  behind = await reveal();
  sent.length = 0;
  await vote(3, behind);
  assert.deepStrictEqual(switches(), [3, 1], "the original Preset is switched back after the last Vote");
  assert.deepStrictEqual(dips(), [true, false], "the switch back needs no dip");
  assert.strictEqual(context.activePreset, 1);
  assert.strictEqual(element("abt").style.display, "none", "the overlay is gone after the test");
  assert.deepStrictEqual(buttons("presets").filter((b) => b.on).map((b) => b.text), ["B"],
    "after the test the Preset row marks the active Preset again");
  assert.deepStrictEqual(ended, [{ pre: [0, 1, 3], votes: [2, 0, 2], at: sent.length }],
    "the Votes (indices into the ticked Presets) go to the Evaluation after the switch back");
  sent.length = 0;
  context.send("out", 0, { mute: true });
  await settle();
  assert.deepStrictEqual(sent.map((x) => x.url), ["/matrix"], "edits work again after the test");

  // Abort during a switch: the switch back waits for it and is still sent last.
  ended.length = 0;
  context.abOpen();
  click("tpre", "A");
  click("tpre", "D");
  context.abStart();
  await settle();
  behind = await reveal();
  await vote(0, behind);
  sent.length = 0;
  held = true;
  click("tlabels", "1");
  context.abEnd();
  await settle();
  held();
  held = null;
  await settle();
  assert.strictEqual(switches().length, 2);
  assert.strictEqual(switches()[1], 1, "the original Preset is switched back last after an abort");
  assert.strictEqual(context.activePreset, 1);
  assert.deepStrictEqual(ended.map((e) => [e.pre, e.votes]), [[[0, 3], [0]]], "an abort hands over the Votes so far");

  // Next: steps through the labels in order, each step a normal label pick with the dip. 2 Presets:
  // it toggles; a new Round starts at label 1; disabled while its switch runs.
  ended.length = 0;
  const lit = () => buttons("tlabels").map((b) => b.on).indexOf(true) + 1;
  const next = async () => {
    assert(!element("tnext").disabled, "Next is clickable");
    sent.length = 0;
    context.abNext();
    await settle();
    assert.deepStrictEqual(dips(), [true], "Next switches with the dip");
    return switches()[0];
  };
  context.abOpen();
  click("tpre", "A");
  click("tpre", "D");
  context.abStart();
  await settle();
  assert(/<button id="tnext"[^>]*>Next<\/button>/.test(header), "a Next button below the labels");
  behind = await reveal();
  const tog = [];
  for (let i = 0; i < 3; i++) { tog.push(await next()); tog.push(lit()); }
  assert.deepStrictEqual(tog, [behind[0], 1, behind[1], 2, behind[0], 1], "2 Presets: Next toggles 1, 2, 1");
  context.abVote();
  await settle();
  assert.deepStrictEqual(ended, [], "the test goes on");
  behind = await reveal();  // labels reshuffled; reveal() ends on label 2
  assert.strictEqual(lit(), 2);
  await next();
  assert.strictEqual(lit(), 1, "Next goes on from the lit label");
  context.abVote();
  await settle();
  sent.length = 0;
  held = true;
  context.abNext();
  await settle();
  assert.deepStrictEqual(switches().length, 1, "the first Next of a Round plays a label");
  assert(element("tnext").disabled, "Next is disabled while its switch runs");
  context.abNext();
  await settle();
  assert.strictEqual(switches().length, 1, "a Next during a switch sends nothing");
  held();
  held = null;
  await settle();
  assert.strictEqual(lit(), 1, "the first Next of a Round plays label 1");
  assert(!element("tnext").disabled, "Next is enabled again once the label has loaded");
  const slot = switches()[0];
  context.abVote();
  await settle();
  assert.strictEqual([0, 3][context.ab.votes.at(-1)], slot,
    "a Vote after Next counts for the Preset behind the lit label");
  context.abEnd();
  await settle();

  // 4 Presets: Next cycles 1 -> 2 -> 3 -> 4 -> 1 and goes on from a label clicked directly.
  context.presetUsed = [true, true, true, true];
  context.abOpen();
  ["A", "B", "C", "D"].forEach((x) => click("tpre", x));
  context.abStart();
  await settle();
  const cyc = [];
  for (let i = 0; i < 5; i++) { await next(); cyc.push(lit()); }
  assert.deepStrictEqual(cyc, [1, 2, 3, 4, 1], "4 Presets: Next cycles through the labels");
  click("tlabels", "3");
  await settle();
  await next();
  assert.strictEqual(lit(), 4, "after label 3, Next plays label 4");
  context.abEnd();
  await settle();
  context.presetUsed = [true, true, false, true];

  // Every shuffle is a permutation, and every label gets every Preset over many Rounds.
  const seen = [new Set(), new Set(), new Set()];
  for (let i = 0; i < 200; i++) {
    const s = Array.from(context.shuffle([0, 1, 2]));
    assert.deepStrictEqual([...s].sort(), [0, 1, 2], "a shuffle is a permutation");
    s.forEach((v, j) => seen[j].add(v));
  }
  assert(seen.every((x) => x.size == 3), "the labels are reshuffled");
}

// ---- Evaluation of a Preset test: the result panel, read as plain text.
function evaluationTests() {
  context.abResult = realAbResult;
  context.presetNames = [];  // unnamed Presets: letters only
  const text = () => element("tres").innerHTML.replace(/<button.*?<\/button>/g, "").replace(/<[^>]*>/g, " ").replace(/\s+/g, " ").replace(/&lt;/g, "<").trim();
  // One row per Preset: real letter, Votes, share, bar; the winner is marked.
  const rows = () => [...element("tres").innerHTML.matchAll(/<div class='row tr'>(.*?)<\/div>/g)]
    .map((m) => m[1].replace(/<[^>]*>/g, " ").replace(/\s+/g, " ").trim());
  const bars = () => [...element("tres").innerHTML.matchAll(/width:(\d+)%/g)].map((m) => +m[1]);
  const shown = () => element("abt").style.display == "block" && element("tres").style.display == "";

  // A clear winner of 2 Presets that could still be chance: 8:2 is p = 0.109 (two-sided binomial).
  context.abResult([1, 3], [1, 1, 0, 1, 1, 1, 1, 0, 1, 1], 10);
  assert(shown(), "the Evaluation is shown in the overlay");
  assert.strictEqual(element("tset").style.display, "none");
  assert.strictEqual(element("trun").style.display, "none");
  assert.deepStrictEqual(rows(), ["B 2 Votes 20%", "D 8 Votes 80% Winner"], "real letters, Votes, %, winner marked");
  assert.deepStrictEqual(bars(), [20, 80], "the bars follow the shares");
  assert(text().endsWith("Winner: D. p = 0.109: not significant, could be chance."), text());
  assert(!/Aborted/.test(text()), "a complete test is not called aborted");

  // A significant winner among 4 Presets; p carries float noise and is shown rounded.
  context.abResult([0, 1, 2, 3], [2, 2, 2, 2, 2, 2, 2, 2, 2, 2], 10);
  assert.deepStrictEqual(rows(), ["A 0 Votes 0%", "B 0 Votes 0%", "C 10 Votes 100% Winner", "D 0 Votes 0%"],
    "4 Presets get 4 rows, a Preset nobody chose included");
  assert(text().endsWith("Winner: C. p < 0.001: significant."), text());
  context.abResult([0, 1, 2], [1, 1, 1, 1, 1], 5);  // p = 3/243
  assert(text().endsWith("Winner: B. p = 0.012: significant."), text());

  // A tie for first has no winner.
  context.abResult([0, 2], [0, 1, 1, 0], 4);
  assert.deepStrictEqual(rows(), ["A 2 Votes 50%", "C 2 Votes 50%"], "nobody is marked on a tie");
  assert(text().endsWith("No winner: tie for first."), text());

  // Aborted: the partial result; below 3 Votes there is no p-value. One Vote is singular.
  context.abResult([0, 1, 3], [2, 2], 10);
  assert(text().startsWith("Aborted after 2 of 10 Rounds."), text());
  assert.deepStrictEqual(rows(), ["A 0 Votes 0%", "B 0 Votes 0%", "D 2 Votes 100% Winner"]);
  assert(text().endsWith("Winner: D. Fewer than 3 Votes: no p-value."), text());
  assert(!/p [=<]/.test(text()), "no p-value below 3 Votes");
  context.abResult([0, 1], [0], 10);
  assert.deepStrictEqual(rows(), ["A 1 Vote 100% Winner", "B 0 Votes 0%"]);

  // Run again: the setup reopens with the same ticks and Rounds.
  context.presetUsed = [true, true, false, true];
  context.abResult([1, 3], [0, 1, 1, 1], 7);
  click("tres", "Run again");
  assert.strictEqual(element("tset").style.display, "", "Run again opens the setup");
  assert.deepStrictEqual(buttons("tpre").filter((b) => b.on).map((b) => b.text), ["B", "D"], "same ticks");
  assert.strictEqual(+element("trounds").value, 7, "same Rounds");
  assert(!element("tstart").disabled, "ready to start");
  context.abClose();
  context.abOpen();
  assert.deepStrictEqual(buttons("tpre").filter((b) => b.on).map((b) => b.text), [], "the Test button starts fresh");
  assert.strictEqual(+element("trounds").value, 10);
  context.abClose();

  // Close hides the overlay; zero Votes (abort in Round 1) shows nothing.
  context.abResult([0, 1], [1, 1, 1], 3);
  click("tres", "Close");
  assert.strictEqual(element("abt").style.display, "none", "Close hides the Evaluation");
  context.abResult([0, 1], [], 10);
  assert.strictEqual(element("abt").style.display, "none", "no Votes: the overlay stays closed");

  // Named Presets: "letter · name" in the rows and the verdict; an unnamed one keeps its letter.
  context.presetNames = ["", "Movie", "", "Music <loud>"];
  context.abResult([1, 2, 3], [2, 2, 2, 0], 4);
  assert.deepStrictEqual(rows(), ["B · Movie 1 Vote 25%", "C 0 Votes 0%", "D · Music &lt;loud> 3 Votes 75% Winner"],
    "the Evaluation shows the real names next to the letters");
  assert(element("tres").innerHTML.includes("Music &lt;loud>"), "names are escaped");
  assert(/Winner: D · Music <loud>\. /.test(text()), text());
  context.presetNames = [];
}

// Evaluation statistics of a Preset test: exact multinomial test against equal liking.
function stats() {
  const close = (a, b, msg) => assert(Math.abs(a - b) < 1e-9, msg + ": " + a + " != " + b);
  close(context.exactP([8, 2]), 0.109375, "8:2 of 2 Presets equals the exact two-sided binomial test");
  close(context.exactP([5, 5]), 1, "an even split of 2 Presets is fully explained by chance");
  close(context.exactP([4, 4, 4]), 1, "even counts of 3 Presets give p = 1");
  close(context.exactP([3, 3, 3, 3]), 1, "even counts of 4 Presets give p = 1");
  // 5 Votes all for one of 3 Presets: only the 3 all-on-one outcomes (1/243 each) are as unlikely.
  close(context.exactP([5, 0, 0]), 3 / 243, "5:0:0 of 3 Presets");
  // 3 Votes on 4 Presets: all-on-one 1/64 each (4 of them); 2+1 is 3/64, 1+1+1 is 6/64, both more likely.
  close(context.exactP([0, 3, 0, 0]), 4 / 64, "0:3:0:0 of 4 Presets");

  // Votes are the indices of the chosen Presets; a Preset nobody chose still gets its row.
  assert.deepStrictEqual(JSON.parse(JSON.stringify(context.tally([2, 0, 2, 2], 3))),
    { counts: [1, 0, 3], pct: [25, 0, 75] });
  assert.deepStrictEqual(JSON.parse(JSON.stringify(context.tally([], 2))),
    { counts: [0, 0], pct: [0, 0] }, "no Votes: zero shares, not NaN");

  // verdict: winner = index of the single leader, -1 on a tie for first; sig only for a winner with p < 0.05.
  const verdict = (counts, winner, p, sig, msg) => {
    const v = context.verdict(counts);
    assert.strictEqual(v.winner, winner, msg + ": winner");
    if (p === null) assert.strictEqual(v.p, null, msg + ": no p-value");
    else close(v.p, p, msg + ": p");
    assert.strictEqual(v.sig, sig, msg + ": significance");
  };
  verdict([5, 5], -1, 1, false, "5:5 is a tie");
  verdict([2, 8], 1, 0.109375, false, "8:2 leads but could be chance");
  verdict([0, 5, 0], 1, 3 / 243, true, "5:0:0 is significant");
  verdict([0, 9, 0, 9], -1, context.exactP([0, 9, 0, 9]), false, "a tie for first has no winner, even if p < 0.05");
  assert(context.exactP([0, 9, 0, 9]) < 0.05, "the tie case above is one with p < 0.05");
  verdict([2, 0], 0, null, false, "fewer than 3 Votes: no p-value");
  verdict([0, 0], -1, null, false, "no Votes: no winner");

  const t0 = Date.now();
  const p50 = context.exactP([20, 12, 10, 8]);
  assert(Date.now() - t0 < 100, "50 Votes on 4 Presets take well under 100 ms");
  assert(p50 > 0 && p50 < 1, "50 Votes on 4 Presets give a p-value in range");
}

// A Preset name holds at most 16 UTF-8 bytes (MATRIX_NAME_LEN), not 16 characters.
async function presetNameBytes() {
  const bytes = (s) => Buffer.byteLength(s, "utf8");
  assert.strictEqual(context.fitName("Movie night"), "Movie night");
  assert.strictEqual(context.fitName("0123456789abcdefXYZ"), "0123456789abcdef");
  assert.strictEqual(context.fitName("\u00e4".repeat(9)), "\u00e4".repeat(8), "2-byte characters: 8 fit");
  assert.strictEqual(context.fitName("abc" + "\u{1F3B5}".repeat(4)), "abc" + "\u{1F3B5}".repeat(3),
                     "a 4-byte character is not split");
  context.activePreset = 1;
  context.switching = false;
  context.ab = null;
  context.draw = () => {};
  context.fetch = (url, options) => {
    request = { url, options };
    return Promise.resolve({ ok: true, status: 200, text: () => Promise.resolve("{}") });
  };
  await context.sendPresetName("\u00f6".repeat(12));
  const name = JSON.parse(request.options.body).name;
  assert.strictEqual(request.url, "/matrix");
  assert(bytes(name) <= 16, "the posted name fits 16 bytes: " + bytes(name));
  assert.strictEqual(name, "\u00f6".repeat(8));
  const header = fs.readFileSync("SOURCES/WEBAPP/ESP32/aurora/matrixpage.h", "utf8");
  assert(/id='presetname'[^>]*oninput='this.value=fitName\(this.value\)'/.test(header),
         "the field cuts the name to 16 bytes while it is typed");
}

// HP/LP orders are named by slope (6 dB/oct x order), without the biquad count.
function slopeNames() {
  const bw = [1, 2, 3, 4, 5, 6, 7, 8].map((o) => context.cname({ t: "hp", d: "bw", o }));
  assert.deepStrictEqual(bw, ["BW6", "BW12", "BW18", "BW24", "BW30", "BW36", "BW42", "BW48"]);
  const lr = [2, 4, 8].map((o) => context.cname({ t: "lp", d: "lr", o }));
  assert.deepStrictEqual(lr, ["LR12", "LR24", "LR48"]);
  assert.strictEqual(context.cname({ t: "peq", c: 1 }), "PEQ");

  context.st = { choices: [
    { t: "hp", d: "bw", o: 2, c: 1 },
    { t: "hp", d: "lr", o: 4, c: 2 },
    { t: "hp", d: "bw", o: 8, c: 4 },
    { t: "lp", d: "lr", o: 8, c: 4 },
  ] };
  const html = context.orderSel(0, { type: "hp", design: "lr", order: 4, avail: 2 });
  const options = [...html.matchAll(/<option([^>]*)>([^<]*)<\/option>/g)]
    .map((m) => ({ text: m[2], disabled: /disabled/.test(m[1]), selected: /selected/.test(m[1]) }));
  assert.deepStrictEqual(options, [
    { text: "BW12", disabled: false, selected: false },
    { text: "LR24", disabled: false, selected: true },
    { text: "BW48", disabled: true, selected: false },
  ], "only the HP choices, no (n) suffix, greyed out beyond the free budget");
}

stats();
slopeNames();
main().then(presetNameBytes).catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
