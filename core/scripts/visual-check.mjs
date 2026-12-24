// Visual web tests for the sandbox pages (docs/*-sandbox.html), run in headless Chrome.
//
// Each case opens a page, sets its inputs, plays the real WASM core by pressing the page's own
// "Step one tick" button, checks the telemetry the page reports, and saves screenshots to
// build/visual/. Console errors fail the run.
//
// Usage: node core/scripts/visual-check.mjs [filter]
//   CHROME=/path/to/chrome overrides the browser. Needs Node 22+ (built-in WebSocket).
import { spawn } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const docs = resolve(here, "../../docs");
const outDir = resolve(here, "../../build/visual");
const filter = process.argv[2] || "";

const chromePath = process.env.CHROME || [
  "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
  "/Applications/Chromium.app/Contents/MacOS/Chromium",
  "/usr/bin/google-chrome", "/usr/bin/chromium", "/usr/bin/chromium-browser",
].find((p) => existsSync(p));
if (!chromePath) throw new Error("Chrome not found; set CHROME=/path/to/chrome");

// ---------- Minimal CDP client ----------
async function launch() {
  const profile = mkdtempSync(join(tmpdir(), "onward-visual-"));
  const proc = spawn(chromePath, [
    "--headless=new", "--remote-debugging-port=0", `--user-data-dir=${profile}`,
    "--allow-file-access-from-files", "--no-first-run", "--no-default-browser-check", "about:blank",
  ], { stdio: "ignore" });
  const portFile = join(profile, "DevToolsActivePort");
  for (let i = 0; i < 100 && !existsSync(portFile); i++) await sleep(100);
  const port = readFileSync(portFile, "utf8").split("\n")[0];
  let target;
  for (let i = 0; i < 50 && !target; i++) {
    try { target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find((t) => t.type === "page"); } catch { /* retry */ }
    if (!target) await sleep(100);
  }
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r) => ws.addEventListener("open", r));
  let id = 0;
  const pending = new Map();
  const errors = [];
  ws.addEventListener("message", (ev) => {
    const m = JSON.parse(ev.data);
    if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); }
    if (m.method === "Runtime.exceptionThrown") errors.push(m.params.exceptionDetails.text + " " + (m.params.exceptionDetails.exception?.description || ""));
    if (m.method === "Runtime.consoleAPICalled" && m.params.type === "error") errors.push(m.params.args.map((a) => a.value ?? a.description).join(" "));
    if (m.method === "Log.entryAdded" && m.params.entry.level === "error") errors.push(m.params.entry.text);
  });
  const send = (method, params = {}) => new Promise((r) => { const i = ++id; pending.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
  await send("Runtime.enable");
  await send("Page.enable");
  await send("Log.enable");
  await send("Emulation.setDeviceMetricsOverride", { width: 1280, height: 1000, deviceScaleFactor: 1, mobile: false });
  return {
    errors, send,
    async eval(expr) {
      const r = await send("Runtime.evaluate", { expression: expr, returnByValue: true, awaitPromise: true });
      if (r.result?.exceptionDetails) throw new Error(r.result.exceptionDetails.exception?.description || r.result.exceptionDetails.text);
      return r.result?.result?.value;
    },
    async open(page, theme) {
      await send("Page.navigate", { url: pathToFileURL(join(docs, page)).href });
      for (let i = 0; i < 100; i++) {
        await sleep(100);
        if (await this.eval(`!!document.getElementById('sandbox-widget') && !document.getElementById('sandbox-widget').hidden && document.getElementById('sandbox-output').children.length > 0`)) break;
      }
      if (theme) await this.eval(`document.documentElement.setAttribute('data-theme', '${theme}'); 1`);
      await this.eval(`document.getElementById('sandbox-canvas').scrollIntoView({block: 'center'}); 1`);
    },
    async screenshot(name) {
      await this.eval(`document.getElementById('sandbox-canvas').scrollIntoView({block: 'center'}); 1`);
      await sleep(150);  // Let a frame render after the last step and the scroll.
      const r = await send("Page.captureScreenshot", { format: "png" });
      writeFileSync(join(outDir, `${name}.png`), Buffer.from(r.result.data, "base64"));
    },
    close() { ws.close(); proc.kill(); setTimeout(() => rmSync(profile, { recursive: true, force: true }), 500); },
  };
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// ---------- Page helpers (evaluated in the page) ----------
const set = (fields) => `(function(){ var f = ${JSON.stringify(fields)};
  Object.keys(f).forEach(function (id) { var e = document.getElementById(id);
    if (e.type === 'checkbox') e.checked = !!f[id]; else e.value = f[id];
    e.dispatchEvent(new Event('change')); }); return 1; })()`;
const click = (id) => `document.getElementById('${id}').click(); 1`;
const READ = `function () { var o = {}, dl = document.getElementById('sandbox-output');
  var dts = dl.querySelectorAll('dt'), dds = dl.querySelectorAll('dd');
  for (var i = 0; i < dts.length; i++) o[dts[i].textContent] = dds[i].textContent; return o; }`;
const telemetry = `(${READ})()`;
// Steps the core one tick at a time (the page re-renders its telemetry on every step) until
// `until`, a JS expression over the telemetry object `t`, holds. Returns the ticks stepped.
const stepUntil = (maxTicks, until) => `(function () { var read = ${READ}, btn = document.getElementById('sandbox-step');
  for (var i = 0; i < ${maxTicks}; i++) { btn.click(); ${until ? `var t = read(); if (${until}) return i + 1;` : ""} }
  return ${maxTicks}; })()`;
// Paints impassable cells by dispatching mouse events on the canvas, as a user would.
const paintCells = (cells) => `(function(){ var c = document.getElementById('sandbox-canvas'), r = c.getBoundingClientRect();
  var btn = document.getElementById('sandbox-paint'); if (btn.getAttribute('aria-pressed') !== 'true') btn.click();
  ${JSON.stringify(cells)}.forEach(function (p) {
    var x = r.left + (p[0] + 0.5) / 48 * r.width, y = r.top + (p[1] + 0.5) / 32 * r.height;
    c.dispatchEvent(new MouseEvent('mousedown', { clientX: x, clientY: y, button: 0, bubbles: true }));
    window.dispatchEvent(new MouseEvent('mouseup', { clientX: x, clientY: y, button: 0, bubbles: true }));
  });
  btn.click(); return 1; })()`;

const num = (s) => parseFloat(String(s).replace(/[^0-9.\-]/g, ""));
const firstNum = (s) => parseFloat(String(s).match(/-?[0-9.]+/)?.[0]);

// ---------- Cases ----------
const cases = [
  {
    name: "fight-mirror", page: "fight-sandbox.html",
    async run(b) {
      await b.eval(stepUntil(160));
      await b.screenshot("fight-mirror-contact");
      await b.eval(stepUntil(1200, "t['Blue alive / HP'].startsWith('0 ') || t['Red alive / HP'].startsWith('0 ')"));
      const t = await b.eval(telemetry);
      await b.screenshot("fight-mirror-end");
      return [
        ["the mirror fight resolves", /^0 /.test(t["Blue alive / HP"]) || /^0 /.test(t["Red alive / HP"]), `Blue ${t["Blue alive / HP"]}, Red ${t["Red alive / HP"]}`],
        ["both sides dealt damage", !/^0 /.test(t["Damage dealt (blue / red)"]) && !/ 0$/.test(t["Damage dealt (blue / red)"]), t["Damage dealt (blue / red)"]],
      ];
    },
  },
  {
    name: "movement-corner", page: "movement-sandbox.html",
    async run(b) {
      await b.eval(set({ "move-preset": "corner", "move-count": 30 }));
      await b.eval(set({ "move-show-waypoints": true }));
      await b.eval(click("move-send"));
      await b.eval(stepUntil(220));
      await b.screenshot("movement-corner-turning");
      const ticks = 220 + await b.eval(stepUntil(1200, "t['Moving'] === '0'"));
      const t = await b.eval(telemetry);
      await b.screenshot("movement-corner-settled");
      return [
        ["all 30 units arrived", t["Units arrived"] === "30 of 30", t["Units arrived"]],
        ["no unit stuck", t["Stuck (moving, under 0.1 units in the last 2 s)"] === "0", t["Stuck (moving, under 0.1 units in the last 2 s)"]],
        ["settled within 30 s", num(t["Order to all settled"]) < 30, t["Order to all settled"]],
        ["took fewer than 1420 ticks", ticks < 1420, `${ticks} ticks`],
      ];
    },
  },
  {
    // An island painted just below the goal (the case from the N4 review): the group should walk
    // around both sides and fill in near the goal, not queue against the island's near side.
    name: "movement-corner-island", page: "movement-sandbox.html",
    async run(b) {
      await b.eval(set({ "move-preset": "corner", "move-count": 30 }));
      const island = [];
      for (let x = 35; x <= 38; x++) for (let y = 7; y <= 8; y++) island.push([x, y]);
      await b.eval(paintCells(island));
      await b.eval(click("move-send"));
      await b.eval(stepUntil(1600, "t['Moving'] === '0'"));
      const t = await b.eval(telemetry);
      await b.screenshot("movement-corner-island");
      const spread = firstNum(t["Spread (walking distance from goal to farthest arrived unit)"]);
      return [
        ["all 30 arrived", t["Units arrived"] === "30 of 30", t["Units arrived"]],
        ["clump stays near the goal (spread under 12 cells; was 19 with the old N4)", spread < 12, `${spread} cells`],
      ];
    },
  },
  {
    name: "movement-chokepoint-1", page: "movement-sandbox.html",
    async run(b) {
      await b.eval(set({ "move-preset": "choke1", "move-count": 20, "move-show-field": true }));
      await b.eval(click("move-send"));
      await b.eval(stepUntil(160));
      await b.screenshot("movement-chokepoint-1-queue");
      await b.eval(stepUntil(2400, "t['Moving'] === '0'"));
      const t = await b.eval(telemetry);
      await b.screenshot("movement-chokepoint-1-settled");
      return [
        ["all 20 through the 1-cell gap", t["Units arrived"] === "20 of 20", t["Units arrived"]],
        ["settled within 30 s", num(t["Order to all settled"]) < 30, t["Order to all settled"]],
      ];
    },
  },
  {
    name: "movement-chokepoint-3", page: "movement-sandbox.html",
    async run(b) {
      await b.eval(set({ "move-preset": "choke3", "move-count": 20 }));
      await b.eval(click("move-send"));
      await b.eval(stepUntil(2400, "t['Moving'] === '0'"));
      const t = await b.eval(telemetry);
      return [
        ["all 20 through the 3-cell gap", t["Units arrived"] === "20 of 20", t["Units arrived"]],
        ["faster than 20 s", num(t["Order to all settled"]) < 20, t["Order to all settled"]],
      ];
    },
  },
  {
    name: "movement-u-trap", page: "movement-sandbox.html",
    async run(b) {
      await b.eval(set({ "move-preset": "utrap", "move-count": 20, "move-show-waypoints": true }));
      await b.eval(click("move-send"));
      await b.eval(stepUntil(120));
      await b.screenshot("movement-u-trap-leaving");
      await b.eval(stepUntil(2400, "t['Moving'] === '0'"));
      const t = await b.eval(telemetry);
      return [["all 20 left the U and arrived", t["Units arrived"] === "20 of 20", t["Units arrived"]]];
    },
  },
  {
    name: "movement-lakes-dark", page: "movement-sandbox.html", theme: "dark",
    async run(b) {
      await b.eval(set({ "move-preset": "lakes", "move-count": 30, "move-show-field": true }));
      await b.eval(click("move-send"));
      await b.eval(stepUntil(200));
      await b.screenshot("movement-lakes-dark");
      await b.eval(stepUntil(2400, "t['Moving'] === '0'"));
      const t = await b.eval(telemetry);
      return [["all 30 arrived around the lakes", t["Units arrived"] === "30 of 30", t["Units arrived"]]];
    },
  },
  {
    name: "movement-painted-wall", page: "movement-sandbox.html",
    async run(b) {
      await b.eval(set({ "move-preset": "corner", "move-count": 12 }));
      await b.eval(click("move-send"));
      await b.eval(stepUntil(60));
      // Wall off the vertical leg of the corridor while the group is on its way.
      await b.eval(paintCells([34, 35, 36, 37, 38, 39, 40].map((x) => [x, 14])));
      await b.eval(stepUntil(1200, "t['Moving'] === '0'"));
      const t = await b.eval(telemetry);
      await b.screenshot("movement-painted-wall");
      return [
        ["units stop when the goal becomes unreachable", t["Moving"] === "0", `moving ${t["Moving"]}`],
        ["nobody arrived behind the wall", t["Units arrived"] === "0 of 12", t["Units arrived"]],
      ];
    },
  },
  {
    name: "gathering-river", page: "gathering-sandbox.html",
    async run(b) {
      await b.eval(set({ "gather-preset": "river", "gather-count": 8 }));
      await b.eval(stepUntil(400));
      await b.screenshot("gathering-river-loop");
      await b.eval(stepUntil(2000));
      const t = await b.eval(telemetry);
      await b.screenshot("gathering-river-120s");
      const credited = num(t["Credited biomass (at the hive)"]), deposits = num(t["Deposits"]);
      return [
        ["at least one deposit per worker in 120 s", deposits >= 8, `${deposits} deposits`],
        ["credited = deposits x carry capacity (a pickup waits for a full load)", credited === deposits * 5, `${credited} credited`],
        ["round trips measured", /over \d+ trips/.test(t["Mean round trip"]), t["Mean round trip"]],
        ["8 workers are the bottleneck: the site stays stocked", firstNum(t["Site stock"]) >= 30, `${credited} credited in 120 s, site ${t["Site stock"]}`],
      ];
    },
  },
  {
    name: "gathering-many-workers", page: "gathering-sandbox.html",
    async run(b) {
      await b.eval(set({ "gather-preset": "river", "gather-count": 30 }));
      await b.eval(stepUntil(2400));
      const t = await b.eval(telemetry);
      await b.screenshot("gathering-many-workers-120s");
      const credited = num(t["Credited biomass (at the hive)"]);
      return [
        ["30 workers drain the site: stock stays low", firstNum(t["Site stock"]) < 30, t["Site stock"]],
        ["income bounded by the site's 5 per second", credited <= 600 && credited >= 350, `${credited} credited in 120 s`],
      ];
    },
  },
  {
    // G1 + G7: a second team holding the field shares it (still producing), and workers of the
    // two teams in the field fight instead of harvesting side by side.
    name: "gathering-shared", page: "gathering-sandbox.html",
    async run(b) {
      await b.eval(set({ "gather-preset": "open", "gather-count": 8, "gather-red": true }));
      await b.eval(stepUntil(280));
      await b.screenshot("gathering-shared-fight");
      const mid = await b.eval(telemetry);
      await b.eval(stepUntil(1720));
      const t = await b.eval(telemetry);
      await b.screenshot("gathering-shared");
      const alive = t["Workers alive (Blue / Red)"].split("/").map(num);
      return [
        ["site reports shared or full, not paused", /shared|full|producing/.test(t["Site stock"]), t["Site stock"]],
        ["workers fight in the shared field", alive[0] < 8 || alive[1] < 8, `alive ${t["Workers alive (Blue / Red)"]}, fighting at 14 s: ${mid["Workers fighting"]}`],
        ["the field is still harvested", num(t["Credited biomass (at the hive)"]) > 0, t["Credited biomass (at the hive)"]],
      ];
    },
  },
  {
    // G2 regression: Red, next to the river field, waited at one patch while Blue (lower ids,
    // across the river) claimed the others, and grabbed 1-2 biomass partial loads.
    name: "gathering-river-red", page: "gathering-sandbox.html",
    async run(b) {
      await b.eval(set({ "gather-preset": "river", "gather-count": 8, "gather-red": true }));
      await b.eval(stepUntil(60));
      await b.screenshot("gathering-river-red-wait");
      await b.eval(stepUntil(1200));
      const t = await b.eval(telemetry);
      await b.screenshot("gathering-river-red");
      const red = num(t["Credited biomass (at the hive)"].split("Red")[1]);
      return [
        ["Red delivers full loads from the field next to its hive", red > 0 && red % 5 === 0, t["Credited biomass (at the hive)"]],
      ];
    },
  },
  {
    // G2: one patch versus four with the same field values; workers spread over the patches.
    // Fast regrowth (100 per 2 s) so the field is not the limit and crowding one patch shows.
    name: "gathering-patches", page: "gathering-sandbox.html",
    async run(b) {
      await b.eval(set({ "gather-preset": "river", "gather-count": 30, "gather-amount": 100, "gather-cap": 200, "gather-stock": 200, "gather-patches": 1 }));
      await b.eval(stepUntil(2400));
      const one = await b.eval(telemetry);
      await b.screenshot("gathering-patches-1");
      await b.eval(set({ "gather-patches": 4 }));
      await b.eval(stepUntil(300));
      await b.screenshot("gathering-patches-4");
      await b.eval(stepUntil(2100));
      const four = await b.eval(telemetry);
      return [
        ["four patches listed", four["Patches (stock)"].split("/").length === 4, four["Patches (stock)"]],
        ["one patch delivers", num(one["Credited biomass (at the hive)"]) > 0, `1 patch: ${one["Credited biomass (at the hive)"]}, 4 patches: ${four["Credited biomass (at the hive)"]}`],
        ["four patches deliver more (less crowding)", num(four["Credited biomass (at the hive)"]) > num(one["Credited biomass (at the hive)"]), `trip ${one["Mean round trip"]} vs ${four["Mean round trip"]}`],
      ];
    },
  },
  {
    name: "gathering-corner-route-dark", page: "gathering-sandbox.html", theme: "dark",
    async run(b) {
      await b.eval(set({ "gather-preset": "corner", "gather-count": 8 }));
      await b.eval(stepUntil(600));
      await b.screenshot("gathering-corner-route-dark");
      await b.eval(stepUntil(1800));
      const t = await b.eval(telemetry);
      return [
        ["workers deliver around the corner", num(t["Deposits"]) >= 4, `${t["Deposits"]} deposits`],
        ["longer route than the river fords (over 15 s; river is about 11 s)", firstNum(t["Mean round trip"]) > 15, t["Mean round trip"]],
      ];
    },
  },
];

// ---------- Run ----------
mkdirSync(outDir, { recursive: true });
const browser = await launch();
let failures = 0;
try {
  for (const c of cases.filter((c) => c.name.includes(filter))) {
    browser.errors.length = 0;
    await browser.open(c.page, c.theme);
    let checks;
    try {
      checks = await c.run(browser);
    } catch (e) {
      checks = [["case ran", false, e.message]];
    }
    if (browser.errors.length) checks.push(["no console errors", false, browser.errors.join(" | ")]);
    console.log(`\n${c.name} (${c.page}${c.theme ? ", " + c.theme : ""})`);
    for (const [label, ok, detail] of checks) {
      if (!ok) failures++;
      console.log(`  ${ok ? "PASS" : "FAIL"}  ${label}  [${detail}]`);
    }
  }
} finally {
  browser.close();
}
console.log(`\nScreenshots: ${outDir}`);
console.log(failures ? `${failures} check(s) failed` : "All visual checks passed");
process.exit(failures ? 1 : 0);
