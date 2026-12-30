// The host side of OWL faces and apps, in Node: OwlShared.js's helpers (the faces' order, a face's header, its color
// for the status bar, a notification's plain text) and `omarchy-mobile-app owl-sync` (app.py), which writes the
// drawer's entries for OWL apps, plus its launch checks. app.py runs under temporary HOME and XDG dirs only.
import { test, after } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import vm from "node:vm";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const owl = path.resolve(here, "..");
const appPy = path.resolve(owl, "../app.py");

// OwlShared.js is a QML JavaScript library (`.pragma library`): run as a plain script.
function shared() {
  const text = fs.readFileSync(path.join(owl, "OwlShared.js"), "utf8").replace(/^\.pragma library/m, "");
  const context = {};
  vm.createContext(context);
  vm.runInContext(text, context);
  return context;
}

test("header: a face's page, kind and name", () => {
  const S = shared();
  const h = S.header('// a face\nface "morning" {\n  meta { owl: 10; description: "the day" }\n  page: -2\n  Text { text: "hi" }\n}\n', "00-morning.owl");
  assert.equal(h.kind, "face");
  assert.equal(h.name, "Morning");
  assert.equal(h.page, -2);
  assert.equal(h.description, "the day");
  const w = S.header('widget "w" {\n  size: 3x2\n  Text { text: "x" }\n}', "10-w.owl");
  assert.equal(w.page, null);
  assert.deepEqual(Array.from(w.size), [3, 2]);
  assert.equal(S.header('app "notes" {\n Text { text: "x" } }', "notes.owl").kind, "app");
  assert.equal(S.header('panel "drawer" {\n Text { text: "x" } }', "drawer.owl").kind, "panel");
});

test("faceOrder: page 0 nearest, further left after, then by file name; right of page 1 sits left too", () => {
  const S = shared();
  const order = S.faceOrder([
    { fileName: "b.owl", page: 0 }, { fileName: "far.owl", page: -2 }, { fileName: "a.owl", page: null },
    { fileName: "right.owl", page: 3 }, { fileName: "near.owl", page: -1 },
  ]);
  assert.deepEqual(Array.from(order, (f) => f.fileName), ["a.owl", "b.owl", "right.owl", "near.owl", "far.owl"]);
});

test("byFileName: omalauncher's folder wins over the shipped one", () => {
  const S = shared();
  const out = S.byFileName([
    { fileName: "x.owl", file: "/shipped/x.owl" }, { fileName: "y.owl", file: "/shipped/y.owl" }, { fileName: "x.owl", file: "/mine/x.owl" },
  ]);
  assert.deepEqual(Array.from(out, (e) => e.file), ["/mine/x.owl", "/shipped/y.owl"]);
});

test("topColor: a color, a gradient's top, none", () => {
  const S = shared();
  assert.equal(S.topColor("#ff112233"), "#ff112233");
  assert.equal(S.topColor({ type: "linear", x0: 0, y0: 0, x1: 0, y1: 1, colors: ["#aa000000", "#ff000000"] }), "#aa000000");
  assert.equal(S.topColor({ type: "linear", x0: 0, y0: 1, x1: 0, y1: 0, colors: ["#aa000000", "#ff111111"] }), "#ff111111");
  assert.equal(S.topColor({ type: "radial", cx: 0.5, cy: 0.5, r: 1, colors: ["#ff123456"] }), "#ff123456");
  assert.equal(S.topColor(null), "");
  assert.equal(S.topColor(undefined), "");
});

test("plainText and tintSvg", () => {
  const S = shared();
  assert.equal(S.plainText("<b>lunch</b> &amp;\n  more &lt;3"), "lunch & more <3");
  assert.equal(S.plainText(null), "");
  assert.equal(S.tintSvg('<svg stroke="currentColor"><path fill="currentColor"/></svg>', "#7aa2f7"),
    '<svg stroke="#7aa2f7"><path fill="#7aa2f7"/></svg>');
});

// ---- app.py ----

const sandboxes = [];
after(() => sandboxes.forEach((root) => fs.rmSync(root, { recursive: true, force: true })));
function sandbox() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "owl-apps-"));
  sandboxes.push(root);
  const env = {
    PATH: process.env.PATH, HOME: path.join(root, "home"), XDG_CONFIG_HOME: path.join(root, "config"),
    XDG_DATA_HOME: path.join(root, "data"), XDG_STATE_HOME: path.join(root, "state"), XDG_CACHE_HOME: path.join(root, "cache"),
  };
  const shipped = path.join(env.XDG_DATA_HOME, "omarchy-mobile/owl-widgets");
  const mine = path.join(env.XDG_CONFIG_HOME, "omalauncher/widgets");
  fs.mkdirSync(shipped, { recursive: true });
  fs.mkdirSync(mine, { recursive: true });
  return { root, env, shipped, mine, apps: path.join(env.XDG_DATA_HOME, "applications"), icons: path.join(env.XDG_DATA_HOME, "omarchy-mobile/owl-icons") };
}
function run(box, args, input) {
  const r = spawnSync("python3", [appPy].concat(args), { env: box.env, input: input === undefined ? "" : input, encoding: "utf8" });
  let out = null;
  try { out = JSON.parse(r.stdout); } catch (e) { /* not JSON */ }
  return { code: r.status, out, stderr: r.stderr };
}
const SVG = '<svg viewBox="0 0 48 48" stroke="#7aa2f7"><path d="M1 1"/></svg>';
// A 1x1 PNG.
const PNG = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==";

