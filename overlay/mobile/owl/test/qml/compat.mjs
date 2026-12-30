// Checks for owl.mjs inside Qt 6's QML engine; see compat.qml.
// Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors).
import * as Owl from "../../owl.mjs";

var THEME = { accent: "#7aa2f7", foreground: "#c0caf5", background: "#1a1b26", muted: "#565f89", surface: "#24283b", border: "#414868", red: "#f7768e" };

// [declarations, expression, expected Kotlin toString]
var CASES = [
  ["", "1 + 2 * 3", "7"],
  ["", "-3 % 2", "1"],
  ["state x = null", "x * 2 + 1", "null"],
  ["state x = \"4\"", "x + 1", "41"],
  ["", "1000000000000000000000", "1e+21"],
  ["", "0.0000001", "1e-7"],
  ["", "[1, 2, 3].filter(x => x > 1).sortBy(x => -x)", "[3, 2]"],
  ["", "[{n: \"a\", k: 1}, {n: \"b\", k: 0}, {n: \"c\", k: 1}, {n: \"d\", k: 0}, {n: \"e\", k: 1}, {n: \"f\", k: 0}, {n: \"g\", k: 1}, {n: \"h\", k: 0}, {n: \"i\", k: 1}, {n: \"j\", k: 0}, {n: \"k\", k: 1}, {n: \"l\", k: 0}].sortBy(x => x.k).map(x => x.n)", "[b, d, f, h, j, l, a, c, e, g, i, k]"],
  ["", "fixed(2.675, 2)", "2.68"],
  ["", "fmtBytes(1536)", "1.5K"],
  ["", "match(\"x=10 y=20\", \"x=(\\\\d+) y=(\\\\d+)\")", "[10, 20]"],
  ["", "matchAll(\"a1b22c333\", \"\\\\d+\")", "[1, 22, 333]"],
  ["meta { owl: 6 }", "sh(\"it's\")", "'it'\\''s'"],
  ["meta { owl: 8 }", "enc(\"a b/c?d&e#f=g\u00fc\")", "a%20b%2Fc%3Fd%26e%23f%3Dg%C3%BC"],
  ["meta { owl: 9 }", "hash(\"seed\", 3)", "0.4710701135918498"],
  ["meta { owl: 9 }", "shuffle(range(1, 11), 42)", "[9, 3, 4, 1, 6, 8, 7, 5, 10, 2]"],
  ["meta { owl: 9 }", "fmtTime(" + (3 * 86400 + 43200 + 187) + ", \"EEE d MMM yyyy HH:mm:ss\", \"UTC\")", "Sun 4 Jan 1970 12:03:07"],
  ["meta { owl: 9 }", "fmtTime(0, \"HH:mm xxx\", \"+05:30\")", "05:30 +05:30"],
  ["meta { owl: 9 }", "parseTime(\"Sat, 17 Oct 2026 03:04:00 PDT\")", "1792231440"],
  ["meta { owl: 9 }", "parseTime(\"oct 17, 2026 10:04 am\", \"MMM d, yyyy h:mm a\", \"UTC\")", "1792231440"],
  ["meta { owl: 9 }", "fmtAgo(0, 7300)", "2h"],
  ["meta { owl: 9 }", "toJson({a: [1, \"x\", null, true], b: {c: 0.5}})", "{\"a\":[1,\"x\",null,true],\"b\":{\"c\":0.5}}"],
  ["meta { owl: 9 }", "keys(groupBy([10, 2, 1], x => x))", "[10, 2, 1]"],
  ["", "mix(#000000, #ffffff, 0.5)", "#ff808080"],
  ["", "weatherIcon(\"113\")", "\ue30d"],
  ["state s = \"\\n  |_ aligned \\n\"", "\"${s}\"", "  |_ aligned"],
];

var INTERNAL = /TypeError|ReferenceError|is not a function|Cannot read|undefined|internal error/;

function host(errors) {
  return {
    color: function (n) { return THEME[n] || null; },
    error: function (m) { errors.push(m); },
    action: function (name, args, cb) { cb({ out: "ok\n", err: "", code: 0 }); },
    now: function () { return 1792231445; },
  };
}

function walk(n, f) {
  f(n);
  (n.children || []).forEach(function (c) { walk(c, f); });
}

export function run(widgets) {
  var log = [];
  var failed = 0;
  var passed = 0;
  function check(ok, what) {
    if (ok) passed++;
    else {
      failed++;
      log.push("FAIL " + what);
    }
  }
  Owl.configure({ language: "en" });
  CASES.forEach(function (c) {
    var r = Owl.compile("widget {\n" + c[0] + "\nText { text: " + c[1] + " }\n}");
    if (!r.ok) return check(false, c[1] + ": " + r.errors[0].formatted);
    var inst = Owl.createInstance(r.program, host([]));
    var got = Owl.internals.toStr(r.program._c.root[0].props.get("text").run(inst.root));
    check(got === c[2], c[1] + " gave " + got + ", expected " + c[2]);
  });
  // Deep nesting fails as a compile error, not a crash of the engine.
  var deep = "";
  for (var i = 0; i < 300; i++) deep += "(";
  deep += "1";
  for (i = 0; i < 300; i++) deep += ")";
  var shallow = Owl.compile("widget { Text { text: " + deep + " } }");
  check(shallow.ok, "300 nested parentheses compile");
  var chain = [];
  for (i = 0; i < 20000; i++) chain.push("1");
  var tooDeep = Owl.compile("widget { Text { text: " + chain.join("+") + " } }");
  check(!tooDeep.ok && tooDeep.errors[0].message === "too deeply nested", "a 20000-term sum is too deeply nested");

  widgets.forEach(function (w) {
    var t0 = Date.now();
    var r = Owl.compile(w.text, w.name);
    var compileMs = Date.now() - t0;
    if (!r.ok) return check(false, w.name + ": " + r.errors[0].formatted);
    var errors = [];
    var inst = Owl.createInstance(r.program, host(errors));
    inst.setEnv("tileWidth", r.program.isFace ? 412 : 180);
    inst.setEnv("tileHeight", r.program.isFace ? 900 : 180);
    inst.setEnv("cols", 3);
    inst.setEnv("rows", 3);
    inst.setEnv("time", 1.25);
    inst.tick(1792231445);
    var t1 = Date.now();
    var trees = [inst.render("main")];
    if (r.program.hasScreen) trees.push(inst.render("screen"));
    var renderMs = Date.now() - t1;
    var frames = 0;
    var drawMs = 0;
    trees.forEach(function (tree) {
      walk(tree, function (n) {
        if (n.canvas) {
          var t2 = Date.now();
          for (var f = 0; f < 30; f++) {
            inst.setEnv("time", 1.25 + f / 60);
            inst.draw(n.canvas, 412, 300);
          }
          drawMs += Date.now() - t2;
          frames += 30;
        }
      });
      walk(tree, function (n) {
        Object.keys(n.handlers || {}).forEach(function (k) {
          inst.dispatch(n.handlers[k], n.type === "Input" ? ["hi"] : n.type === "Slider" ? [42] : [10, 10, 10, 10]);
        });
      });
    });
    inst.render("main");
    var bad = errors.filter(function (m) { return INTERNAL.test(m); });
    check(bad.length === 0, w.name + ": " + bad.join(" | "));
    log.push("ok " + w.name + ": compile " + compileMs + " ms, render " + renderMs + " ms" + (frames ? ", draw " + (drawMs / frames).toFixed(2) + " ms/frame" : ""));
  });
  log.push("QML compat: " + passed + " passed, " + failed + " failed");
  return { log: log.join("\n"), failed: failed };
}
