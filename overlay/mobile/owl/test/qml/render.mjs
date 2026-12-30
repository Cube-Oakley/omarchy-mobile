// Runs OWL widgets with fake data for render.qml, which draws them through the real renderer
// (OwlView). Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors).
import * as Owl from "../../owl.mjs";
import * as Fake from "../fake.mjs";

// Tokyo Night, as omalauncher names its colors.
export var THEME = {
  accent: "#7aa2f7", foreground: "#a9b1d6", background: "#1a1b26", muted: "#565f89", surface: "#24283b", border: "#414868",
  red: "#f7768e", green: "#9ece6a", yellow: "#e0af68", blue: "#7aa2f7", magenta: "#bb9af7", cyan: "#7dcfff", orange: "#ff9e64",
  white: "#ffffff", black: "#000000", color0: "#15161e", color8: "#414868", color15: "#c0caf5",
};

export var INTERNAL = /TypeError|ReferenceError|is not a function|Cannot read|undefined|internal error/;

export function configure() {
  Owl.configure({ language: "en" });
}

// A widget from its text, with a host that records what it asks for.
export function load(text, name) {
  var r = Owl.compile(text, name);
  if (!r.ok) return { ok: false, error: r.errors[0].formatted };
  var w = { ok: true, program: r.program, errors: [], actions: [], changes: 0 };
  w.inst = Owl.createInstance(r.program, {
    color: function (n) { return THEME[n] || null; },
    action: function (n, args, cb) {
      w.actions.push(n);
      if (!cb) return;
      if (n === "run") cb({ out: "ok\n", err: "", code: 0 });
      else if (n === "post") cb({ code: 200, out: "{}", err: "" });
      else cb(null);
    },
    error: function (m) { w.errors.push(m); },
    now: function () { return Fake.NOW; },
    load: function () { return null; },
    save: function () {},
    changed: function () { w.changes++; },
  });
  return w;
}

// Every source gets its fake value, as the Node tests give them.
export function feed(w, cols, rows, tileWidth, tileHeight) {
  var inst = w.inst;
  inst.setEnv("cols", cols);
  inst.setEnv("rows", rows);
  inst.setEnv("tileWidth", tileWidth);
  inst.setEnv("tileHeight", tileHeight);
  inst.setEnv("screenWidth", 412);
  inst.setEnv("screenHeight", 860);
  inst.setEnv("time", 2.5);
  inst.start();
  inst.sources().forEach(function (s) {
    if (s.internal) return;
    if (s.status) inst.setSourceResult(s.name, { out: Fake.fakeFor(s), err: "", code: s.kind === "http" ? 200 : 0 });
    else inst.setSource(s.name, Fake.fakeFor(s));
  });
  inst.tick(Fake.NOW);
  inst.tick(Fake.NOW + 1);
}

// Every handler in a tree, to press once.
export function handlers(tree) {
  var out = [];
  (function walk(n) {
    Object.keys(n.handlers || {}).forEach(function (k) {
      out.push({ id: n.handlers[k], args: n.type === "Input" ? ["hi"] : n.type === "Slider" ? [42] : [10, 10, 10, 10] });
    });
    (n.children || []).forEach(walk);
  })(tree);
  return out;
}

export function internalErrors(w) {
  return w.errors.filter(function (m) { return INTERNAL.test(m); });
}
