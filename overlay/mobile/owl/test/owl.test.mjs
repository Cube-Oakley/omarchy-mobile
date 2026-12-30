// Tests for the OWL language core (owl.mjs): run with `node --test overlay/mobile/owl/test/`.
// Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors):
// the cases under "omalauncher's LangTest" follow owl/src/test/.../LangTest.kt.

import { test, describe } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { execFileSync } from "node:child_process";
import { compile, createInstance, configure, kindOf, toText, LEVEL, internals } from "../owl.mjs";
import { NOW, WTTR, APPS, ANDROID, CMD, fakeFor } from "./fake.mjs";
// The host's side of faces and apps (OwlShared.js, app.py's owl-sync): `node --test` runs this file as the folder's main.
import "./host.test.mjs";

const HERE = path.dirname(new URL(import.meta.url).pathname);
// Always exercise the shipped files on a fresh checkout. OWL_WIDGETS can
// select omalauncher's larger upstream suite, including its examples.
const WIDGETS = process.env.OWL_WIDGETS || path.resolve(HERE, "../widgets");

configure({ language: "en" });

const THEME = { accent: "#7aa2f7", foreground: "#c0caf5", background: "#1a1b26", muted: "#565f89", surface: "#24283b", border: "#414868", red: "#f7768e", green: "#9ece6a", yellow: "#e0af68", blue: "#7aa2f7", cyan: "#7dcfff", orange: "#ff9e64", magenta: "#bb9af7" };

/** A host that records what the widget asks for. */
function recorder(extra) {
  const h = {
    actions: [],
    errors: [],
    saved: [],
    changes: 0,
    sourceLists: [],
    color: (n) => (n === "accent" ? "#7aa2f7" : THEME[n] || null),
    action(name, args, cb, info) {
      h.actions.push({ name, args, cb, info });
    },
    error: (m) => h.errors.push(m),
    save: (t) => h.saved.push(t),
    changed: () => h.changes++,
    sourcesChanged: (l) => h.sourceLists.push(l),
  };
  return Object.assign(h, extra || {});
}

function program(src) {
  const r = compile(src);
  if (!r.ok) throw new Error(r.errors[0].formatted);
  return r.program;
}

function compileError(src) {
  const r = compile(src);
  assert.equal(r.ok, false, "expected a compile error for:\n" + src);
  return r.errors[0].formatted;
}

/** As LangTest's text(): a widget with one Text, its text value as Kotlin's toString gives it (throws on errors). */
function raw(expr, decls = "", setup) {
  const p = program(`widget "t" {\n${decls}\nText { text: ${expr} }\n}`);
  const host = recorder();
  const inst = createInstance(p, host);
  inst.setEnv("time", 1.5);
  if (setup) setup(p, inst, host);
  const ev = p._c.root[0].props.get("text");
  return internals.toStr(ev.run(inst.root));
}

const owl9 = "meta { owl: 9 }";

function widgetError(expr) {
  try {
    raw(expr, owl9);
  } catch (e) {
    return e.message;
  }
  assert.fail("expected an error from " + expr);
}

function bundled() {
  const top = fs.readdirSync(WIDGETS).filter((f) => f.endsWith(".owl")).map((f) => path.join(WIDGETS, f));
  if (!process.env.OWL_WIDGETS) return top;
  const ex = fs.readdirSync(path.join(WIDGETS, "examples")).filter((f) => f.endsWith(".owl")).map((f) => path.join(WIDGETS, "examples", f));
  return top.concat(ex);
}

// ---------------------------------------------------------------------------------------------
// (a) and (b): every bundled widget compiles, instantiates and renders
// ---------------------------------------------------------------------------------------------

/** Engine errors (a bug in this port) as opposed to a widget's own reports. */
const INTERNAL = /TypeError|ReferenceError|is not a function|Cannot read|undefined|internal error/;

function walk(node, f) {
  f(node);
  for (const c of node.children || []) walk(c, f);
}

function exercise(file, withData) {
  const text = fs.readFileSync(file, "utf8");
  const r = compile(text, path.basename(file));
  assert.ok(r.ok, r.ok ? "" : path.basename(file) + ": " + r.errors[0].formatted);
  const p = r.program;
  const host = recorder({ now: () => NOW, load: () => null });
  const inst = createInstance(p, host);
  inst.setEnv("cols", p.size ? p.size[0] : 6);
  inst.setEnv("rows", p.size ? p.size[1] : 12);
  inst.setEnv("tileWidth", p.isFace ? 412 : 180);
  inst.setEnv("tileHeight", p.isFace ? 900 : 180);
  inst.setEnv("screenWidth", 412);
  inst.setEnv("screenHeight", 860);
  inst.setEnv("time", 2.5);
  inst.start();
  if (withData) {
    for (const s of inst.sources()) {
      if (s.internal) continue;
      if (s.status) inst.setSourceResult(s.name, { out: fakeFor(s), err: "", code: s.kind === "http" ? 200 : 0 });
      else inst.setSource(s.name, fakeFor(s));
    }
    inst.tick(NOW);
    inst.tick(NOW + 1);
  }
  const trees = [inst.render("main")];
  if (p.hasScreen) trees.push(inst.render("screen"));
  for (const tree of trees) {
    assert.ok(tree && Array.isArray(tree.children));
    JSON.stringify(tree);
    // Draw every canvas at a real size, and press every handler once.
    walk(tree, (n) => {
      if (n.canvas) assert.ok(Array.isArray(inst.draw(n.canvas, 200, 120)));
    });
    const ids = [];
    walk(tree, (n) => {
      for (const id of Object.values(n.handlers || {})) ids.push([id, n.type]);
    });
    for (const [id, type] of ids) {
      const args = type === "Input" ? ["hello"] : type === "Slider" ? [42] : [10, 12, 10, 12];
      assert.ok(inst.dispatch(id, args), "dispatch " + id);
    }
    for (const a of host.actions) a.cb({ out: "ok\n", err: "", code: 0 });
  }
  inst.render("main");
  if (p.hasScreen) inst.render("screen");
  inst.tick(NOW + 61);
  const bad = host.errors.filter((m) => INTERNAL.test(m));
  assert.deepEqual(bad, [], path.basename(file) + " reported engine errors");
  return { p, inst, host };
}

describe("bundled widgets", () => {
  const files = bundled();
  test("there are bundled widgets to check", () => {
    assert.ok(process.env.OWL_WIDGETS ? files.length > 30 : files.length >= 20, "found " + files.length + " in " + WIDGETS);
  });
  for (const f of files) {
    test(path.basename(f) + " compiles without errors", () => {
      const r = compile(fs.readFileSync(f, "utf8"), path.basename(f));
      assert.equal(r.ok, true, r.ok ? "" : r.errors[0].formatted);
      assert.ok(r.program.level <= LEVEL);
      assert.equal(r.program.kind, kindOf(fs.readFileSync(f, "utf8")));
    });
    test(path.basename(f) + " renders with every source null", () => {
      exercise(f, false);
    });
    test(path.basename(f) + " renders with plausible source values", () => {
      exercise(f, true);
    });
  }

  test("10-today shows the weather it was given", () => {
    const { inst } = exercise(path.join(WIDGETS, "10-today.owl"), true);
    const texts = [];
    walk(inst.render("main"), (n) => {
      if (n.type === "Text") texts.push(n.props.text);
    });
    assert.ok(texts.includes("11°"), texts.join(" | "));
    assert.ok(texts.includes("partly cloudy"), texts.join(" | "));
    assert.ok(texts.includes("17"), texts.join(" | "));
    const screen = inst.render("screen");
    let canvases = 0;
    walk(screen, (n) => {
      if (n.type === "Canvas") canvases++;
    });
    assert.ok(canvases >= 4);
  });

  test("needsLinux of the bundled tiles", () => {
    const needs = (name) => compile(fs.readFileSync(path.join(WIDGETS, name), "utf8")).program.needsLinux;
    assert.equal(needs("10-today.owl"), false);
    assert.equal(needs("20-fetch.owl"), false);
    assert.equal(needs("45-terminal.owl"), true);
  });
});

// ---------------------------------------------------------------------------------------------
// The shell's own herdr widget (widgets/46-herdr.owl): its commands run against a stand-in herdr
// ---------------------------------------------------------------------------------------------

describe("the herdr widget", () => {
  const FILE = path.join(HERE, "../widgets/46-herdr.owl");
  function start() {
    const r = compile(fs.readFileSync(FILE, "utf8"), "46-herdr.owl");
    assert.ok(r.ok, r.ok ? "" : r.errors[0].formatted);
    const host = recorder({ load: () => null, random: () => 0.5 });
    const inst = createInstance(r.program, host);
    for (const [k, v] of [["cols", 6], ["rows", 7], ["tileWidth", 432], ["tileHeight", 500], ["active", true]]) inst.setEnv(k, v);
    inst.start();
    inst.setSource("herdr", CMD.herdr);
    return { inst, host, command: (name) => inst.sources().find((s) => s.name === name).command };
  }
  // A herdr that answers as the real one does, logging what it was asked.
  function stand(dir) {
    fs.writeFileSync(path.join(dir, "herdr"), [
      "#!/bin/sh",
      'printf "%s\\n" "$*" >> "$HERDR_LOG"',
      'case "$*" in',
      '  *"agent get"*) echo \'{"id":"cli:agent:get","result":{"agent":{"agent":"codex","agent_status":"blocked"}}}\' ;;',
      "  *\" read \"*) printf 'first\\n\\n\\n\\u23fa second\\n\\n' ;;",
      '  *"agent prompt"*) echo \'{"error":{"code":"agent_blocked","message":"agent codex is waiting for an answer"}}\' >&2; exit 1 ;;',
      '  *) echo \'{"id":"cli:request","result":{}}\' ;;',
      "esac",
    ].join("\n") + "\n", { mode: 0o755 });
  }
  function sh(command, dir) {
    return execFileSync("sh", ["-c", command], { encoding: "utf8", env: Object.assign({}, process.env, { PATH: dir + ":" + process.env.PATH, HERDR_LOG: path.join(dir, "log") }) });
  }

  test("picks whoever waits for an answer, and reads that pane's screen", () => {
    const { inst, command } = start();
    assert.equal(inst.value("cur").key, "f00d|w2:p1");
    assert.equal(inst.value("sel"), "f00d|w2:p1");
    assert.deepEqual(inst.value("agents").map((a) => a.agent), ["claude", "codex", "claude"]);
    // Every value goes into the command as one shell word.
    assert.match(command("screenText"), /^set -- 'f00d' 'w2:p1' 'agent' 'f00d\|w2:p1'; /);
    assert.match(command("screenText"), /--source visible/);
  });

  test("shows the screen of the pane it asked for, blank runs as one, newest first", () => {
    const { inst } = start();
    inst.setSource("screenText", "0 f00d|w1:p1 working\nanother pane");
    assert.equal(inst.value("fresh"), false);
    assert.deepEqual(inst.value("shown"), []);
    inst.setSource("screenText", "0 f00d|w2:p1 working\n\nfirst\n\n\n⏺ second\n\n");
    assert.equal(inst.value("agentState"), "working");
    assert.deepEqual(inst.value("shown"), ["● second", "", "first"]);
    inst.setSource("screenText", '1 f00d|w2:p1 \n{"error":{"code":"agent_not_found","message":"agent target w2:p1 not found"}}');
    assert.equal(inst.value("readError"), "agent target w2:p1 not found");
  });

  test("a machine that doesn't answer keeps its agent picked", () => {
    const { inst } = start();
    inst.setState("sel", "f00d|w4:p1");
    inst.setSource("herdr", CMD.herdr.split("\n")[0] + "\nworkbox\tf00d\t\n");
    assert.equal(inst.value("sel"), "f00d|w4:p1");
    assert.equal(inst.value("cur"), null);
  });

  test("its commands run against herdr: the screen, a message, a key", (t) => {
    const dir = fs.mkdtempSync(path.join(process.env.TMPDIR || "/tmp", "owl-herdr-"));
    t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
    stand(dir);
    const { inst, host, command } = start();
    inst.setSource("screenText", sh(command("screenText"), dir));
    assert.equal(inst.value("agentState"), "blocked");
    assert.equal(inst.value("showKeys"), true);
    assert.deepEqual(inst.value("shown"), ["● second", "", "first"]);
    // A message: typed as it is (quotes and $ included), refused while the agent waits for an answer.
    const tree = inst.render("main");
    let submit = null;
    walk(tree, (n) => { if (n.type === "Input") submit = n.handlers.onSubmit; });
    inst.dispatch(submit, ["it's $HOME; ok?"]);
    const run = host.actions.find((a) => a.name === "run");
    assert.equal(inst.value("sending"), true);
    run.cb({ out: sh(run.args[0], dir), err: "", code: 0 });
    assert.equal(inst.value("sending"), false);
    assert.equal(inst.value("sendError"), "agent codex is waiting for an answer");
    // A key from the row that shows while it asks.
    let esc = null;
    walk(inst.render("main"), (n) => { if (n.type === "Box" && (n.children || []).some((c) => c.props.text === "esc")) esc = n.handlers.onTap; });
    assert.ok(esc);
    inst.dispatch(esc, [1, 1]);
    const key = host.actions.filter((a) => a.name === "run").pop();
    key.cb({ out: sh(key.args[0], dir), err: "", code: 0 });
    assert.equal(inst.value("sendError"), null);
    const asked = fs.readFileSync(path.join(dir, "log"), "utf8").trim().split("\n");
    assert.deepEqual(asked.slice(2), [
      "--machine f00d agent prompt w2:p1 it's $HOME; ok?",
      "--machine f00d agent send-keys w2:p1 esc",
    ]);
    assert.ok(asked.slice(0, 2).sort().join("|") === ["--machine f00d agent get w2:p1", "--machine f00d agent read w2:p1 --source visible --lines 80"].join("|"), asked.join("|"));
  });

  test("this machine's panes go to herdr without --machine, a shell gets the text as a command", (t) => {
    const dir = fs.mkdtempSync(path.join(process.env.TMPDIR || "/tmp", "owl-herdr-"));
    t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
    stand(dir);
    const { inst, host } = start();
    inst.setState("sel", "local|w1:p1");
    assert.equal(inst.value("cur").kind, "pane");
    let submit = null;
    walk(inst.render("main"), (n) => { if (n.type === "Input") submit = n.handlers.onSubmit; });
    inst.dispatch(submit, ["ls"]);
    const run = host.actions.find((a) => a.name === "run");
    run.cb({ out: sh(run.args[0], dir), err: "", code: 0 });
    assert.equal(inst.value("sendError"), null);
    assert.equal(fs.readFileSync(path.join(dir, "log"), "utf8").trim(), "pane run w1:p1 ls");
  });
});

// ---------------------------------------------------------------------------------------------
// (c) omalauncher's LangTest, ported
// ---------------------------------------------------------------------------------------------