test("owl-sync writes an entry per app, with its icon, and launches it through the OWL window", () => {
  const box = sandbox();
  const notes = path.join(box.mine, "20-notes.owl");
  const logo = path.join(box.shipped, "logo app.owl");
  fs.writeFileSync(notes, 'app "notes" { Text { text: "x" } }');
  fs.writeFileSync(logo, 'app "logo" { Text { text: "x" } }');
  const r = run(box, ["owl-sync"], JSON.stringify({ apps: [{ file: notes, name: "Notes", icon: SVG }, { file: logo, name: "Logo", iconImage: PNG }] }));
  assert.equal(r.code, 0, r.stderr);
  assert.deepEqual(r.out.apps, ["owl-20-notes", "owl-logo-app"]);
  const entry = fs.readFileSync(path.join(box.apps, "owl-20-notes.desktop"), "utf8");
  assert.match(entry, /^Name=Notes$/m);
  assert.match(entry, new RegExp("^Exec=\"" + box.env.HOME + "/.local/bin/omarchy-mobile-app\" launch owl \"" + notes + "\"$", "m"));
  assert.match(entry, /^X-Omarchy-Mobile-Owl=/m);
  const icon = /^Icon=(.*)$/m.exec(entry)[1];
  assert.equal(path.dirname(icon), box.icons);
  assert.equal(fs.readFileSync(icon, "utf8"), SVG);
  // A file name with a space is quoted; an image icon is a PNG.
  const second = fs.readFileSync(path.join(box.apps, "owl-logo-app.desktop"), "utf8");
  assert.match(second, /launch owl ".*\/logo app\.owl"$/m);
  const png = /^Icon=(.*)$/m.exec(second)[1];
  assert.match(png, /\.png$/);
  assert.equal(fs.readFileSync(png).subarray(1, 4).toString(), "PNG");
});

test("owl-sync leaves what didn't change, renames an icon that did, and removes what's gone", () => {
  const box = sandbox();
  const a = path.join(box.mine, "a.owl");
  const b = path.join(box.mine, "b.owl");
  fs.writeFileSync(a, 'app "a" { Text { text: "x" } }');
  fs.writeFileSync(b, 'app "b" { Text { text: "x" } }');
  run(box, ["owl-sync"], JSON.stringify({ apps: [{ file: a, name: "A", icon: SVG }, { file: b, name: "B" }] }));
  const entry = path.join(box.apps, "owl-a.desktop");
  const before = fs.statSync(entry).mtimeMs;
  const oldIcon = /^Icon=(.*)$/m.exec(fs.readFileSync(entry, "utf8"))[1];
  // Someone else's entry that happens to start with owl- stays.
  fs.writeFileSync(path.join(box.apps, "owl-other.desktop"), "[Desktop Entry]\nName=Other\nExec=true\n");
  spawnSync("sleep", ["0.05"]);
  run(box, ["owl-sync"], JSON.stringify({ apps: [{ file: a, name: "A", icon: SVG }, { file: b, name: "B" }] }));
  assert.equal(fs.statSync(entry).mtimeMs, before, "unchanged entries aren't written again");
  // A new accent: a new icon file; b is gone.
  const tinted = SVG.replace("#7aa2f7", "#ff9e64");
  run(box, ["owl-sync"], JSON.stringify({ apps: [{ file: a, name: "A", icon: tinted }] }));
  const newIcon = /^Icon=(.*)$/m.exec(fs.readFileSync(entry, "utf8"))[1];
  assert.notEqual(newIcon, oldIcon);
  assert.ok(!fs.existsSync(oldIcon), "the old icon is removed");
  assert.equal(fs.readFileSync(newIcon, "utf8"), tinted);
  assert.ok(!fs.existsSync(path.join(box.apps, "owl-b.desktop")), "an app whose file is gone leaves the drawer");
  assert.ok(fs.existsSync(path.join(box.apps, "owl-other.desktop")), "entries that aren't ours stay");
});

test("owl-sync takes only files in the OWL folders, and gives names that collide their own entries", () => {
  const box = sandbox();
  const outside = path.join(box.root, "elsewhere.owl");
  fs.writeFileSync(outside, 'app "x" { Text { text: "x" } }');
  const one = path.join(box.mine, "My App.owl");
  const two = path.join(box.shipped, "my-app.owl");
  fs.writeFileSync(one, 'app "one" { Text { text: "x" } }');
  fs.writeFileSync(two, 'app "two" { Text { text: "x" } }');
  const r = run(box, ["owl-sync"], JSON.stringify({ apps: [{ file: outside, name: "X" }, { file: "/etc/passwd", name: "P" }, { file: one, name: "One" }, { file: two, name: "Two" }] }));
  assert.deepEqual(r.out.apps, ["owl-my-app", "owl-my-app-2"]);
  assert.ok(!fs.existsSync(path.join(box.apps, "owl-elsewhere.desktop")));
});

test("launch owl checks the file before starting anything", () => {
  const box = sandbox();
  fs.mkdirSync(path.join(box.env.XDG_DATA_HOME, "omarchy-mobile/apps/owl"), { recursive: true });
  fs.copyFileSync(path.resolve(owl, "../apps/owl/manifest.json"), path.join(box.env.XDG_DATA_HOME, "omarchy-mobile/apps/owl/manifest.json"));
  const outside = path.join(box.root, "elsewhere.owl");
  fs.writeFileSync(outside, 'app "x" { Text { text: "x" } }');
  let r = run(box, ["launch", "owl", outside]);
  assert.equal(r.code, 1);
  assert.match(r.out.error, /only from its folders/);
  r = run(box, ["launch", "owl", "/etc/passwd"]);
  assert.equal(r.code, 1);
  assert.match(r.out.error, /Invalid OWL file/);
  r = run(box, ["launch", "owl", path.join(box.mine, "missing.owl")]);
  assert.equal(r.code, 1);
});