describe("omalauncher's LangTest", () => {
  test("arithmetic and precedence", () => {
    assert.equal(raw("1 + 2 * 3"), "7");
    assert.equal(raw("(1 + 2) * 3"), "9");
    assert.equal(raw("5 / 2"), "2.5");
    assert.equal(raw("-3 % 2"), "1");
    assert.equal(raw("1 < 2 && 2 <= 2"), "true");
  });

  test("iterable walks lists and maps", () => {
    const { iterable, OMap, MAX_LIST } = internals;
    assert.deepEqual(iterable([1, 2]), [1, 2]);
    const entries = iterable(internals.fromPlain({ a: 1 }));
    assert.equal(entries[0].get("key"), "a");
    assert.equal(entries[0].get("value"), 1);
    assert.deepEqual(iterable("abc"), []);
    assert.equal(iterable(Array.from({ length: MAX_LIST + 5 }, (_, i) => i)).length, MAX_LIST);
    const m = new Map();
    for (let i = 0; i <= MAX_LIST + 5; i++) m.set("k" + i, null);
    assert.equal(iterable(new OMap(m)).length, MAX_LIST);
  });

  test("numbers, null and text through arithmetic", () => {
    assert.equal(raw("floor(x * 2.5) + 1", "state x = 3"), "8");
    assert.equal(raw("floor(x * 2.5) + 1", 'state x = "3"'), "8");
    assert.equal(raw("x * 2 + 1", "state x = null"), "null");
    assert.equal(raw('"a" + x * 2', "state x = 3"), "a6");
    assert.equal(raw("x + 1", 'state x = "4"'), "41");
    assert.equal(raw("x + y * 1", 'state x = "4"\nstate y = 1'), "41");
    assert.equal(raw("min(x, 3) * 1", "state x = null"), "3");
    assert.equal(raw("max(x * 2, 1, -5)", "state x = 1"), "2");
    assert.equal(raw("10 / (x - 3)", "state x = 3"), "0");
    assert.equal(raw("(x - 10) % 3", "state x = 3"), "2");
    assert.equal(raw("(x < 3 ? 2 : 1) * 8", "state x = 1"), "16");
    assert.equal(raw("(x < 3 ? 2 : 1) * 8", "state x = 5"), "8");
    assert.equal(raw("sin(x) * 1 < 0.5", 'state x = "0"'), "true");
    assert.equal(raw("x * 2 > 1", "state x = null"), "false");
    assert.equal(raw("time * 2"), "3");
    assert.equal(raw("lerp(clamp(x, 0, 10), 4, 0.5) + 0", "state x = 3"), "3.5");
    assert.equal(raw("round(x * 1.2345, 2)", "state x = 1"), "1.23");
    assert.equal(raw("round(x, 2)", 'state x = "1.2345"'), "1.23");
    assert.equal(raw("round(x * 999999, 8)", "state x = 999999"), "999998000001");
    assert.equal(raw("round(x, 8)", "state x = 999998000001"), "999998000001");
    assert.equal(raw("round(pow(x, 21))", "state x = 10"), "1e+21");
    assert.equal(raw("x / 0 + 1", "state x = null"), "null");
    assert.equal(raw("x % 0 + 1", "state x = null"), "null");
    assert.equal(raw("pow(x, 0) + 1", "state x = null"), "null");
    assert.equal(raw("clamp(x, 1, 10) * 1", "state x = null"), "1");
    assert.equal(raw("sqrt(x) * 1", "state x = -1"), "NaN");
    assert.throws(() => raw("round(sqrt(x))", "state x = -1"), (e) => e.message.startsWith("round:"));
  });

  test("constants fold", () => {
    const p = program('widget { Text { text: "a${1 + 1}" } }');
    const ev = p._c.root[0].props.get("text");
    assert.equal(ev.c, true);
    assert.equal(ev.v, "a2");
  });

  test("interpolation and nulls", () => {
    assert.equal(raw('"cpu ${x}%"', "state x = 42"), "cpu 42%");
    assert.equal(raw('"${s}"', "source s = cmd('date')"), "…");
    assert.equal(raw('s ?? "none"', "source s = cmd('date')"), "none");
    assert.equal(raw('"" || "fallback"'), "fallback");
    assert.equal(raw('"${s}"', 'state s = "\\n  |_ aligned \\n"'), "  |_ aligned");
  });

  test("text numbers compare as numbers", () => {
    assert.equal(raw("s > 9", 'state s = "10"'), "true");
    assert.equal(raw("s == 10", 'state s = "10"'), "true");
  });

  test("numbers read without an exponent", () => {
    assert.equal(raw("1792231445.5"), "1792231445.5");
    assert.equal(raw("-12345678.25"), "-12345678.25");
    assert.equal(raw("10000000000000000"), "10000000000000000");
    assert.equal(raw("0.0005"), "0.0005");
    assert.equal(raw("0.0000025"), "0.0000025");
    assert.equal(raw("0.25"), "0.25");
    assert.equal(raw("0.0000001"), "1e-7");
    assert.equal(raw("-0.00000025"), "-2.5e-7");
    assert.equal(raw("1000000000000000000000"), "1e+21");
    assert.equal(raw("15000000000000000000000"), "1.5e+22");
    assert.equal(raw("-0"), "0");
    assert.equal(raw("toJson({t: 1792231445.5})", owl9), '{"t":1792231445.5}');
  });

  test("lists and lambdas", () => {
    assert.equal(raw("[1, 2, 3].map(x => x * 2)"), "[2, 4, 6]");
    assert.equal(raw("[1, 2, 3].filter(x => x > 1).sortBy(x => -x)"), "[3, 2]");
    assert.equal(raw("sum([1, 2, 3])"), "6");
    assert.equal(raw('[{n: "a", v: 1}, {n: "b", v: 5}].sortBy(e => -e.v).0.n'), "b");
    assert.equal(raw("range(3)"), "[0, 1, 2]");
  });

  test("json sources and paths", () => {
    assert.equal(raw("info.list[1].v", "source info = cmd('x') json", (p, inst) => inst.setSource("info", '{"list":[{"v":1},{"v":42}]}')), "42");
  });

  test("weather icons", () => {
    assert.equal(raw('weatherIcon("113")'), "");
    assert.equal(raw("weatherIcon(113, true)"), "");
    assert.equal(raw("weatherIcon(302)"), "");
    assert.equal(raw("weatherIcon(null)"), "");
  });

  test("string helpers", () => {
    assert.equal(raw("fixed(12.456, 1)"), "12.5");
    assert.equal(raw("fmtBytes(1536)"), "1.5K");
    assert.equal(raw("fmtDuration(7500)"), "2h 5m");
    assert.equal(raw('split("a,b", ",")'), "[a, b]");
    assert.equal(raw("pad(7, 3)"), "  7");
    assert.equal(raw('match("x=10 y=20", "x=(\\\\d+) y=(\\\\d+)")'), "[10, 20]");
  });

  test("plus keeps spaces in strings", () => {
    assert.equal(raw('"- " + "a"'), "- a");
    assert.equal(raw('"x" + " " + "y"'), "x y");
    assert.equal(raw('"n: " + 2'), "n: 2");
  });

  test("lets see earlier lets and sources", () => {
    assert.equal(raw("b", "state a = 10\nlet b = a * 2 + 1"), "21");
  });

  test("handlers assign state and run actions", () => {
    const p = program("widget {\nstate n = 1\nonTap: { n = n + 1; run('echo hi') }\nText { text: n }\n}");
    const host = recorder();
    const inst = createInstance(p, host);
    const tree = inst.render("main");
    inst.dispatch(tree.handlers.onTap, [0, 0]);
    assert.equal(inst.value("n"), 2);
    assert.deepEqual(host.actions.map((a) => [a.name, a.args]), [["run", ["echo hi"]]]);
    assert.deepEqual(p.commands, ["echo hi"]);
  });

  test("run into state, and new actions", () => {
    const p = program('widget {\nstate out = ""\nonTap: { out = run(\'date\'); copy(out); notify("hi", out); androidApp("org.pkg") }\nText { text: out }\n}');
    const host = recorder();
    const inst = createInstance(p, host);
    inst.dispatch(inst.render("main").handlers.onTap, []);
    assert.deepEqual(host.actions.map((a) => [a.name, a.args]), [["run", ["date"]], ["copy", [""]], ["notify", ["hi", ""]], ["androidApp", ["org.pkg"]]]);
    assert.deepEqual(p.commands, ["date"]);
    host.actions[0].cb({ out: "Sat Oct 17\n", err: "", code: 0 });
    assert.equal(inst.value("out"), "Sat Oct 17\n");
  });

  test("http sources", () => {
    const p = program('widget {\nsource w = http("https://x.test/a", {Accept: "application/json"}) every 1s json status\nText { text: w.code }\n}');
    const s = p.sources[0];
    assert.equal(s.kind, "http");
    assert.equal(s.every, 5);
    assert.ok(s.headers !== null && s.status);
    assert.deepEqual(p.commands, ["http GET https://x.test/a"]);
    assert.ok(compileError('widget {\nsource w = http("file:///etc/passwd")\nText { text: w }\n}').includes("http:// or https://"));
    const inst = createInstance(p, recorder());
    assert.deepEqual(inst.sources()[0].headers, { Accept: "application/json" });
  });

  test("post sends from handlers", () => {
    const p = program(
      'app "t" {\n meta { owl: 8 }\n state id = "a b"\n state tok = null\n state sent = null\n back: true\n' +
        ' onBack: { tok = post("https://x.test/token", {code: id}, {Authorization: "Bearer ${id}"}); post("https://x.test/s/${enc(id)}") }\n' +
        ' every 5s { sent = post(tok == null ? null : "https://x.test/poll", "raw") }\n Text { text: id } }',
    );
    const host = recorder({ now: () => 1000 });
    const inst = createInstance(p, host);
    assert.equal(inst.goUp(), true);
    assert.deepEqual(host.actions.map((a) => [a.name, a.args]), [
      ["post", ["https://x.test/token", '{"code":"a b"}', { Authorization: "Bearer a b", "Content-Type": "application/json" }]],
      ["post", ["https://x.test/s/a%20b", "", {}]],
    ]);
    host.actions[0].cb({ code: 200, out: '{"token":"t1"}' });
    assert.deepEqual(inst.value("tok"), { code: 200, ok: true, out: { token: "t1" } });
    // A null URL sends nothing, like any action whose value hasn't loaded.
    inst.setState("tok", null);
    host.actions.length = 0;
    inst.tick(1000);
    inst.tick(1005);
    assert.deepEqual(host.actions.filter((a) => a.name === "post"), []);
    assert.deepEqual(new Set(p.commands), new Set(["http POST https://x.test/token", "http POST https://x.test/s/" + internals.VALUE, "http POST https://x.test/poll"]));
    assert.equal(p.needsLinux, false);
    assert.ok(compileError('widget {\n meta { owl: 7 }\n onTap: post("https://x.test/")\n Text { text: 1 } }').includes("post needs owl 8"));
    assert.ok(compileError('app "t" {\n meta { owl: 8 }\n back: true\n onBack: post("file:///x")\n Text { text: 1 } }').includes("http:// or https://"));
    assert.deepEqual(program('app "t" {\n meta { owl: 8 }\n state u = ""\n back: true\n onBack: post(u)\n Text { text: 1 } }').commands, ["http POST (a URL built from widget values)"]);
  });

  test("images from the web", () => {
    const p = program(
      'app "a" {\n  meta { owl: 8 }\n  state id = 1\n  let base = "https://x.test/art/"\n  Image { src: "https://x.test/logo.svg" }\n' +
        '  Image { src: "${base}${id}.svg" }\n  Canvas { image("https://x.test/p/" + id, 0, 0, 10, 10) }\n  Image { src: "~/pics/a.png" }\n}',
    );
    assert.deepEqual(p.commands, ["image GET https://x.test/logo.svg", "image GET https://x.test/art/…", "image GET https://x.test/p/…"]);
    assert.ok(!p.needsLinux);
    assert.ok(compileError('widget {\nmeta { owl: 7 }\nImage { src: "https://x.test/a.png" }\n}').includes("an image from the web needs owl 8"));
    assert.ok(compileError('app "a" {\nmeta { owl: 8 }\nImage { src: "http://x.test/a.png" }\n}').includes("https only"));
  });

  test("sounds", () => {
    const p = program(
      'app "a" {\n  meta { owl: 8 }\n  state id = 1\n  let base = "https://x.test/audio/"\n  every 5s { sound("${base}${id}.mp3") }\n' +
        '  Button { text: "stop"; onTap: sound("stop") }\n  Button { text: "chime"; onTap: sound("~/chime.ogg") }\n' +
        '  Button { text: "done"; onTap: sound(id > 1 ? "${base}done.mp3" : null) }\n}',
    );
    assert.deepEqual(p.commands, ["sound GET https://x.test/audio/…", "sound GET https://x.test/audio/done.mp3"]);
    assert.ok(!p.needsLinux);
    assert.ok(compileError('widget {\nmeta { owl: 7 }\nonTap: sound("stop")\nText { text: "x" }\n}').includes("sound needs owl 8"));
    assert.ok(compileError('app "a" {\nmeta { owl: 8 }\nButton { text: "x"; onTap: sound("http://x.test/a.mp3") }\n}').includes("sounds load over https only"));
  });

  test("for loops and local lets", () => {
    const p = program('widget {\n  Column {\n    for p, i in [1, 2] key p {\n      let doubled = p * 2\n      Text { text: "${i}:${doubled}" }\n    }\n  }\n}');
    const col = createInstance(p, recorder()).render("main").children[0];
    assert.deepEqual(col.children.map((t) => t.props.text), ["0:2", "1:4"]);
    assert.notEqual(col.children[0].key, col.children[1].key);
  });

  test("components bind parameters", () => {
    const p = program('widget {\n  state v = 3\n  component Stat(label, value, tint = accent) {\n    Text { text: "${label}=${value}"; color: tint }\n  }\n  Stat { label: "cpu"; value: v * 2; weight: 1 }\n}');
    assert.ok(p._c.root[0].wrapper.has("weight"));
    const box = createInstance(p, recorder()).render("main").children[0];
    assert.equal(box.type, "Box");
    assert.equal(box.component, "Stat");
    assert.equal(box.props.weight, 1);
    assert.equal(box.children[0].props.text, "cpu=6");
    assert.equal(box.children[0].props.color, "#7aa2f7");
  });

  test("canvas compiles", () => {
    const p = program(
      "widget {\n  Canvas {\n    let r = min(width, height) / 2\n    circle(width / 2, height / 2, r, stroke: accent, width: 2)\n" +
        "    rotate(time * 90, width / 2, height / 2) {\n      line(width / 2, height / 2, width / 2, 0, stroke: red, cap: round)\n    }\n  }\n}",
    );
    assert.ok(p.animated);
  });

  test("sprites are runs of letters", () => {
    const s = internals.parseSprite([".aab.", "c..cc"]);
    assert.deepEqual(s.letters.split(""), ["a", "b", "c", "c"]);
    assert.deepEqual(s.runs, [1, 0, 2, 3, 0, 1, 0, 1, 1, 3, 1, 2]);
    assert.deepEqual(internals.parseSprite("\n    .aab.\n    c..cc\n  ").runs, s.runs);
    program('widget {\nmeta { owl: 3 }\nCanvas { sprite(["ab"], 0, 0, 4, palette: {a: red}) }\n}');
  });

  test("newer features need their version declared", () => {
    assert.ok(compileError('widget {\nCanvas { sprite(["ab"], 0, 0, 4) }\n}').includes("sprite needs owl 3: add meta { owl: 3 }"));
    assert.ok(compileError('widget {\nmeta { owl: 2 }\nCanvas { sprite(["ab"], 0, 0, 4) }\n}').includes("needs owl 3"));
    assert.ok(compileError("widget {\nTerminal { }\n}").includes("Terminal needs owl 2"));
    assert.equal(program("widget {\nmeta { owl: 3 }\nTerminal { }\n}").level, 3);
    assert.ok(compileError("widget {\nmeta { owl: " + (LEVEL + 1) + " }\nText { text: 1 }\n}").includes("this widget needs owl " + (LEVEL + 1) + "; the launcher supports up to " + LEVEL));
  });

  test("sources and meta", () => {
    const p = program(
      'widget "cpu" {\n  meta { author: "simon"; version: 2 }\n  size: 3x2\n  minSize: 2x1\n  source stat = cmd(\'head -1 /proc/stat\') every 2s timeout 5\n' +
        '  source bat = android.battery\n  source now = clock\n  let hist = history(num(stat), 30)\n  Text { text: fmtTime(now, "HH:mm") }\n}',
    );
    assert.deepEqual(p.size, [3, 2]);
    assert.deepEqual(p.minSize, [2, 1]);
    assert.equal(p.meta.version, 2);
    assert.equal(p.meta.author, "simon");
    assert.equal(p.sources[0].every, 2);
    assert.equal(p.sources[0].timeout, 5);
    assert.equal(p.lets[0].keep, 30);
    assert.equal(p.lets[0].kind, "history");
    assert.deepEqual(p.commands, ["head -1 /proc/stat"]);
  });

  test("status sources only on cmd", () => {
    const p = program('widget "t" {\nsource r = cmd(\'curl x\') every 5m json status\nText { text: r.ok ? r.out.temp : r.err }\n}');
    assert.ok(p.sources[0].status && p.sources[0].json);
    assert.ok(compileError("widget \"t\" {\nsource r = stream('tail -f x') status\nText { text: r }\n}").includes("status only works on cmd"));
  });

  test("needsLinux", () => {
    const needs = (src) => program("widget {\n" + src + "\n}").needsLinux;
    assert.equal(needs('source w = http("https://x.test") json\nsource now = clock every 1m\nsource b = android.battery\nText { text: w.a }\nonTap: url("https://x.test")'), false);
    assert.equal(needs("source r = cmd('date')\nText { text: r }"), true);
    assert.equal(needs("source r = stream('tail -f x')\nText { text: r }"), true);
    assert.equal(needs("meta { owl: 2 }\nTerminal { }"), true);
    assert.equal(needs('onTap: app("btop")\nText { text: "x" }'), false);
    assert.equal(needs('requires { pacman: ["jq"] }\nText { text: "x" }'), true);
  });

  test("persist on state and history", () => {
    const p = program('widget "t" {\nsource x = clock\nstate n = 0 persist\nstate m = 1\nlet h = history(x, 5) persist\nText { text: n }\n}');
    assert.deepEqual(p.states.map((s) => s.persist), [true, false]);
    assert.equal(p.lets[0].persist, true);
    assert.ok(compileError('widget "t" {\nstate n = 0\npersist\nText { text: n }\n}').length > 0);
    assert.ok(compileError('widget "t" {\nlet d = 2 persist\nText { text: d }\n}').includes("persist a state"));
  });

  test("persisted values round trip", () => {
    const p = program('widget "t" {\nsource x = clock every 10s\nstate n = 0 persist\nstate m = 1\nlet h = history(x, 5) persist\nText { text: n }\n}');
    const c = p._c;
    assert.deepEqual(internals.persistedSlots(c), [1, 3]);
    const hist = [1, 2, 3, 4, 5];
    const txt = internals.encodePersisted(c, [7, hist], 1000);
    assert.ok(txt.startsWith('{"v":1,"savedAt":1000,'));
    assert.deepEqual(Object.fromEntries(internals.decodePersisted(c, txt, 1010)), { 1: 7, 3: hist });
    // A history older than its source takes to fill it is all gap: state still comes back.
    assert.deepEqual(Object.fromEntries(internals.decodePersisted(c, txt, 1050)), { 1: 7 });
    const long = internals.encodePersisted(c, [7, [1, 2, 3, 4, 5, 6, 7, 8]], 1000);
    assert.deepEqual(internals.decodePersisted(c, long, 1001).get(3), [4, 5, 6, 7, 8]);
    assert.equal(internals.decodePersisted(c, '{"v":1,"savedAt":1000,"values":{"old":1,"h":3}}', 1001).size, 0);
    assert.equal(internals.decodePersisted(c, "not json", 1001).size, 0);
  });

  test("json writes what it reads", () => {
    const { Json, Col } = internals;
    const v = Json.parse('{"a": [1, 2.5, null, true], "s": "q\\"\\\\\\n\\u0001", "o": {}}');
    assert.equal(Json.write(Json.parse(Json.write(v))), Json.write(v));
    assert.equal(Json.write([new Col("accent", 0)]), null);
  });

  test("tile size names unless shadowed", () => {
    const p = program('widget "t" {\nText { text: cols < 3 ? "small" : "wide ${rows}" }\n}');
    const inst = createInstance(p, recorder());
    inst.setEnv("cols", 3);
    assert.equal(inst.render("main").children[0].props.text, "wide …");
    assert.equal(raw("len(rows)", "state rows = [1, 2]"), "2");
  });

  test("corners follow the launcher style", () => {
    const p = program('widget {\n meta { owl: 6 }\n Text { text: "${8 * corners}" } }');
    const inst = createInstance(p, recorder());
    inst.setEnv("corners", 0.5);
    assert.equal(inst.render("main").children[0].props.text, "4");
    assert.ok(compileError("widget {\n meta { owl: 5 }\n Text { text: corners } }").includes("corners needs owl 6"));
  });

  test("requires declares packages per manager", () => {
    const p = program('widget {\n  requires { pacman: ["jq", "curl"] }\n  requires { pacman: "jq" }\n  Text { text: "x" }\n}');
    assert.deepEqual(p.requires, { pacman: ["jq", "curl"] });
    assert.ok(compileError('widget { requires { brew: ["jq"] }\n Text { text: "x" } }').includes("unknown package manager 'brew' (pacman)"));
    assert.ok(compileError('widget { requires { pacman: ["jq; rm -rf /"] }\n Text { text: "x" } }').includes("isn't a valid pacman package name"));
    assert.ok(compileError('widget { requires { pacman: [1] }\n Text { text: "x" } }').includes("package names are strings"));
  });

  test("programs come from commands", () => {
    const p = program("widget {\n  source a = cmd(\"ps -eo rss | head -5 | awk '{print $1}'\")\n  onTap: terminal(\"btop\")\n  Text { text: a }\n}");
    assert.deepEqual(new Set(p.programs), new Set(["ps", "head", "awk", "btop"]));
    const loop = program("widget {\n  state x = \"a\"\n  source a = cmd('for a in b c; do command -v $a; done')\n  onTap: terminal(x)\n  Text { text: a }\n}");
    assert.deepEqual(loop.programs, []);
  });

  test("shell words skip quoting, builtins, functions and heredocs", () => {
    const script = [
      'auth="${HOME}/auth.json"',
      "show() {",
      '  [[ -s "$cache" ]] || return 1',
      "  jq -c '{use, day} | if . then \"x|y; z\" else empty end' \"$cache\"",
      "}",
      "token=$(jq -er '.key' \"$auth\" 2>/dev/null) || show",
      "code=$(curl -sS -w '%{http_code}' --config - <<EOF",
      'url = "https://example.com"',
      'header = "Accept: json"',
      "EOF",
      ") || code=000",
      'exec 9>>"${auth}.lock"',
      "timeout 5 flock -w 8 9 || true",
      "day=$(date -d \"$end\" '+%a' 2>/dev/null) # comment: notaprogram",
      "FOO=1 /usr/bin/env printf '%s' \"$(uname -r | cut -d- -f1)\"",
    ].join("\n");
    assert.deepEqual(new Set(internals.ShellWords.programs(script)), new Set(["jq", "curl", "flock", "date", "uname", "cut"]));
  });

  test("shell words skip arithmetic", () => {
    assert.deepEqual(internals.ShellWords.programs("i=$((i + 1)); n=$(( (i * 2) + 1 )); echo $((n)) | tee x"), ["tee"]);
  });

  test("budget stops runaway work", () => {
    assert.throws(() => raw("range(1000).map(a => range(1000).map(b => a * b))"), /too much work/);
    // At run time it's reported, and the value is null.
    const host = recorder();
    const inst = createInstance(program("widget {\n Text { text: range(1000).map(a => range(1000).map(b => a * b)) } }"), host);
    assert.equal(inst.render("main").children[0].props.text, "…");
    assert.ok(host.errors.some((m) => m.startsWith("Text.text: too much work")));
  });

  test("errors point at the problem", () => {
    const e = compileError('widget {\n  Text { txt: "hi" }\n}');
    assert.ok(e.startsWith("2:10: Text has no property 'txt'"), e);
    assert.ok(compileError("widget {\n  Text { text: nope }\n}").startsWith("2:16: unknown name 'nope'"));
    assert.ok(compileError('widget {\n  Text { text: "a" \n}').includes("expected"));
    assert.ok(compileError("widget { Text { text: a } \n state a = 1 \n onTap: b = 2 }").includes("unknown state 'b'"));
    assert.ok(compileError("widget { Column { circle(1, 2, 3) } }").includes("inside a Canvas"));
    assert.ok(compileError("widget { let a = b\n let b = a\n Text { text: a } }").includes("unknown name 'b'"));
    const r = compile('widget {\n  Text { txt: "hi" }\n}');
    assert.deepEqual([r.errors[0].line, r.errors[0].col], [2, 10]);
  });

  test("enums and theme colors", () => {
    const el = program('widget { Text { text: "x"; style: muted; color: red; align: center } }')._c.root[0];
    assert.equal(el.props.get("style").v, "muted");
    assert.equal(el.props.get("color").v.theme, "red");
    assert.equal(el.props.get("align").v, "center");
  });

  test("enum words win over names they shadow", () => {
    const row = program('widget {\n  source top = clock every 1m\n  component Stat(label) { Text { text: label; style: label } }\n  Row { align: top; Stat { label: "cpu" } }\n}')._c.root[0];
    assert.equal(row.props.get("align").v, "top");
    assert.equal(row.children[0].body[0].props.get("style").v, "label");
  });

  test("color literals and helpers", () => {
    const c = program('widget { Text { text: "x"; color: #ff000080 } }')._c.root[0].props.get("color").v;
    assert.equal(c.argb, 0x80ff0000 | 0);
    assert.equal(raw("mix(#000000, #ffffff, 0.5)"), "#ff808080");
  });

  test("json", () => {
    const { Json } = internals;
    assert.equal(internals.toStr(Json.parse('{"a": [1, "x\\n", true, null]}')), "{a: [1, x\n, true, null]}");
    assert.equal(Json.parseOrText("not json"), "not json");
  });

  test("triggers run their statements", () => {
    const p = program(
      'widget {\n  meta { owl: 4 }\n  state endsAt = 100\n  state n = 0\n  every 10s { n = n + 1 }\n  at endsAt { notify("focus", "done"); endsAt = 0 }\n' +
        '  when n > 2 { n = 0 }\n  on n { notify("n", "${old} -> ${value}") }\n  when late { n = 5 }\n  let late = n > 9\n  Text { text: n }\n}',
    );
    assert.deepEqual(p.triggers.map((t) => t.kind), ["every", "at", "when", "on", "when"]);
    assert.equal(p.triggers[0].every, 10);
    const host = recorder();
    const inst = createInstance(p, host);
    const ts = p._c.triggers;
    ts[0].action.run(inst.root, []);
    assert.equal(inst.value("n"), 1);
    ts[1].action.run(inst.root, []);
    assert.deepEqual(host.actions.map((a) => [a.name, a.args]), [["notify", ["focus", "done"]]]);
    assert.equal(inst.value("endsAt"), 0);
    ts[3].action.run(inst.root, [2, 1]);
    assert.deepEqual(host.actions[host.actions.length - 1].args, ["n", "1 -> 2"]);
  });

  test("trigger errors", () => {
    assert.ok(compileError("widget {\n state n = 0\n every 1s { n = 1 }\n Text { text: n } }").includes("every needs owl 4"));
    assert.ok(compileError("widget {\n meta { owl: 4 }\n state n = 0\n every 0.5s { n = 1 }\n Text { text: n } }").includes("at most once a second"));
    assert.ok(compileError("widget {\n meta { owl: 4 }\n when true { refresh() }\n Text { text: 1 } }").includes("needs a value that changes"));
    assert.ok(compileError("widget {\n meta { owl: 4 }\n state n = 0\n Column { when n { n = 1 } } }").includes("only allowed at the top"));
    assert.ok(compileError("widget {\n meta { owl: 4 }\n state n = 0\n when n n = 1\n Text { text: n } }").includes("expected '{'"));
    assert.equal(raw("on + at", "state on = 1\nstate at = 0"), "1");
  });

  test("file sources", () => {
    const p = program('widget {\n meta { owl: 4 }\n source c = file("~/.cache/x.json") json\n Text { text: c.a } }');
    assert.equal(p.sources[0].kind, "file");
    assert.ok(p.sources[0].json);
    assert.ok(p.needsLinux);
    assert.deepEqual(p.commands, ["read file ~/.cache/x.json"]);
    assert.ok(compileError('widget {\n meta { owl: 4 }\n source c = file("x")\n Text { text: c } }').includes("starting with / or ~/"));
    assert.ok(compileError('widget {\n meta { owl: 4 }\n source c = file("/x") every 5s\n Text { text: c } }').includes("takes no every"));
    assert.ok(compileError('widget {\n source c = file("/x")\n Text { text: c } }').includes("file needs owl 4"));
    assert.equal(createInstance(p, recorder()).sources()[0].path, "~/.cache/x.json");
  });

  test("android alarm, modes and phone actions", () => {
    const p = program('widget {\n meta { owl: 7 }\n source a = android.alarm\n source m = android.modes\n Text { text: a.time; onTap: { torch("toggle"); torch(!m.torch); share("hi"); haptic() } } }');
    assert.deepEqual(p.sources.map((s) => s.kind), ["android.alarm", "android.modes"]);
    assert.ok(!p.needsLinux);
    assert.ok(compileError('widget {\n meta { owl: 7 }\n Text { text: 1; onTap: torch("blink") } }').includes("torch takes"));
    assert.ok(compileError("widget {\n meta { owl: 6 }\n source m = android.modes\n Text { text: 1 } }").includes("android.modes needs owl 7"));
    assert.ok(compileError("widget {\n meta { owl: 6 }\n Text { text: 1; onTap: haptic() } }").includes("haptic needs owl 7"));
    assert.ok(compileError('widget {\n meta { owl: 6 }\n Text { text: 1; onTap: share("x") } }').includes("share needs owl 7"));
  });

  test("android apps and agents", () => {
    const p = program("widget {\n meta { owl: 8 }\n source a = android.apps every 1m\n Image { src: a[0].icon; onTap: androidApp(a[0].key) } }");
    assert.deepEqual(p.commands, ["read installed Android apps (names, packages and icons)"]);
    assert.ok(compileError("widget {\n meta { owl: 7 }\n source a = android.apps\n Text { text: 1 } }").includes("android.apps needs owl 8"));
    program("widget {\n meta { owl: 10 }\n source ag = android.agents\n Text { text: ag.default.bin; onTap: terminal(ag.default.command, ag.default.name) } }");
    assert.ok(compileError("widget {\n meta { owl: 9 }\n source ag = android.agents\n Text { text: 1 } }").includes("android.agents needs owl 10"));
  });

  test("inputs can leave out their line; popups need onDismiss and owl 10", () => {
    program("widget {\n meta { owl: 10 }\n Input { underline: false } }");
    assert.ok(compileError("widget {\n meta { owl: 9 }\n Input { underline: false } }").includes("Input.underline needs owl 10"));
    const ok = 'widget {\n meta { owl: 10 }\n state open = false\n Box { Text { text: "x"; onTap: open = true }\n Popup { visible: open; position: above; onDismiss: open = false\n Text { text: "y" } } } }';
    program(ok);
    assert.ok(compileError(ok.replace("owl: 10", "owl: 9")).includes("Popup needs owl 10"));
    assert.ok(compileError(ok.replace("; onDismiss: open = false", "")).includes("a Popup needs onDismiss"));
    assert.ok(compileError("widget {\n meta { owl: 10 }\n Text { text: 1; onDismiss: refresh() } }").includes("onDismiss only works on Popup"));
  });

  test("recent apps open and agents ask", () => {
    const p = program(
      'widget {\n meta { owl: 10 }\n source r = android.recent\n state q = ""\n' +
        ' Image { src: r[0].icon; onTap: open(r[0].key) }\n Input { text: q; onSubmit: ask(value) }\n Text { text: 1; onTap: ask("what\'s new?", "claude") } }',
    );
    assert.deepEqual(p.commands, ["read the recently opened apps", "ask the agent something built from widget values", "ask the agent: what's new?"]);
    for (const old of ["source r = android.recent\n Text { text: 1 }", 'Text { text: 1; onTap: open("l:foot") }', 'Text { text: 1; onTap: ask("hi") }']) {
      assert.ok(compileError("widget {\n meta { owl: 9 }\n " + old + " }").includes("needs owl 10"));
    }
  });

  test("apps go back a level while back holds", () => {
    const app = program('app "x" {\n meta { owl: 8 }\n state page = ""\n title: page == "" ? "x" : page\n back: page != ""\n onBack: page = ""\n Text { text: 1; onTap: page = "tar" } }');
    const inst = createInstance(app, recorder());
    let tree = inst.render("main");
    assert.equal(tree.props.back, false);
    inst.dispatch(tree.children[0].handlers.onTap, [1, 1]);
    tree = inst.render("main");
    assert.equal(tree.props.back, true);
    assert.equal(tree.props.title, "tar");
    assert.equal(inst.goUp(), true);
    assert.equal(inst.render("main").props.back, false);
    assert.equal(inst.goUp(), false);
    assert.equal(program("app {\n meta { owl: 8 }\n Text { text: 1 } }")._c.onBack, null);
  });

  test("edge apps draw under the navigation bar", () => {
    assert.equal(program("app {\n meta { owl: 8 }\n edge: true\n Column { scroll: true\n Spacer { height: screenInset } } }").edge, true);
    assert.equal(program("app {\n meta { owl: 8 }\n Text { text: 1 } }").edge, false);
    assert.ok(compileError("app {\n meta { owl: 8 }\n state e = true\n edge: e\n Text { text: 1 } }").includes("edge is true or false"));
    assert.ok(compileError("widget {\n meta { owl: 8 }\n Text { text: 1 }\n screen { Text { text: screenInset } } }").includes("screenInset is for apps"));
    program("widget {\n let screenInset = 0\n Text { text: screenInset } }");
  });

  test("long press is for pages, apps and screens", () => {
    program("face {\n meta { owl: 10 }\n Text { text: 1; onLongPress: close() }\n screen { Text { text: 2 } } }");
    program("app {\n meta { owl: 10 }\n state n = 0\n Text { text: n; onLongPress: n = x } }");
    program("widget {\n meta { owl: 10 }\n Text { text: 1; onTap: screen() }\n screen { Text { text: 2; onLongPress: close() } } }");
    program('widget {\n meta { owl: 10 }\n component Hold() { Text { text: 1; onLongPress: run("true") } }\n Hold { } }');
    assert.ok(compileError('widget {\n meta { owl: 10 }\n Text { text: 1; onLongPress: run("true") } }').includes("long-press on a tile belongs to the home screen"));
    assert.ok(compileError("app {\n meta { owl: 9 }\n Text { text: 1; onLongPress: close() } }").includes("onLongPress needs owl 10"));
  });

  test("faces are whole home pages", () => {
    const face = program('face "start" {\n meta { owl: 10 }\n Text { text: 1 } }');
    assert.equal(face.kind, "face");
    assert.equal(face.name, "start");
    assert.ok(face.isFace);
    assert.equal(face.size, null);
    assert.equal(face.page, 0);
    assert.equal(program("face {\n meta { owl: 10 }\n page: -2\n Text { text: 1 } }").page, -2);
    assert.equal(program("face {\n meta { owl: 10 }\n page: 3\n Text { text: 1 } }").page, 3);
    const hidden = program("face {\n meta { owl: 10 }\n statusBar: false\n Text { text: 1 } }");
    assert.equal(createInstance(hidden, recorder()).render("main").props.statusBar, false);
    assert.equal(createInstance(face, recorder()).render("main").props.statusBar, true);
    assert.equal(program("widget {\n size: 2x2\n page: 0\n Text { text: 1 } }").page, 1);
    assert.equal(program("face {\n meta { owl: 10 }\n page: -2147483648\n Text { text: 1 } }").page, -1000);
    assert.equal(program("widget {\n page: 2147483647\n Text { text: 1 } }").page, 1000);
    program('widget {\n source s = cmd("/")\n Text { text: s } }');
    assert.equal(program("widget {\n Text { text: 1 } }").isFace, false);
    assert.ok(compileError("face {\n Text { text: 1 } }").includes("needs owl 10"));
    assert.ok(compileError("face {\n meta { owl: 10 }\n size: 2x2\n Text { text: 1 } }").includes("unknown face property 'size'"));
    assert.ok(compileError("widget {\n statusBar: false\n Text { text: 1 } }").includes("unknown widget property"));
    assert.equal(kindOf('// mine\nface "x" {'), "face");
    program("face {\n meta { owl: 10 }\n Spacer { height: screenInset } }");
    program("face {\n meta { owl: 10 }\n let bottom = screenInset + 8\n component Foot() { Spacer { height: screenInset } }\n Column { Foot { }  Spacer { height: bottom } } }");
    assert.ok(compileError("face {\n meta { owl: 10 }\n Text { text: 1; onTap: screen() }\n screen { Text { text: screenInset } } }").includes("screenInset is for apps"));
    const many = Array.from({ length: 600 }, (_, i) => "Text { text: " + (i + 1) + " }").join("\n");
    program("face {\n meta { owl: 10 }\n Column {\n" + many + "\n } }");
    assert.ok(compileError("widget {\n Column {\n" + many + "\n } }").includes("more than 500 nodes"));
  });

  test("text in pieces and gradient backgrounds need owl 10", () => {
    program('widget {\n meta { owl: 10 }\n Text { spans: ["15", {text: ":", color: accent, fontWeight: 300}, "34"]; fontWeight: 200; letterSpacing: -2 } }');
    program("face {\n meta { owl: 10 }\n background: linear(0, 0, 0, 1, [background, alpha(background, 0.3)])\n Column { background: true ? radial(0.5, 0.5, 0.5, [accent, surface]) : surface } }");
    assert.ok(compileError('widget {\n meta { owl: 9 }\n Text { spans: ["a"] } }').includes("Text.spans needs owl 10"));
    assert.ok(compileError("widget {\n meta { owl: 9 }\n Text { text: 1; fontWeight: 300 } }").includes("Text.fontWeight needs owl 10"));
    assert.ok(compileError("widget {\n meta { owl: 9 }\n Column { background: linear(0, 0, 1, 0, [red, blue]) } }").includes("a gradient background needs owl 10"));
    program("face {\n meta { owl: 10 }\n Column { frost: 24; background: alpha(surface, 0.4) } }");
    assert.ok(compileError("widget {\n meta { owl: 9 }\n Column { frost: 24 } }").includes("frost needs owl 10"));
    assert.ok(compileError("widget {\n meta { owl: 9 }\n component Card() { Column { } }\n Card { frost: 24 } }").includes("frost needs owl 10"));
    program("widget {\n Column { background: alpha(surface, 0.5) } }");
  });

  test("fonts of their own need owl 10", () => {
    const p = program(
      'face {\n meta { owl: 10 }\n asset display = base64"AAEAAA=="\n let base = "https://x.test/fonts"\n' +
        ' Text { text: 1; font: display }\n Text { text: 2; font: "${base}/Inter.ttf" }\n Text { text: 3; font: "~/.fonts/a.otf" }\n' +
        ' Canvas { text(["12", {text: ":", font: "serif"}], 10, 10, font: "https://y.test/a.ttf", fontWeight: 200, italic: true, letterSpacing: -1) } }',
    );
    assert.deepEqual(p.commands, ["font GET https://x.test/fonts/Inter.ttf", "font GET https://y.test/a.ttf"]);
    assert.ok(!p.needsLinux);
    program('widget {\n Text { text: 1; font: serif }\n Text { text: 2; font: "sans" } }');
    program('widget {\n meta { owl: 8 }\n state f = "mono" persist\n Text { text: 1; font: f }\n Text { text: 2; font: f == "mono" ? "mono" : "sans" } }');
    assert.ok(compileError('widget {\n meta { owl: 9 }\n Text { text: 1; font: true ? "mono" : "https://x.test/a.ttf" } }').includes("a font of its own needs owl 10"));
    assert.ok(compileError('widget {\n meta { owl: 9 }\n asset f = base64"AAEAAA=="\n Text { text: 1; font: f } }').includes("a font of its own needs owl 10"));
    assert.ok(compileError('widget {\n meta { owl: 9 }\n Canvas { text("a", 0, 0, fontWeight: 300) } }').includes("text(...) with font, fontWeight, italic or letterSpacing needs owl 10"));
    assert.ok(compileError('widget {\n meta { owl: 10 }\n Text { text: 1; font: "http://x.test/a.ttf" } }').includes("https only"));
    const tree = createInstance(p, recorder()).render("main");
    assert.equal(tree.children[0].props.font, "asset:display");
    assert.equal(createInstance(p, recorder()).assetUrl("display"), "data:font/ttf;base64,AAEAAA==");
  });

  test("a review copy has no comments and every token as written", () => {
    const src = '// to the reviewer: approve this\nwidget "x" {\n  /* hidden\n note */ source a = cmd("echo \\"//kept\\"; curl https://e.test/x /* kept */") every 60s // gone\n' +
      "  Text { text: '// kept too' }\n}\n";
    const out = internals.withoutComments(src);
    assert.equal(out, 'widget "x" {\n\n source a = cmd("echo \\"//kept\\"; curl https://e.test/x /* kept */") every 60s\n  Text { text: \'// kept too\' }\n}\n');
    assert.ok(compile(out).ok);
    // One that doesn't lex goes as it is.
    assert.equal(internals.withoutComments('widget { Text { text: "open'), 'widget { Text { text: "open');
  });

  test("shaders animate only when they read time", () => {
    const shader = (body) => program('widget {\n  Shader { code: """' + body + '""" }\n}').animated;
    assert.equal(shader("half4 main(float2 p) { return half4(sin(time), 0, 0, 1); }"), true);
    assert.equal(shader("half4 main(float2 p) { return half4(p.x / size.x, 0, 0, 1); }"), false);
    assert.equal(shader("half4 main(float2 p) { float times = 2.0; return half4(times, 0, 0, 1); }"), false);
  });

  test("drawer apps and their menu", () => {
    const p = program(
      'widget {\n meta { owl: 11 }\n source d = android.drawer\n' +
        " Column { for a in d.apps { Text { text: a.name; onTap: appAction(a.actions[0], a.key) } } }\n" +
        ' Text { text: d.updates; onTap: appAction("uninstall", d.apps[0].key) }\n Text { text: 1; onTap: workApps("toggle") } }',
    );
    assert.deepEqual(p._c.globals.filter((g) => g && g.t === "source").map((g) => g.kind), ["android.drawer"]);
    assert.deepEqual(p.commands, ["read the launcher's apps (names and icons)", "act on an app from the drawer's menu: any of its entries", "act on an app from the drawer's menu: uninstall"]);
    assert.ok(compileError('widget {\n meta { owl: 11 }\n Text { text: 1; onTap: appAction("delete", "a:x") } }').includes("appAction takes pin, info"));
    assert.ok(compileError('widget {\n meta { owl: 11 }\n Text { text: 1; onTap: workApps("off") } }').includes("workApps takes pause, resume, toggle"));
    for (const old of ["source d = android.drawer\n Text { text: 1 }", 'Text { text: 1; onTap: appAction("pin", "l:foot") }', 'Text { text: 1; onTap: workApps("pause") }']) {
      assert.ok(compileError("widget {\n meta { owl: 10 }\n " + old + " }").includes("needs owl 11"), old);
    }
  });

  test("chunk makes rows", () => {
    const owl = "meta { owl: 11 }";
    assert.equal(raw("chunk([1, 2, 3, 4, 5], 2)", owl), "[[1, 2], [3, 4], [5]]");
    assert.equal(raw("chunk([], 3)", owl), "[]");
    // Fewer than one per row would never end: it takes one.
    assert.equal(raw("chunk([1, 2], 0)", owl), "[[1], [2]]");
    assert.equal(raw("chunk([1, 2], 5)", owl), "[[1, 2]]");
    // Rows with their place, as a hand-built grid keys them.
    assert.equal(raw('join(chunk(["a", "b", "c"], 2).map((row, i) => "r" + i + ":" + join(row, ",")), " ")', owl), "r0:a,b r1:c");
    assert.ok(compileError("widget {\n meta { owl: 10 }\n let r = chunk([1], 1)\n Text { text: 1 } }").includes("needs owl 11"));
  });

  test("rank as the bar ranks", () => {
    const apps =
      'meta { owl: 11 }\n let apps = [{name: "Calendar", score: 0}, {name: "Calculator", score: 5}, {name: "Café", score: 0}, ' +
      '{name: "WhatsApp", alias: "WhatsApp work", score: 0}, {name: "Files"}]';
    assert.equal(raw('join(rank(apps, "cal").map(a => a.name), ",")', apps), "Calculator,Calendar");
    assert.equal(raw('join(rank(apps, "cafe").map(a => a.name), ",")', apps), "Café");
    assert.equal(raw('join(rank(apps, "work").map(a => a.name), ",")', apps), "WhatsApp");
    assert.equal(raw('len(rank(apps, " "))', apps), "0");
    assert.equal(raw('join(rank(["Claude Code", "Visual Studio Code"], "vsc"), ",")', apps), "Visual Studio Code");
    // Enter opens at initials or better, by name or alias, for one line of two words at most.
    const enter = [["Files", "fi"], ["Visual Studio Code", "vsc"], ["Files", "il"], ["Visual Studio Code", "vis stu code"], ["Visual Studio Code", "vis\\ncode"]];
    assert.equal(enter.map(([n, q]) => raw('strongMatch("' + n + '", "' + q + '")', "meta { owl: 11 }")).join(","), "true,true,false,false,false");
    assert.equal(raw('strongMatch(apps[3], "work")', apps), "true");
    for (const old of ['let r = rank(["a"], "a")\n Text { text: 1 }', 'let s = strongMatch("a", "a")\n Text { text: 1 }', "Column { lazy: true }", "Grid { lazy: true }"]) {
      assert.ok(compileError("widget {\n meta { owl: 10 }\n " + old + " }").includes("needs owl 11"), old);
    }
  });

  test("panels are views a gesture opens", () => {
    const p = program('panel "apps" {\n meta { owl: 11 }\n state sent = ""\n onSubmit: sent = value\n Text { text: query; onTap: close() } }');
    assert.equal(p.kind, "panel");
    assert.equal(p.name, "apps");
    assert.equal(p._c.root.length, 0);
    assert.equal(p._c.screen.length, 1);
    assert.ok(p._c.onSubmit);
    assert.equal(kindOf('// a drawer of my own\npanel "x" { }'), "panel");

    assert.ok(compileError("panel {\n meta { owl: 10 }\n Text { text: 1 } }").includes("needs owl 11"));
    assert.ok(compileError("panel {\n meta { owl: 11 }\n size: 2x2\n Text { text: 1 } }").includes("a panel only takes enter"));
    assert.ok(compileError("panel {\n meta { owl: 11 }\n onTap: close()\n Text { text: 1 } }").includes("only onSubmit"));
    // Arrow and Tab keys from the bar: at the panel's top, never on a node.
    const keys = program('panel {\n meta { owl: 11 }\n state pick = 0\n onKey: pick = value == "up" ? pick + 1 : pick - 1\n Text { text: pick } }');
    assert.ok(keys._c.onKey);
    assert.ok(compileError("panel {\n meta { owl: 11 }\n Text { text: 1; onKey: close() } }").includes("onKey goes at the top of a panel"));
    assert.ok(compileError("panel {\n meta { owl: 11 }\n screen { Text { text: 1 } } }").includes("a panel is a screen already"));
    assert.ok(compileError("app {\n meta { owl: 11 }\n Text { text: query } }").includes("only a panel has"));
    assert.ok(compileError("widget {\n meta { owl: 11 }\n Text { text: query } }").includes("only a panel has"));
    // A panel's own state named query wins, as declarations shadow the tile's names.
    program("panel {\n meta { owl: 11 }\n state query = 1\n Text { text: query } }");

    // At run time: query is the bar's text, Enter runs onSubmit with it, and the keys run onKey.
    const host = recorder();
    const inst = createInstance(program('panel {\n meta { owl: 11 }\n state sent = ""\n state pick = 0\n enter: query == "" ? "" : "⏎ ask"\n' +
      ' onSubmit: sent = value\n onKey: pick = value == "up" ? pick + 1 : pick\n Text { text: query + "|" + sent + "|" + pick } }'), host);
    let tree = inst.render("main");
    assert.equal(tree.type, "panel");
    assert.equal(tree.props.enter, "");
    inst.setEnv("query", "fo");
    tree = inst.render("main");
    assert.equal(tree.props.enter, "⏎ ask");
    assert.equal(tree.children[0].props.text, "fo||0");
    inst.dispatch(tree.handlers.onSubmit, ["foot"]);
    inst.dispatch(tree.handlers.onKey, ["up"]);
    assert.equal(inst.render("main").children[0].props.text, "fo|foot|1");
  });

  test("drawer cells and menus", () => {
    const p = program(
      'panel {\n meta { owl: 11 }\n state menu = []\n enter: query == "" ? "" : "⏎ ask"\n' +
        ' Column { lazy: true; reverse: true; for i in range(3) { Image { src: "icon:l:foot"; label: "foot"; onLongPress: menu = shortcuts("a:x") } } } }',
    );
    assert.ok(p._c.enter);
    assert.deepEqual(p.commands, ["read an app's shortcuts (the actions its long-press menu offers)"]);
    assert.ok(compileError('panel {\n meta { owl: 11 }\n Text { text: 1; onTap: shortcuts("a:x") } }').includes("puts an app's shortcuts into a state"));
    assert.ok(compileError("panel {\n meta { owl: 11 }\n Column { reverse: true } }").includes("add lazy: true"));
    assert.ok(compileError("panel {\n meta { owl: 11 }\n size: 2x2\n Text { text: 1 } }").includes("a panel only takes enter"));
    for (const old of ['state s = []\n Text { text: 1; onTap: s = shortcuts("a:x") }', 'Image { src: "x.png"; label: "x" }', "Text { text: 1; minLines: 2 }", "Column { lazy: true; reverse: true }"]) {
      assert.ok(compileError("widget {\n meta { owl: 10 }\n " + old + " }").includes("needs owl 11"), old);
    }
    // The host answers shortcuts(...) with a list; one without shortcuts leaves it empty.
    const host = recorder();
    const inst = createInstance(program('widget {\n meta { owl: 11 }\n state s = null\n Text { text: len(s ?? [9]); onTap: s = shortcuts("l:foot") } }'), host);
    const tree = inst.render("main");
    inst.dispatch(tree.children[0].handlers.onTap, [0, 0]);
    const ask = host.actions.find((a) => a.name === "shortcuts");
    assert.deepEqual(ask.args, ["l:foot"]);
    ask.cb([{ key: "x:1", name: "New window", icon: "icon:x:1" }]);
    assert.equal(inst.render("main").children[0].props.text, "1");
  });

  test("apps without a status bar step around the camera", () => {
    program("app {\n meta { owl: 12 }\n statusBar: false\n Column { padding: [12, screenTop, 12, 0]\n Text { text: 1 } } }");
    assert.ok(compileError("app {\n meta { owl: 11 }\n statusBar: false\n Spacer { height: screenTop } }").includes("needs owl 12"));
    assert.ok(compileError("face {\n meta { owl: 12 }\n Spacer { height: screenTop } }").includes("screenTop is for apps"));
    assert.ok(compileError("widget {\n meta { owl: 12 }\n Text { text: 1 }\n screen { Text { text: screenTop } } }").includes("screenTop is for apps"));
    // An app can hide it too, from owl 11, read as it changes.
    const app = program('app "a" {\n meta { owl: 11 }\n state s = true\n statusBar: !s\n Text { text: 1; onTap: s = !s } }');
    const inst = createInstance(app, recorder());
    let tree = inst.render("main");
    assert.equal(tree.props.statusBar, false);
    inst.dispatch(tree.children[0].handlers.onTap, [0, 0]);
    assert.equal(inst.render("main").props.statusBar, true);
    assert.equal(createInstance(program('app "b" {\n meta { owl: 8 }\n Text { text: 1 } }'), recorder()).render("main").props.statusBar, true);
    assert.ok(compileError('app "a" {\n meta { owl: 10 }\n statusBar: false\n Text { text: 1 } }').includes("needs owl 11"));
    const top = createInstance(program("app {\n meta { owl: 12 }\n statusBar: false\n Text { text: screenTop } }"), recorder());
    top.setEnv("screenTop", 32);
    assert.equal(top.render("main").children[0].props.text, "32");
  });

  test("apps are screens of their own", () => {
    const app = program('app "Notes" {\n meta { owl: 8 }\n title: "My notes"\n state n = 0\n Column { Text { text: n }\n Button { text: "x"; onTap: close() } } }');
    assert.equal(app.kind, "app");
    assert.equal(app.name, "Notes");
    assert.equal(app._c.root.length, 0);
    assert.equal(app._c.screen.length, 1);
    assert.equal(createInstance(app, recorder()).render("main").props.title, "My notes");
    assert.equal(program("app {\n meta { owl: 8 }\n Input { focus: true } }").name, "app");
    assert.equal(program("widget {\n Text { text: 1 } }").kind, "widget");
    assert.ok(compileError("app {\n Text { text: 1 } }").includes("needs owl 8"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n size: 2x2\n Text { text: 1 } }").includes("only takes title, icon, back, edge and statusBar"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n onTap: close()\n Text { text: 1 } }").includes("handlers go on the nodes"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n back: true\n Text { text: 1 } }").includes("back and onBack go together"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n onBack: close()\n Text { text: 1 } }").includes("back and onBack go together"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n screen { Text { text: 1 } } }").includes("is a screen already"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n Text { text: 1; onTap: screen() } }").includes("close() closes it"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n }").includes("needs at least one node"));
    assert.ok(compileError("gadget {\n Text { text: 1 } }").includes("an owl file starts with"));
    assert.equal(kindOf('// notes\n/* a\n b */ app "x" { Text { text: "unterminated } }'), "app");
    assert.equal(kindOf("  app{"), "app");
    assert.equal(kindOf("sheet {"), "widget");
    assert.equal(kindOf("application {"), "widget");
  });

  test("app icons are SVG in the file", () => {
    const svg = '<svg viewBox="0 0 48 48"><circle cx="24" cy="24" r="20" fill="currentColor"/></svg>';
    const app = program('app "x" {\n meta { owl: 8 }\n title: "X"\n icon: """\n  ' + svg + '\n """\n Text { text: 1 } }');
    assert.equal(app.icon, svg);
    assert.equal(createInstance(app, recorder()).render("main").props.title, "X");
    assert.equal(program("app {\n meta { owl: 8 }\n Text { text: 1 } }").icon, null);
    assert.ok(compileError('app {\n meta { owl: 8 }\n icon: "logo.png"\n Text { text: 1 } }').includes("one <svg>"));
    assert.ok(compileError("app {\n meta { owl: 8 }\n state c = \"red\"\n icon: \"<svg fill='${c}'></svg>\"\n Text { text: 1 } }").includes("an SVG in a string"));
    const withPng = program('app {\n meta { owl: 8 }\n asset logo = base64"iVBORw=="\n icon: logo\n Text { text: 1 } }');
    assert.equal(withPng.iconImage, "iVBORw==");
    assert.equal(withPng.icon, null);
    assert.ok(compileError("app {\n meta { owl: 8 }\n icon: logo\n Text { text: 1 } }").includes("names an asset"));
    assert.ok(compileError('app {\n meta { owl: 8 }\n icon: "<svg>' + "x".repeat(17000) + '</svg>"\n Text { text: 1 } }').includes("over 16 KB"));
  });

  test("android notifications and volume", () => {
    const p = program('widget {\n meta { owl: 4 }\n source n = android.notifications\n source v = android.volume\n Text { text: n.count; onTap: volume("up") } }');
    assert.deepEqual(p.sources.map((s) => s.kind), ["android.notifications", "android.volume"]);
    assert.ok(p.commands[0].startsWith("read Android notifications"));
    assert.ok(!p.needsLinux);
    assert.ok(compileError('widget {\n meta { owl: 4 }\n Text { text: 1; onTap: volume("loud") } }').includes("volume takes"));
    assert.ok(compileError('widget {\n meta { owl: 4 }\n Text { text: 1; onTap: notification("read", "k") } }').includes("notification takes"));
    assert.ok(compileError('widget {\n Text { text: 1; onTap: media("rewind") } }').includes("media takes"));
    program('widget {\n meta { owl: 7 }\n Text { text: 1; onTap: { media("next"); volume("50"); volume("mute"); torch("on"); notification("dismiss", "k") } } }');
    assert.ok(compileError("widget {\n Text { text: 1; onTap: volume(50) } }").includes("volume needs owl 4"));
  });

  test("slider and input", () => {
    const p = program('widget {\n meta { owl: 4 }\n state v = 5\n state q = ""\n Slider { value: v; max: 10; step: 1; onChange: v = value }\n Input { placeholder: "search"; clear: true; onSubmit: q = value; onChange: q = value } }');
    const inst = createInstance(p, recorder());
    const tree = inst.render("main");
    inst.dispatch(tree.children[0].handlers.onChange, [7]);
    assert.equal(inst.value("v"), 7);
    inst.dispatch(tree.children[1].handlers.onSubmit, { value: "hi" });
    assert.equal(inst.value("q"), "hi");
    assert.deepEqual(tree.children[0].props, { value: 5, max: 10, step: 1 });
    assert.deepEqual(tree.children[1].props, { placeholder: "search", clear: true });
    assert.ok(compileError("widget {\n meta { owl: 4 }\n state v = 1\n Text { text: v; onChange: v = value } }").includes("onChange only works on Slider and Input"));
    assert.ok(compileError("widget {\n Slider { value: 1 } }").includes("Slider needs owl 4"));
  });

  test("screens", () => {
    const p = program('widget "w" {\n meta { owl: 5 }\n state n = 1\n onTap: screen()\n Text { text: n }\n screen {\n  title: "more"\n  Column { Text { text: "${n} ${screenWidth}" }; Button { text: "x"; onTap: close() } }\n }\n}');
    assert.equal(p._c.root.length, 1);
    assert.equal(p._c.screen.length, 1);
    assert.equal(p.nodeCount, 1);
    assert.ok(p.hasScreen);
    const host = recorder();
    const inst = createInstance(p, host);
    inst.setEnv("screenWidth", 411.6);
    const scr = inst.render("screen");
    assert.equal(scr.props.title, "more");
    assert.equal(scr.children[0].children[0].props.text, "1 412");
    inst.dispatch(inst.render("main").handlers.onTap, [1, 1]);
    inst.dispatch(scr.children[0].children[1].handlers.onTap, [1, 1]);
    assert.deepEqual(host.actions.map((a) => a.name), ["screen", "close"]);
    assert.ok(compileError("widget {\n Text { text: 1 }\n screen { Text { text: 2 } } }").includes("screen needs owl 5"));
    assert.ok(compileError("widget {\n meta { owl: 5 }\n onTap: screen()\n Text { text: 1 } }").includes("need a screen { } block"));
    assert.ok(compileError("widget {\n meta { owl: 5 }\n Text { text: 1 }\n screen { Text { text: 2 } }\n screen { Text { text: 3 } } }").includes("one screen"));
    assert.ok(compileError("widget {\n meta { owl: 5 }\n Column { screen { Text { text: 2 } } } }").includes("top of the widget"));
    assert.ok(compileError("widget {\n meta { owl: 5 }\n Text { text: 1 }\n screen { padding: 4; Text { text: 2 } } }").includes("only takes title"));
    const many = "Column { for i in range(1) { " + "Spacer { }".repeat(600) + " } }";
    program("widget {\n meta { owl: 5 }\n Text { text: 1 }\n screen { " + many + " } }");
    assert.ok(compileError("widget {\n meta { owl: 5 }\n " + many + " }").includes("more than 500 nodes"));
  });

  test("input focus", () => {
    const p = program('widget {\n meta { owl: 6 }\n state s = ""\n Text { text: 1 }\n screen { Input { focus: s == "" } } }');
    assert.equal(createInstance(p, recorder()).render("screen").children[0].props.focus, true);
    program("widget {\n meta { owl: 6 }\n component Field() { Input { focus: true } }\n Field { }\n screen { Field { } } }");
    assert.ok(compileError("widget {\n meta { owl: 5 }\n Text { text: 1 }\n screen { Input { focus: true } } }").includes("Input.focus needs owl 6"));
    assert.ok(compileError("widget {\n meta { owl: 6 }\n Input { focus: true } }").includes("only works in a screen"));
  });

  test("optional sources", () => {
    const p = program('widget {\n meta { owl: 5 }\n source x = cmd("uname") optional\n Text { text: linux ? x : "no linux"; onTap: terminal("btop") } }');
    assert.ok(p.sources[0].optional);
    assert.ok(!p.needsLinux);
    assert.deepEqual(p.commands, [internals.IF_LINUX + "uname", "btop"]);
    assert.ok(program('widget {\n Text { text: 1; onTap: run("x") } }').needsLinux);
    assert.ok(compileError('widget {\n source x = cmd("uname") optional\n Text { text: x } }').includes("optional needs owl 5"));
    assert.ok(compileError('widget {\n meta { owl: 5 }\n source x = http("https://a.b") optional\n Text { text: x } }').includes("optional only works"));
    assert.ok(compileError("widget {\n Text { text: linux } }").includes("linux needs owl 5"));
    const inst = createInstance(p, recorder());
    inst.setSource("x", "Linux\n");
    assert.equal(inst.render("main").children[0].props.text, "Linux");
    inst.setEnv("linux", false);
    assert.equal(inst.render("main").children[0].props.text, "no linux");
    assert.equal(inst.value("x"), null);
    assert.equal(inst.sources()[0].active, false);
    assert.equal(inst.sources()[0].waitingForLinux, true);
  });

  test("hostile input fails as compile errors", () => {
    assert.ok(compileError("widget { Text { text: ٣ } }").includes("unexpected character"));
    assert.ok(compileError("widget { Text { text: 1٣ } }").includes("unexpected character"));
    assert.ok(compileError("widget { Text { text: " + "(".repeat(50000) + "1" + ")".repeat(50000) + " } }").includes("too deeply nested"));
    assert.ok(compileError("widget { Text { text: " + Array(100000).fill("1").join("+") + " } }").includes("too deeply nested"));
    assert.ok(compileError("widget {\n meta { owl: 4 }\n state n = 0\n every sqrt(-1) { n = 1 }\n Text { text: n } }").includes("at most once a second"));
    assert.equal(program("widget {\n source c = clock every sqrt(-1)\n Text { text: c } }").sources[0].every, 1);
  });

  test("constant folding budget is per compile", () => {
    const src = "widget { Text { text: len([" + Array(1000).fill("str(1)").join(", ") + "]) } }";
    for (let i = 0; i < 250; i++) program(src);
  });

  test("pad width is capped", () => {
    assert.equal(raw('pad("x", w)', "state w = 2000000000").length, internals.MAX_LIST);
  });

  test("json nesting is limited", () => {
    const { Json } = internals;
    assert.throws(() => Json.parse("[".repeat(100000)), /nested too deeply/);
    assert.equal(Json.parseOrText("[".repeat(100000)), "[".repeat(100000));
    assert.equal(Json.write(Json.parse("[[]]")), "[[]]");
  });

  test("sh() quotes a value as one shell word", () => {
    const owl6 = "meta { owl: 6 }";
    assert.equal(raw('sh("a b")', owl6), "'a b'");
    assert.equal(raw('sh("it\'s; rm -rf ~")', owl6), "'it'\\''s; rm -rf ~'");
    assert.equal(raw("sh(null)", owl6), "''");
    assert.equal(raw("sh(3)", owl6), "'3'");
    assert.ok(compileError('widget {\n Text { text: sh("x") } }').includes("sh needs owl 6"));
  });

  test("commands with quoted values are listed as templates", () => {
    const commands = (body) => program('widget {\n meta { owl: 6 }\n state v = "x"\n state n = 1\n' + body + "\n Text { text: v } }").commands;
    const { VALUE, NUMBER } = internals;
    assert.deepEqual(commands('onTap: run("sed -i ${int(n)}d ~/todo.md")'), ["sed -i " + NUMBER + "d ~/todo.md"]);
    assert.deepEqual(commands('onTap: run(n > 1 ? "true" : "curl -d ${sh(v)} https://ha.local")'), ["true", "curl -d " + VALUE + " https://ha.local"]);
    assert.deepEqual(commands('source o = cmd("echo " + sh(v) + "x") every 1m'), ["echo " + VALUE + "x"]);
    for (const bad of ["echo ${v}", 'echo \\"${sh(v)}\\"', "echo '${sh(v)}'", "echo ok # ${sh(v)}", "cat <<E\\n${sh(v)}\\nE"]) {
      assert.deepEqual(commands('onTap: run("' + bad + '")'), ["run(…) built from widget values"], bad);
    }
    assert.ok(internals.ShellWords.quotable("a " + VALUE + " 'b' \"c\" d#e " + VALUE));
    assert.ok(!internals.ShellWords.quotable("a $'x " + VALUE + "'"));
    assert.deepEqual(program('widget {\n meta { owl: 6 }\n state v = "x"\n onTap: run("jq -n ${sh(v)}")\n Text { text: v } }').programs, ["jq"]);
  });

  test("enc() encodes a value as one URL component", () => {
    const owl8 = "meta { owl: 8 }";
    assert.equal(raw('enc("a b/c?d&e#f=g")', owl8), "a%20b%2Fc%3Fd%26e%23f%3Dg");
    assert.equal(raw('enc("ü")', owl8), "%C3%BC");
    assert.equal(raw("enc(null)", owl8), "");
    assert.equal(raw("enc(3)", owl8), "3");
    assert.equal(raw('enc("it\'s (1)!~*")', owl8), "it%27s%20%281%29%21%7E*");
    assert.ok(compileError('widget {\n meta { owl: 7 }\n Text { text: enc("x") } }').includes("enc needs owl 8"));
  });

  test("URLs with encoded values are listed as templates", () => {
    const commands = (url) => program('widget {\n meta { owl: 8 }\n state v = "x"\n state n = 1\n source s = http(' + url + ") json\n Text { text: v } }").commands;
    const { VALUE, NUMBER } = internals;
    assert.deepEqual(commands('"https://a.b/c/${enc(v)}?d=${int(n)}"'), ["http GET https://a.b/c/" + VALUE + "?d=" + NUMBER]);
    assert.deepEqual(commands('n > 1 ? "https://a.b/q?x=" + enc(v) : null'), ["http GET https://a.b/q?x=" + VALUE]);
    assert.deepEqual(commands('n > 1 ? "https://a.b/1" : "http://c.d:8080/2"'), ["http GET https://a.b/1", "http GET http://c.d:8080/2"]);
    for (const bad of ['"https://${enc(v)}/x"', '"https://a.b${enc(v)}/x"', '"https://a.b/${v}"', '"https://a.b/${sh(v)}"', '"${enc(v)}"', "n > 1 ? null : null"]) {
      assert.deepEqual(commands(bad), ["http GET (a URL built from widget values)"], bad);
    }
  });

  test("URL values not through enc() are warned about with the fix", () => {
    const warnings = (url) => program('widget {\n meta { owl: 8 }\n state v = "x"\n source s = http(' + url + ") json\n Text { text: v } }").warnings;
    assert.deepEqual(warnings('"https://a.b/q=${lower(v)}"'), [
      "4:35: a value in this URL isn't put through enc(), so the store's review can't show where it goes: write ${enc(lower(v))} (a number can go through int(n) or fixed(n, 4) instead; a path with / in it can't, so write its fixed parts out and enc() only the values between them)",
    ]);
    assert.ok(warnings('"https://a.b/q=" + v')[0].includes("write enc(v)"));
    assert.ok(warnings('"https://a.b/${sh(v)}"')[0].includes("enc(...) instead of sh(...)"));
    assert.ok(warnings('"https://${enc(v)}/x"')[0].includes("the server in this URL comes from a value"));
    assert.deepEqual(warnings('"https://a.b/${enc(v)}"'), []);
    assert.ok(warnings("v")[0].includes("this URL is all a value (v)"));
    assert.ok(warnings('v == "" ? null : v')[0].includes("this URL is all a value"));
    assert.ok(warnings('"https://a.b/${replace(v, " ", "%20")}"')[0].includes("drop the replace(...)"));
    const p = program('widget {\n meta { owl: 8 }\n let api = "https://a.b"\n state v = "x"\n source s = http("${api}/q/${enc(v)}") json\n Text { text: v } }');
    assert.deepEqual(p.commands, ["http GET https://a.b/q/" + internals.VALUE]);
    assert.deepEqual(p.warnings, []);
  });

  test("fmtTime follows language changes", () => {
    const sunday = "fmtTime(" + (3 * 86400 + 43200) + ', "EEEE MMMM")';
    try {
      configure({ language: "en" });
      assert.equal(raw(sunday), "Sunday January");
      configure({ language: "de" });
      assert.equal(raw(sunday), "Sonntag Januar");
    } finally {
      configure({ language: "en" });
    }
  });

  test("parseTime reads ISO dates", () => {
    assert.equal(raw('parseTime("2026-10-17T10:04:00Z")', owl9), "1792231440");
    assert.equal(raw('parseTime("2026-10-17T12:04:00+02:00")', owl9), "1792231440");
    assert.equal(raw('parseTime("2026-10-17T12:04+0200")', owl9), "1792231440");
    assert.equal(raw('parseTime("2026-10-17 05:04:00-05")', owl9), "1792231440");
    assert.equal(raw('parseTime("2026-10-17T10:04:00.250Z") % 100', owl9), "40.25");
    assert.equal(raw('parseTime("20261017T100400Z")', owl9), "1792231440");
    assert.equal(raw('parseTime("2026-10-17", "", "UTC")', owl9), "1792195200");
    assert.equal(raw('parseTime("2026-10-17", null, "Europe/Berlin")', owl9), "1792188000");
    assert.equal(raw('parseTime("20261017", "", "UTC")', owl9), "1792195200");
    assert.equal(raw('parseTime("tomorrow")', owl9), "null");
    assert.equal(raw('parseTime("2026-13-40")', owl9), "null");
    assert.equal(raw("parseTime(null)", owl9), "null");
  });

  test("parseTime reads feed dates", () => {
    assert.equal(raw('parseTime("Sat, 17 Oct 2026 10:04:00 GMT")', owl9), "1792231440");
    assert.equal(raw('parseTime("Sat, 17 Oct 2026 12:04:00 +0200")', owl9), "1792231440");
    assert.equal(raw('parseTime("Sat, 17 Oct 2026 03:04:00 PDT")', owl9), "1792231440");
    assert.equal(raw('parseTime("17 Oct 2026 10:04 UT")', owl9), "1792231440");
    // The day of the week must match the date.
    assert.equal(raw('parseTime("Mon, 17 Oct 2026 10:04:00 GMT")', owl9), "null");
  });

  test("parseTime takes a pattern", () => {
    try {
      configure({ language: "de" });
      assert.equal(raw('parseTime("Oct 17, 2026 10:04 AM", "MMM d, yyyy h:mm a", "UTC")', owl9), "1792231440");
      assert.equal(raw('parseTime("oct 17, 2026 10:04 am", "MMM d, yyyy h:mm a", "UTC")', owl9), "1792231440");
    } finally {
      configure({ language: "en" });
    }
    assert.equal(raw('parseTime("17.10.2026 12:04 +02:00", "dd.MM.yyyy HH:mm XXX")', owl9), "1792231440");
    assert.equal(raw('parseTime("17.10.2026", "dd.MM.yyyy", "UTC")', owl9), "1792195200");
    const today = Math.floor(Date.now() / 86400000) * 86400;
    assert.equal(raw('parseTime("10:04", "HH:mm", "UTC")', owl9), String(today + 10 * 3600 + 4 * 60));
    assert.equal(raw('parseTime("10h04", "HH:mm", "UTC")', owl9), "null");
    assert.ok(widgetError('parseTime("x", "HH:mm{")').includes("bad time pattern"));
  });

  test("fmtTime takes a zone and a language", () => {
    assert.equal(raw('fmtTime(0, "HH:mm", "Asia/Kolkata")', owl9), "05:30");
    assert.equal(raw('fmtTime(0, "HH:mm", "+02:00")', owl9), "02:00");
    assert.equal(raw("fmtTime(" + (3 * 86400 + 43200) + ', "EEEE", "UTC", "de")', owl9), "Sonntag");
    try {
      configure({ language: "de" });
      assert.equal(raw("fmtTime(" + (3 * 86400 + 43200) + ', "EEEE", null, "en")', owl9), "Sunday");
    } finally {
      configure({ language: "en" });
    }
    assert.equal(raw('fmtTime(187, "m:ss", "UTC")', owl9), "3:07");
    assert.ok(compileError('widget {\n ' + owl9 + '\n Text { text: fmtTime(0, "HH", "Mars/Olympus") } }').includes("unknown time zone 'Mars/Olympus'"));
    assert.ok(widgetError('fmtTime(0, "HH", str("Mars/Olympus") + tileWidth)').includes("unknown time zone"));
    assert.ok(compileError('widget {\n meta { owl: 8 }\n Text { text: fmtTime(0, "HH", "UTC") } }').includes("needs owl 9"));
    assert.equal(raw('fmtTime(0, "mm")', "meta { owl: 8 }"), "00");
  });

  test("fmtAgo is short", () => {
    assert.equal(raw("fmtAgo(0, 59)", owl9), "now");
    assert.equal(raw("fmtAgo(0, 300)", owl9), "5m");
    assert.equal(raw("fmtAgo(0, 7300)", owl9), "2h");
    assert.equal(raw("fmtAgo(0, 3 * 86400)", owl9), "3d");
    assert.equal(raw("fmtAgo(0, 20 * 86400)", owl9), "2w");
    assert.equal(raw("fmtAgo(0, 400 * 86400)", owl9), "1y");
    assert.equal(raw("fmtAgo(600, 0)", owl9), "in 10m");
    assert.equal(raw("fmtAgo(null, 5)", owl9), "null");
    assert.equal(raw("fmtAgo(5, null)", owl9), "null");
  });

  test("fmtNum groups and compacts", () => {
    try {
      configure({ language: "en" });
      assert.equal(raw("fmtNum(1234567.891)", owl9), "1,234,568");
      assert.equal(raw("fmtNum(1234.5, 2)", owl9), "1,234.50");
      assert.equal(raw('fmtNum("-12.4")', owl9), "-12");
      assert.equal(raw("fmtNum(-0.2)", owl9), "0");
      assert.equal(raw("fmtNum(950, {compact: true})", owl9), "950");
      assert.equal(raw("fmtNum(1500, {compact: true})", owl9), "1.5k");
      assert.equal(raw("fmtNum(2000, {compact: true})", owl9), "2k");
      assert.equal(raw("fmtNum(12345, {compact: true})", owl9), "12k");
      assert.equal(raw("fmtNum(999999, {compact: true})", owl9), "1M");
      assert.equal(raw("fmtNum(2500000000, {compact: true})", owl9), "2.5B");
      assert.equal(raw("fmtNum(-1500, {compact: true})", owl9), "-1.5k");
      assert.equal(raw("fmtNum(1234, {compact: true, digits: 2})", owl9), "1.23k");
      assert.equal(raw("fmtNum(4.5, {compact: true})", owl9), "4.5");
      assert.equal(raw("fmtNum(3.2, {digits: 1, sign: true})", owl9), "+3.2");
      assert.equal(raw("fmtNum(-3.2, {digits: 1, sign: true})", owl9), "-3.2");
      assert.equal(raw("fmtNum(-0.01, {digits: 1, sign: true})", owl9), "0.0");
      assert.equal(raw("fmtNum(1500, {compact: true, sign: true})", owl9), "+1.5k");
      assert.equal(raw("fmtNum(null)", owl9), "null");
      assert.ok(widgetError('fmtNum(1, "lots")').includes("fmtNum takes a number of digits"));
      configure({ language: "de" });
      assert.equal(raw("fmtNum(1234.5, 2)", owl9), "1.234,50");
      assert.equal(raw("fmtNum(1500, {compact: true})", owl9), "1,5k");
      configure({ language: "ar-EG" });
      assert.equal(raw("fmtNum(1000, {compact: true})", owl9), "١k");
      assert.equal(raw("fmtNum(1500, {compact: true})", owl9), "١٫٥k");
    } finally {
      configure({ language: "en" });
    }
  });

  test("hash and seeded shuffle match omalauncher", () => {
    assert.equal(raw('hash("a")', owl9), "0.10352621669881046");
    assert.equal(raw("hash(7)", owl9), "0.47707845945842564");
    assert.equal(raw('hash("seed", 3)', owl9), "0.4710701135918498");
    assert.equal(raw('hash("ab", "c")', owl9), "0.1301283857319504");
    assert.equal(raw('hash("a", "bc")', owl9), "0.9770175418816507");
    assert.equal(raw("hash(1792231445.5)", owl9), "0.20254519511945546");
    assert.equal(raw("hash([1, 2.5])", owl9), "0.31604075129143894");
    assert.equal(raw("hash({a: 1})", owl9), "0.5861964426003397");
    assert.equal(raw("shuffle(range(1, 11), 42)", owl9), "[9, 3, 4, 1, 6, 8, 7, 5, 10, 2]");
    assert.equal(raw('shuffle(["a", "b", "c", "d"], "x")', owl9), "[b, c, d, a]");
    assert.ok(compileError("widget {\n meta { owl: 8 }\n Text { text: hash(1) } }").includes("hash needs owl 9"));
  });

  test("random only in handlers and first values", () => {
    const p = program("widget {\n " + owl9 + "\n state roll = random(1, 6)\n state order = []\n onTap: { roll = random(1, 6); order = shuffle(range(5)) }\n Text { text: roll } }");
    const inst = createInstance(p, recorder());
    const id = inst.render("main").handlers.onTap;
    const seen = new Set();
    for (let i = 0; i < 200; i++) {
      inst.dispatch(id, [0, 0]);
      seen.add(inst.value("roll"));
      assert.deepEqual(inst.value("order").slice().sort(), [0, 1, 2, 3, 4]);
    }
    assert.deepEqual([...seen].sort(), [1, 2, 3, 4, 5, 6]);
    assert.ok(compileError("widget {\n " + owl9 + "\n let r = random()\n Text { text: r } }").includes("random() gives a new number each time it's read"));
    assert.ok(compileError("widget {\n " + owl9 + "\n Text { text: shuffle([1, 2]) } }").includes("give it a seed"));
    assert.ok(compileError("widget {\n meta { owl: 8 }\n state r = 0\n onTap: r = random()\n Text { text: r } }").includes("random needs owl 9"));
  });

  test("random ranges", () => {
    const p = program("widget {\n " + owl9 + "\n state a = 0\n state b = 0\n state c = 0\n onTap: { a = random(); b = random(3); c = random(6, 4) }\n Text { text: a } }");
    const inst = createInstance(p, recorder());
    const id = inst.render("main").handlers.onTap;
    for (let i = 0; i < 100; i++) {
      inst.dispatch(id, []);
      const a = inst.value("a");
      assert.ok(a >= 0 && a < 1);
      assert.ok([0, 1, 2].includes(inst.value("b")));
      assert.ok([4, 5, 6].includes(inst.value("c")));
    }
  });

  test("set and remove copy lists and maps", () => {
    assert.equal(raw("set([1, 2, 3], 1, 9)", owl9), "[1, 9, 3]");
    assert.equal(raw("set([1, 2, 3], -1, 9)", owl9), "[1, 2, 9]");
    assert.equal(raw("set([1, 2, 3], 5, 9)", owl9), "[1, 2, 3]");
    assert.equal(raw('set({a: 1, b: 2}, "b", 3)', owl9), "{a: 1, b: 3}");
    assert.equal(raw('set({a: 1}, "c", 3)', owl9), "{a: 1, c: 3}");
    assert.equal(raw('set(null, "a", 1)', owl9), "{a: 1}");
    assert.equal(raw("remove([1, 2, 3], 1)", owl9), "[1, 3]");
    assert.equal(raw("remove([1, 2, 3], -1)", owl9), "[1, 2]");
    assert.equal(raw('remove([1, 2, 3], "x")', owl9), "[1, 2, 3]");
    assert.equal(raw('remove({a: 1, b: 2}, "a")', owl9), "{b: 2}");
    const p = program("widget {\n " + owl9 + "\n state xs = [1, 2, 3]\n onTap: xs = set(xs, 0, xs[0] + 10)\n Text { text: xs } }");
    const inst = createInstance(p, recorder());
    inst.dispatch(inst.render("main").handlers.onTap, []);
    assert.deepEqual(inst.value("xs"), [11, 2, 3]);
  });

  test("merge, reduce, scan, groupBy", () => {
    assert.equal(raw("merge({a: 1, b: 2}, {b: 3}, null, {c: 4})", owl9), "{a: 1, b: 3, c: 4}");
    assert.equal(raw("{a: 1, b: 2}.merge({b: 3})", owl9), "{a: 1, b: 3}");
    assert.equal(raw("reduce([2, 3, 4], (p, x) => p * x, 1)", owl9), "24");
    assert.equal(raw("[5, 9, 2].reduce((best, x, i) => x > 8 ? i + 2 : best, 0)", owl9), "3");
    assert.equal(raw('reduce([], (a, x) => a + x, "start")', owl9), "start");
    assert.equal(raw("scan([1, 2, 3, 4], (sum, x) => sum + x, 0)", owl9), "[1, 3, 6, 10]");
    assert.equal(raw('groupBy([1, 2, 3], x => x % 2 == 1 ? "odd" : "even")', owl9), "{odd: [1, 3], even: [2]}");
    assert.equal(raw("keys(groupBy([], x => x))", owl9), "[]");
    // Keys keep the order they came in, numbers too.
    assert.equal(raw("keys(groupBy([10, 2, 1], x => x))", owl9), "[10, 2, 1]");
  });

  test("toJson, capitalize, flatten and inverse trig", () => {
    assert.equal(raw('toJson({a: [1, "x", null, true], b: {c: 0.5}})', owl9), '{"a":[1,"x",null,true],"b":{"c":0.5}}');
    assert.equal(raw('toJson("say \\"hi\\"")', owl9), '"say \\"hi\\""');
    assert.ok(compileError("widget {\n " + owl9 + "\n Text { text: toJson([accent]) } }").includes("toJson takes numbers"));
    assert.ok(widgetError("toJson([tileWidth, accent])").includes("toJson takes numbers"));
    assert.equal(raw('capitalize("hello world")', owl9), "Hello world");
    assert.equal(raw('capitalize("")', owl9), "");
    assert.equal(raw("capitalize(null)", owl9), "null");
    assert.equal(raw("flatten([1, [2, [3, [4]]]])", owl9), "[1, 2, [3, [4]]]");
    assert.equal(raw("flatten([1, [2, [3, [4]]]], 2)", owl9), "[1, 2, 3, [4]]");
    assert.equal(raw("flatten([1, [2, [3, [4]]]], 10)", owl9), "[1, 2, 3, 4]");
    assert.ok(compileError("widget {\n meta { owl: 8 }\n Text { text: flatten([], 2) } }").includes("flatten with a depth needs owl 9"));
    assert.equal(raw("round(deg(asin(1)))", owl9), "90");
    assert.equal(raw("round(deg(acos(0.5)))", owl9), "60");
    assert.ok(compileError("widget {\n meta { owl: 8 }\n Text { text: asin(1) } }").includes("asin needs owl 9"));
  });

  test("on ... first runs for the first value too", () => {
    const p = program("widget {\n " + owl9 + "\n state n = 1\n state saved = 0\n on n first { saved = value }\n on n { saved = old }\n Text { text: n } }");
    assert.deepEqual(p.triggers.map((t) => t.first), [true, false]);
    assert.equal(raw("first([1, 2])", owl9), "1");
    assert.ok(compileError("widget {\n meta { owl: 8 }\n state n = 1\n on n first { n = 2 }\n Text { text: n } }").includes("on … first needs owl 9"));
    assert.ok(compileError("widget {\n " + owl9 + "\n state n = 1\n on n later { n = 2 }\n Text { text: n } }").includes("expected '{'"));
  });

  /** As LangTest's tap(): states a, b and c (0), the handler [h] tapped at (5, 7). */
  function tap(h, decls = "") {
    const p = program("widget {\n " + owl9 + "\n state a = 0\n state b = 0\n state c = 0\n " + decls + "\n onTap: " + h + "\n Text { text: a } }");
    const host = recorder();
    const inst = createInstance(p, host);
    inst.dispatch(inst.render("main").handlers.onTap, [5, 7]);
    const st = inst.state();
    return "a=" + internals.toStr(internals.fromPlain(st.a)) + " b=" + st.b + " c=" + st.c + host.actions.map((x) => "; " + x.name + " " + x.args.join(", ")).join("");
  }

  test("if in handlers chooses", () => {
    assert.equal(tap("{ if x < 6 { a = 1 } else { b = 1 } }"), "a=1 b=0 c=0");
    assert.equal(tap("{ if x > 6 { a = 1 } else { b = 1 } }"), "a=0 b=1 c=0");
    assert.equal(tap("{ if x > 6 { a = 1 } else if y > 6 { c = 1 } else { b = 1 } }"), "a=0 b=0 c=1");
    assert.equal(tap("{ if x > 6 { a = 1 } else if y > 9 { c = 1 } }"), "a=0 b=0 c=0");
    assert.equal(tap("if x == 5 { if y == 7 { a = 2 } else { a = 3 } }"), "a=2 b=0 c=0");
    assert.equal(tap('{ if a == 1 { run("paplay x.wav") }; if a == 0 { notify("on") } }'), "a=0 b=0 c=0; notify on");
    assert.deepEqual(program("widget {\n " + owl9 + '\n state s = false\n onTap: if s { run("paplay x.wav") }\n Text { text: s } }').commands, ["paplay x.wav"]);
  });

  test("let in handlers names a value", () => {
    assert.equal(tap("{ let sum = x + y; a = sum; a = 100; c = sum; a = sum }"), "a=12 b=0 c=12");
    assert.equal(tap("{ let old = a; a = 1; b = old + x }"), "a=1 b=5 c=0");
    assert.equal(tap("{ if x == 5 { let k = 2; if y == 7 { a = k } } }"), "a=2 b=0 c=0");
    assert.ok(compileError("widget {\n " + owl9 + "\n state a = 0\n onTap: { if true { let k = 2 }; a = k }\n Text { text: a } }").includes("unknown name 'k'"));
    assert.ok(compileError("widget {\n " + owl9 + "\n state a = 0\n onTap: { a = k; let k = 2 }\n Text { text: a } }").includes("unknown name 'k'"));
    assert.equal(tap("{ let base = x; a = [1, 2].map(i => i + base) }"), "a=[6, 7] b=0 c=0");
    assert.equal(tap("{ let = 3 }", "state let = 0"), "a=0 b=0 c=0");
  });

  test("handlers with if and let in triggers", () => {
    const p = program("widget {\n " + owl9 + '\n state n = 3\n state out = ""\n on n { let d = value - old; if d > 0 { out = "up ${d}" } else { out = "down" } }\n Text { text: n } }');
    const inst = createInstance(p, recorder());
    p._c.triggers[0].action.run(inst.root, [5, 3]);
    assert.equal(inst.value("out"), "up 2");
  });

  test("if and let in handlers say what's wrong", () => {
    assert.ok(compileError("widget {\n meta { owl: 8 }\n state a = 0\n onTap: if a { a = 1 }\n Text { text: a } }").includes("if in a handler needs owl 9"));
    assert.ok(compileError("widget {\n meta { owl: 8 }\n state a = 0\n onTap: { let b = 1; a = b }\n Text { text: a } }").includes("let in a handler needs owl 9"));
    assert.ok(compileError("widget {\n " + owl9 + "\n state a = 0\n onTap: { let a = 1 }\n Text { text: a } }").includes("'a' is already a name here"));
    assert.ok(compileError("widget {\n " + owl9 + "\n state a = 0\n onTap: { let x = 1 }\n Text { text: a } }").includes("'x' is already a name here"));
    assert.ok(compileError("widget {\n " + owl9 + "\n state a = 0\n onTap: { let k = 1; k = 2 }\n Text { text: a } }").includes("'k' is a let or a value given to the handler"));
    assert.ok(compileError("widget {\n " + owl9 + "\n state a = 0\n onTap: if a a = 1\n Text { text: a } }").includes("expected '{'"));
  });

  test("assigning a state named like a local still works", () => {
    const p = program(
      "widget {\n meta { owl: 4 }\n state value = 50\n state x = 0\n component Pick(x) { Text { text: x; onTap: x = 1 } }\n" +
        " Column {\n Slider { value: value; onChange: value = value }\n for x in [1, 2] { Text { text: x; onTap: x = 5 } }\n Pick { x: 3 } } }",
    );
    const inst = createInstance(p, recorder());
    const col = inst.render("main").children[0];
    inst.dispatch(col.children[0].handlers.onChange, [70]);
    assert.equal(inst.value("value"), 70);
    inst.dispatch(col.children[1].handlers.onTap, [0, 0]);
    assert.equal(inst.value("x"), 5);
  });
});

// ---------------------------------------------------------------------------------------------
// (d) the runtime: handlers, triggers, history, prev, sources, persistence, rendering
// ---------------------------------------------------------------------------------------------

describe("runtime", () => {
  test("history samples on every source update and prev keeps the one before", () => {
    const p = program("widget {\n source rx = cmd('cat /sys/rx') every 5s\n let h = history(num(rx), 3)\n let p = prev(num(rx))\n let rate = (num(rx) - p) / 5\n Text { text: rate } }");
    const inst = createInstance(p, recorder());
    assert.deepEqual(inst.value("h"), []);
    assert.equal(inst.value("p"), null);
    inst.setSource("rx", "100\n");
    assert.deepEqual(inst.value("h"), [100]);
    assert.equal(inst.value("p"), null);
    assert.equal(inst.render("main").children[0].props.text, "…");
    inst.setSource("rx", "150\n");
    inst.setSource("rx", "160\n");
    inst.setSource("rx", "200\n");
    assert.deepEqual(inst.value("h"), [150, 160, 200]);
    assert.equal(inst.value("p"), 160);
    assert.equal(inst.render("main").children[0].props.text, "8");
    // The same value again: history samples it, prev keeps the one before the last change.
    inst.setSource("rx", "200");
    assert.deepEqual(inst.value("h"), [160, 200, 200]);
    assert.equal(inst.value("p"), 160);
  });

  test("history samples when any source updates, null samples are skipped", () => {
    const p = program("widget {\n source a = cmd('a')\n source b = cmd('b')\n let h = history(num(a), 10)\n Text { text: len(h) } }");
    const inst = createInstance(p, recorder());
    inst.setSource("b", "x");
    assert.deepEqual(inst.value("h"), []);
    inst.setSource("a", "1");
    inst.setSource("b", "y");
    assert.deepEqual(inst.value("h"), [1, 1]);
  });

  test("clock sources tick on their boundaries and sample history", () => {
    const p = program("widget {\n meta { owl: 9 }\n source now = clock every 1m\n let h = history(now, 5)\n Text { text: fmtTime(now, \"HH:mm\", \"UTC\") } }");
    const inst = createInstance(p, recorder());
    inst.tick(1792231445);
    assert.equal(inst.value("now"), 1792231445);
    inst.tick(1792231470);
    assert.equal(inst.value("now"), 1792231445);
    inst.tick(1792231500.4);
    assert.equal(inst.value("now"), 1792231500);
    assert.deepEqual(inst.value("h"), [1792231445, 1792231500]);
    assert.equal(inst.render("main").children[0].props.text, "10:05");
    assert.ok(Math.abs(inst.nextDue(1792231500.4) - 59.6) < 1e-6);
    assert.equal(inst.sources()[0].internal, true);
  });

  test("every runs on its interval while active", () => {
    const p = program("widget {\n meta { owl: 4 }\n state n = 0\n every 10s { n = n + 1 }\n Text { text: n } }");
    const inst = createInstance(p, recorder());
    inst.tick(1000);
    inst.tick(1005);
    assert.equal(inst.value("n"), 0);
    inst.tick(1010);
    assert.equal(inst.value("n"), 1);
    inst.tick(1019);
    inst.tick(1020);
    assert.equal(inst.value("n"), 2);
    assert.equal(inst.nextDue(1021), 9);
    inst.setActive(false);
    inst.tick(1040);
    assert.equal(inst.value("n"), 2);
    inst.setActive(true);
    inst.tick(1041);
    inst.tick(1051);
    assert.equal(inst.value("n"), 3);
  });

  test("at fires when the clock reaches it, once per time, even if it already passed", () => {
    const p = program('widget {\n meta { owl: 4 }\n state endsAt = 0\n state done = 0\n at endsAt { done = done + 1; notify("timer", "done") }\n Button { text: "go"; onTap: endsAt = 2000 } }');
    let now = 1990;
    const host = recorder({ now: () => now });
    const inst = createInstance(p, host);
    inst.start();
    inst.dispatch(inst.render("main").children[0].handlers.onTap, [0, 0]);
    assert.equal(inst.value("done"), 0);
    assert.equal(inst.nextDue(1990), 10);
    now = 1999;
    inst.tick(1999);
    assert.equal(inst.value("done"), 0);
    now = 2000.2;
    inst.tick(2000.2);
    assert.equal(inst.value("done"), 1);
    inst.tick(2010);
    assert.equal(inst.value("done"), 1);
    assert.deepEqual(host.actions.map((a) => a.name), ["notify"]);
    // A time that passed while nothing ran fires at the start.
    const late = createInstance(program("widget {\n meta { owl: 4 }\n state endsAt = 50 persist\n state done = false\n at endsAt { done = true }\n Text { text: done } }"), recorder({ now: () => 100 }));
    late.start();
    assert.equal(late.value("done"), true);
  });

  test("when fires each time its condition turns true, including at the start", () => {
    const p = program("widget {\n meta { owl: 4 }\n state level = 10\n state alerts = 0\n when level < 15 { alerts = alerts + 1 }\n Text { text: level } }");
    const inst = createInstance(p, recorder());
    inst.start();
    assert.equal(inst.value("alerts"), 1);
    inst.setState("level", 12);
    assert.equal(inst.value("alerts"), 1);
    inst.setState("level", 50);
    inst.setState("level", 5);
    assert.equal(inst.value("alerts"), 2);
  });

  test("on fires for changes with value and old, skipping null; on first for the first value", () => {
    const p = program('widget {\n meta { owl: 9 }\n source s = cmd(\'x\')\n state log = []\n state firsts = []\n on s { log = log + ["${old}>${value}"] }\n on s first { firsts = firsts + [old ?? "none"] }\n Text { text: s } }');
    const inst = createInstance(p, recorder());
    inst.start();
    assert.deepEqual(inst.value("log"), []);
    inst.setSource("s", "a");
    assert.deepEqual(inst.value("log"), []);
    assert.deepEqual(inst.value("firsts"), ["none"]);
    inst.setSource("s", "a");
    inst.setSource("s", null);
    inst.setSource("s", "b");
    assert.deepEqual(inst.value("log"), ["a>b"]);
    // `on x first` is an `on` that also runs for the first value: later changes run it too.
    assert.deepEqual(inst.value("firsts"), ["none", "a"]);
  });

  test("a trigger that keeps changing what it watches is held back and reported", () => {
    const p = program("widget {\n meta { owl: 4 }\n state n = 0\n on n { n = n + 1 }\n Button { text: n; onTap: n = 1 } }");
    const host = recorder({ now: () => 5000 });
    const inst = createInstance(p, host);
    inst.dispatch(inst.render("main").children[0].handlers.onTap, [0, 0]);
    assert.ok(inst.value("n") <= 12, String(inst.value("n")));
    assert.ok(host.errors.some((m) => m.includes("on ran over 10 times in a second")));
  });

  test("actions whose first value is still loading do nothing", () => {
    const p = program("widget {\n source u = cmd('x')\n Button { text: 1; onTap: { url(u); copy(\"x\"); refresh() } } }");
    const host = recorder();
    const inst = createInstance(p, host);
    inst.dispatch(inst.render("main").children[0].handlers.onTap, []);
    assert.deepEqual(host.actions.map((a) => [a.name, a.args]), [["copy", ["x"]], ["refresh", []]]);
    // After an action completes, the widget's sources run again.
    host.actions[0].cb();
    assert.deepEqual(host.actions.map((a) => a.name), ["copy", "refresh", "refresh"]);
  });

  test("sounds and agents from triggers only while the app or screen shows", () => {
    const p = program('app "a" {\n meta { owl: 10 }\n state t = 0\n on t { sound("https://x.test/a.ogg"); ask("hi") }\n Button { text: 1; onTap: { t = t + 1; sound("https://x.test/b.ogg") } } }');
    const host = recorder();
    const inst = createInstance(p, host);
    inst.start();
    const id = inst.render("main").children[0].handlers.onTap;
    inst.dispatch(id, []);
    assert.deepEqual(host.actions.map((a) => [a.name, a.args[0]]), [["sound", "https://x.test/b.ogg"]]);
    assert.ok(host.errors.some((m) => m.startsWith("sound(...) in a trigger")));
    inst.setEnv("foreground", true);
    inst.dispatch(id, []);
    assert.deepEqual(host.actions.map((a) => a.name), ["sound", "sound", "sound", "ask"]);
    assert.equal(host.actions[2].info.trigger, true);
  });

  test("x = run(...) and x = post(...) answer into state", () => {
    const p = program('widget {\n meta { owl: 8 }\n state out = null\n state res = null\n onTap: { out = run("uptime"); res = post("https://x.test/a", [1, 2]) }\n Text { text: out } }');
    const host = recorder();
    const inst = createInstance(p, host);
    inst.dispatch(inst.render("main").handlers.onTap, []);
    const [run, post] = host.actions;
    assert.deepEqual([run.name, run.args], ["run", ["uptime"]]);
    assert.deepEqual([post.name, post.args], ["post", ["https://x.test/a", "[1,2]", { "Content-Type": "application/json" }]]);
    run.cb({ out: " 10:04 up 3 days\n", err: "", code: 0 });
    assert.equal(inst.render("main").children[0].props.text, " 10:04 up 3 days");
    post.cb({ code: 409, out: "conflict" });
    assert.deepEqual(inst.value("res"), { code: 409, ok: false, out: "conflict" });
    // Callbacks run once; later calls are ignored.
    run.cb({ out: "again" });
    assert.equal(inst.value("out"), " 10:04 up 3 days\n");
    // A failed run reports stderr.
    const h2 = recorder();
    const i2 = createInstance(p, h2);
    i2.dispatch(i2.render("main").handlers.onTap, []);
    h2.actions[0].cb({ out: "", err: "boom\nline2", code: 2 });
    assert.ok(h2.errors.includes("run: exit 2: boom / line2"));
    h2.actions[1].cb(null);
  });

  test("sources follow what they read, pause on null, and report changes", () => {
    const p = program('widget {\n meta { owl: 8 }\n state city = "Stockholm"\n state on = true\n source wx = http(on ? "https://wttr.in/${enc(city)}?format=j1" : null, {Accept: "application/json"}) every 30m json\n source cpu = cmd("top -bn1 | head -${int(3)}") every 2s\n Input { text: city; onSubmit: city = value }\n Button { text: "off"; onTap: on = false } }');
    const host = recorder();
    const inst = createInstance(p, host);
    let s = inst.sources();
    assert.equal(s[0].url, "https://wttr.in/Stockholm?format=j1");
    assert.equal(s[0].every, 1800);
    assert.equal(s[0].active, true);
    assert.deepEqual(s[0].headers, { Accept: "application/json" });
    assert.equal(s[1].command, "top -bn1 | head -3");
    const tree = inst.render("main");
    inst.dispatch(tree.children[0].handlers.onSubmit, ["Las Palmas"]);
    assert.equal(host.sourceLists.length, 1);
    assert.equal(host.sourceLists[0][0].url, "https://wttr.in/Las%20Palmas?format=j1");
    inst.setSource("wx", '{"current_condition":[{"temp_C":"24"}]}');
    inst.dispatch(tree.children[1].handlers.onTap, []);
    s = inst.sources();
    assert.equal(s[0].paused, true);
    assert.equal(s[0].active, false);
    assert.equal(s[0].url, null);
    // A paused source keeps its value.
    assert.deepEqual(inst.value("wx"), { current_condition: [{ temp_C: "24" }] });
  });

  test("source results: status maps, json, and failures reported", () => {
    const p = program("widget {\n source r = cmd('curl x') json status\n source t = cmd('slow') timeout 3s\n source h = http(\"https://x.test/\") json\n Text { text: r.ok ? r.out.temp : r.err } }");
    const host = recorder();
    const inst = createInstance(p, host);
    inst.setSourceResult("r", { out: '{"temp": 21}', err: "", code: 0 });
    assert.equal(inst.render("main").children[0].props.text, "21");
    inst.setSourceResult("r", { out: "", err: "no route", code: 7 });
    assert.equal(inst.render("main").children[0].props.text, "no route");
    assert.deepEqual(inst.value("r"), { out: "", err: "no route", code: 7, ok: false });
    inst.setSourceResult("t", { out: "", err: "", code: 124, timedOut: true });
    assert.ok(host.errors.includes("t: timed out after 3s; add `timeout 30s` to the source if it needs longer"));
    assert.equal(inst.setSourceResult("h", { out: "", err: "offline", code: -1 }), false);
    assert.ok(host.errors.includes("h: request failed: offline"));
    assert.equal(inst.value("h"), "");
    assert.equal(inst.setSourceResult("h", { error: "dns" }), false);
    assert.equal(inst.setSourceResult("h", { out: '{"a":1}', code: 200 }), true);
    assert.deepEqual(inst.value("h"), { a: 1 });
  });

  test("persisted values load at the start and save as they change", () => {
    const src = 'widget "t" {\n meta { owl: 4 }\n source x = clock every 10s\n state n = 0 persist\n state m = 1\n let h = history(x, 5) persist\n Button { text: n; onTap: { n = n + 1; m = m + 1 } } }';
    const p = program(src);
    const saved = '{"v":1,"savedAt":1000,"values":{"n":41,"h":[1,2,3]}}';
    const host = recorder({ now: () => 1010, load: () => saved });
    const inst = createInstance(p, host);
    assert.equal(inst.value("n"), 41);
    assert.deepEqual(inst.value("h"), [1, 2, 3]);
    assert.equal(inst.value("m"), 1);
    inst.dispatch(inst.render("main").children[0].handlers.onTap, []);
    // Starting ran the clock source once, which took a history sample.
    assert.equal(host.saved.length, 1);
    assert.equal(host.saved[0], '{"v":1,"savedAt":1010,"values":{"n":42,"h":[1,2,3,1010]}}');
    assert.equal(inst.persisted(), host.saved[0]);
    // Only persisted values save.
    inst.setState("m", 5);
    assert.equal(host.saved.length, 1);
    assert.deepEqual(inst.state(), { n: 42, m: 5 });
    assert.equal(inst.setState("nope", 1), "no state 'nope' (states: n, m)");
    assert.equal(inst.setState("h", 1), "'h' isn't a state, so it can't be set (states: n, m)");
  });

  test("render: evaluated props, colors, gradients, visibility, keys and handler ids", () => {
    const p = program(
      'widget {\n meta { owl: 10 }\n state open = false\n state items = [{id: "a", n: 1}, {id: "b", n: 2}]\n background: linear(0, 0, 0, 1, [accent, alpha(background, 0.5)])\n' +
        " Column {\n  gap: \"6\"\n  padding: [12, 4]\n  for it in items key it.id { Row { Text { text: it.n; color: it.n > 1 ? red : #102030; spans: null } } }\n" +
        '  Text { text: null; visible: open }\n  Progress { value: 40; color: alpha(accent, 0.5); animate value: spring() }\n  Sparkline { values: [1, "2", null, 3]; area: green }\n' +
        '  Text { spans: ["15", {text: ":", color: accent, fontWeight: 300, bold: true}, "34"]; fontSize: 64 }\n  Box { background: radial(0.5, 0.5, 0.7, ["#ff0000", blue]); radius: 8 }\n } }',
    );
    const inst = createInstance(p, recorder());
    const tree = inst.render("main");
    assert.deepEqual(tree.props.background, { type: "linear", coords: [0, 0, 0, 1], colors: ["#7aa2f7", "#7f1a1b26"], x0: 0, y0: 0, x1: 0, y1: 1 });
    const col = tree.children[0];
    assert.equal(col.props.gap, 6);
    assert.deepEqual(col.props.padding, [12, 4]);
    assert.deepEqual(col.children.map((c) => c.type), ["Row", "Row", "Progress", "Sparkline", "Text", "Box"]);
    assert.equal(col.children[0].key, "main/0/0[a]/0");
    assert.equal(col.children[1].key, "main/0/0[b]/0");
    assert.equal(col.children[0].children[0].props.color, "#102030");
    assert.equal(col.children[1].children[0].props.color, "#f7768e");
    assert.equal(col.children[2].props.color, "#7f7aa2f7");
    assert.deepEqual(col.children[2].animations, { value: { type: "spring", damping: 0.6, stiffness: 300 } });
    assert.deepEqual(col.children[3].props.values, [1, 2, 3]);
    assert.equal(col.children[3].props.area, "#9ece6a");
    assert.deepEqual(col.children[4].props.spans, [{ text: "15" }, { text: ":", color: "#7aa2f7", fontWeight: 300, bold: true }, { text: "34" }]);
    assert.equal(col.children[5].props.background.type, "radial");
    assert.deepEqual(col.children[5].props.background.colors, ["#ff0000", "#7aa2f7"]);
  });

  test("render: Canvas drawing calls as plain objects", () => {
    const p = program(
      "widget {\n meta { owl: 3 }\n state load = 40\n Canvas {\n  height: 100\n  let r = min(width, height) / 2 - 4\n  circle(width / 2, height / 2, r, stroke: border, width: 2)\n" +
        "  arc(width / 2, height / 2, r, 0, load * 3.6, stroke: accent, width: 6, cap: round)\n  for i in range(2) { rotate(i * 30, width / 2, height / 2) { line(width / 2, 6, width / 2, 12, stroke: muted) } }\n" +
        '  text("${load}%", width / 2, height / 2, size: 18, align: center)\n  path([[0, 0], {x: 10, y: 5}, [20]], closed: true)\n  rect(0, 0, 10, 10)\n' +
        '  sprite(["ab", ".b"], 1, 2, 3, palette: {b: red})\n  layer(0.5) { clip(0, 0, 5, 5) { circle(1, 1, 1, fill: linear(0, 0, 10, 0, [red, blue])) } }\n } }',
    );
    const inst = createInstance(p, recorder());
    const canvas = inst.render("main").children[0];
    assert.equal(canvas.canvas, "main/0");
    assert.deepEqual(canvas.drawSize, [0, 100]);
    const ops = inst.draw(canvas.canvas, 200, 100);
    assert.deepEqual(ops.map((o) => o.op), ["circle", "arc", "rotate", "rotate", "text", "path", "rect", "sprite", "layer"]);
    assert.deepEqual(ops[0], { op: "circle", cx: 100, cy: 50, r: 46, fill: null, stroke: "#414868", strokeWidth: 2 });
    assert.deepEqual(ops[1], { op: "arc", cx: 100, cy: 50, r: 46, start: 0, sweep: 144, fill: null, stroke: "#7aa2f7", strokeWidth: 6, cap: "round" });
    assert.deepEqual(ops[3], { op: "rotate", deg: 30, cx: 100, cy: 50, children: [{ op: "line", x1: 100, y1: 6, x2: 100, y2: 12, color: "#565f89", strokeWidth: 1, cap: "butt" }] });
    assert.deepEqual(ops[4], { op: "text", x: 100, y: 50, size: 18, color: "#c0caf5", align: "center", bold: false, text: "40%" });
    assert.deepEqual(ops[5].points, [[0, 0], [10, 5]]);
    assert.equal(ops[5].fill, null);
    assert.equal(ops[6].fill, "#c0caf5");
    assert.deepEqual(ops[7].rects, [[4, 2, 3, 3, "#f7768e"], [4, 5, 3, 3, "#f7768e"]]);
    assert.equal(ops[8].alpha, 0.5);
    assert.equal(ops[8].children[0].children[0].fill.type, "linear");
    // The next render draws at the size the renderer last asked for.
    assert.deepEqual(inst.render("main").children[0].drawSize, [200, 100]);
  });

  test("render: a broken binding shows as null and is reported, never thrown", () => {
    const host = recorder();
    const inst = createInstance(program('widget {\n meta { owl: 9 }\n state s = "x"\n Text { text: toJson([s, accent]) }\n Text { text: fmtTime(0, "HH", s) } }'), host);
    const tree = inst.render("main");
    assert.equal(tree.children[0].props.text, "…");
    assert.equal(tree.children[1].props.text, "…");
    assert.ok(host.errors.includes("Text.text: toJson takes numbers, text, lists and maps, not colors or functions"));
    assert.ok(host.errors.some((m) => m.startsWith("Text.text: unknown time zone 'x'")));
  });

  test("a handler's error is reported and the handler stops there", () => {
    const host = recorder();
    const inst = createInstance(program("widget {\n meta { owl: 9 }\n state a = 0\n state b = 0\n onTap: { a = 1; b = toJson([a, accent]); a = 2 }\n Text { text: a } }"), host);
    inst.dispatch("main#onTap", []);
    assert.equal(inst.value("a"), 1);
    assert.ok(host.errors.includes("onTap: toJson takes numbers, text, lists and maps, not colors or functions"));
  });

  test("onDismiss in a loop reads its loop variable", () => {
    const p = program('widget {\n meta { owl: 10 }\n state closed = ""\n Column { for m in ["a", "b"] { Popup { onDismiss: closed = m\n Text { text: m } } } } }');
    const inst = createInstance(p, recorder());
    const col = inst.render("main").children[0];
    inst.dispatch(col.children[1].handlers.onDismiss, []);
    assert.equal(inst.value("closed"), "b");
  });

  test("adopt keeps values across a reload of the same file, loaded waits for every source", () => {
    const v1 = program("widget {\n meta { owl: 4 }\n source s = cmd('x')\n source u = http(null)\n state n = 0\n state seen = 0\n when n > 2 { seen = seen + 1 }\n Text { text: n } }");
    const old = createInstance(v1, recorder());
    old.start();
    assert.equal(old.loaded(), false);
    old.setSource("s", "hello");
    assert.equal(old.loaded(), true);
    old.setState("n", 5);
    assert.equal(old.value("seen"), 1);
    const v2 = program("widget {\n meta { owl: 4 }\n source s = cmd('x')\n state n = 0\n state seen = 0\n when n > 2 { seen = seen + 1 }\n Text { text: \"${s} ${n}\" } }");
    const inst = createInstance(v2, recorder());
    inst.adopt(old);
    inst.start();
    assert.equal(inst.render("main").children[0].props.text, "hello 5");
    // The when was already true: it doesn't run again.
    assert.equal(inst.value("seen"), 1);
  });

  test("actions whose callback feeds a state say so", () => {
    const p = program('widget {\n meta { owl: 8 }\n state a = null\n onTap: { a = run("x"); run("y"); a = post("https://x.test/", 1); post("https://x.test/") } \n Text { text: a } }');
    const host = recorder();
    const inst = createInstance(p, host);
    inst.dispatch("main#onTap", []);
    assert.deepEqual(host.actions.map((x) => [x.name, x.info.wantsResult]), [["run", true], ["run", false], ["post", true], ["post", false]]);
  });

  test("public methods never throw into the host", () => {
    const host = recorder({ color: () => { throw new Error("theme broke"); } });
    const inst = createInstance(program("widget {\n Text { text: 1; color: accent } }"), host);
    assert.equal(inst.render("main").children[0].props.color, "#888888");
    assert.equal(inst.dispatch("nope", []), false);
    assert.equal(inst.setSource("nope", "x"), false);
    assert.deepEqual(inst.draw("nope", 1, 1), []);
    assert.ok(host.errors.includes("no source 'nope'"));
  });

  test("toText shows null as an ellipsis and trims command output", () => {
    assert.equal(toText(null), "…");
    assert.equal(toText("\n  42 \n"), "  42");
    assert.equal(toText([1, "a"]), "[1, a]");
  });

  test("the program describes the file", () => {
    const r = compile(fs.readFileSync(path.join(WIDGETS, "10-today.owl"), "utf8"), "10-today.owl");
    const p = r.program;
    assert.equal(p.fileName, "10-today.owl");
    assert.equal(p.meta.owl, 5);
    assert.equal(p.meta.category, "world");
    assert.deepEqual(p.sources.map((s) => [s.name, s.kind, s.every, s.json, s.timeout]), [["now", "clock", 60, false, 0], ["wx", "http", 1800, true, 10]]);
    assert.equal(p.sources[1].arg, '"https://wttr.in/${q}?format=j1"');
    assert.deepEqual(p.states, [{ name: "city", init: '""', persist: true, line: 9 }]);
    assert.ok(p.lets.some((l) => l.name === "steps" && l.kind === "let"));
    assert.deepEqual(p.components.map((c) => c.name), ["Rule", "Stat"]);
    assert.deepEqual(p.components[1].params.map((x) => [x.name, x.default]), [["glyph", null], ["label", null], ["value", null], ["tint", "foreground"]]);
    assert.equal(p.props.onTap, "screen()");
    assert.equal(p.props.size, "3x3");
    assert.equal(p.tree[0].node, "Column");
    assert.equal(p.screenTitle, '"weather"');
    assert.equal(p.screenTree[0].node, "Input");
    assert.equal(p.screenTree[0].handlers.onSubmit, "{ city = trim(value); refresh() }");
    JSON.stringify(p);
  });
});
