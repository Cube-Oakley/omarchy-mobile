// Fake source data for OWL widgets, shared by the Node tests (owl.test.mjs) and
// the QML renderer harness (qml/render.qml): the shapes omalauncher's sources
// produce, with made-up values. Plain JavaScript that also runs in Qt's V4.
// Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors).

export const NOW = 1792231445; // Sat 17 Oct 2026, 10:04:05 UTC

export function hourly(i) {
  return { time: String(i * 300), tempC: String(8 + i), tempF: String(46 + i * 2), chanceofrain: String(i * 10), weatherCode: i % 2 ? "116" : "302" };
}

export const WTTR = {
  current_condition: [{
    temp_C: "11", temp_F: "52", FeelsLikeC: "9", FeelsLikeF: "48", weatherCode: "116", humidity: "71",
    weatherDesc: [{ value: "Partly cloudy " }], weatherIconUrl: [{ value: "https://cdn/wsymbol_0002_sunny_intervals.png" }],
    windspeedKmph: "13", windspeedMiles: "8", winddir16Point: "SW", uvIndex: "3", pressure: "1015", pressureInches: "30",
    visibility: "10", visibilityMiles: "6", precipMM: "0.1", precipInches: "0.0",
  }],
  weather: [0, 1, 2].map((d) => ({
    date: "2026-10-1" + (7 + d), maxtempC: String(14 + d), mintempC: String(5 + d), maxtempF: String(57 + d), mintempF: String(41 + d),
    astronomy: [{ sunrise: "07:42 AM", sunset: "06:21 PM", moon_phase: "Waxing Crescent", moon_illumination: "21" }],
    hourly: [0, 1, 2, 3, 4, 5, 6, 7].map(hourly),
  })),
  nearest_area: [{ areaName: [{ value: "Stockholm" }], country: [{ value: "Sweden" }], latitude: "59.33", longitude: "18.06" }],
};

export const APPS = ["Signal", "Firefox", "Camera", "Clock", "Maps", "Music"].map((n, i) => ({
  key: "a:org." + n.toLowerCase(), name: n, package: "org." + n.toLowerCase(), component: "org." + n.toLowerCase() + "/.Main",
  profile: null, system: i > 3, icon: "app:org." + n.toLowerCase(), score: 10 - i, last: NOW - i * 3600,
}));

export const ANDROID = {
  battery: { level: 76, charging: false, status: "discharging", temp: 31.5, voltage: 3.9, health: "good", plugged: null, technology: "Li-ion", cycles: 112 },
  device: { model: "Pixel 7 Pro", maker: "Google", android: "16", sdk: 36, soc: "gs201" },
  media: { available: true, playing: true, title: "Song", artist: "Artist", album: "Album", app: "Music", package: "org.music", position: 61, duration: 245, art: "media:art" },
  notifications: {
    available: true, count: 2,
    items: [
      { key: "k1", app: "Signal", package: "org.signal", profile: null, icon: "app:org.signal", title: "Ana", text: "lunch?", time: NOW - 300, clearable: true },
      { key: "k2", app: "Mail", package: "org.mail", profile: "work", icon: "app:org.mail", title: "Build", text: "passing", time: NOW - 7200, clearable: false },
    ],
  },
  volume: { level: 40, muted: false, steps: 25 },
  system: {
    kernel: "6.12.0-omarchy", uptime: 93784, memory: { total: 12e9, used: 7.5e9, available: 4.5e9 }, storage: { total: 128e9, used: 60e9, free: 68e9 },
    cpu: { soc: "gs201", maker: "Google", hardware: "Tensor G2", cores: 8, abi: "arm64-v8a", maxMhz: 2850 }, display: { width: 1440, height: 3120, hz: 120, dpi: 512 },
    build: "BP1A", codename: "cheetah", patch: "2026-10-05", locale: "en-US", timezone: "Europe/Stockholm", launcher: "1.0", theme: "tokyo-night", apps: 42,
  },
  alarm: { set: true, time: NOW + 8 * 3600, app: "org.clock" },
  modes: { dnd: false, saver: false, ringer: "normal", torch: false },
  apps: APPS,
  agents: { default: { bin: "claude", name: "Claude Code", description: "agent", command: "claude", key: "l:claude", icon: "icon:l:claude" }, installed: [] },
  recent: APPS.slice(0, 4).map((a) => ({ key: a.key, kind: "android", name: a.name, icon: a.icon, score: a.score, last: a.last })),
};

export const CMD = {
  installed: "claude codex ",
  theme: "tokyo-night\n",
  top: "  412000 firefox\n  210000 signal\n   99000 foot\n",
  lx: '{"os":"Arch Linux","pkgs":812,"explicit":96,"shell":"bash 5.2","upgraded":"2026-10-12"}',
  df: "  51539607552  61%\n",
  pending: "linux 6.11.1-1 -> 6.12.0-1\nmesa 24.2-1 -> 24.3-1\n",
  rows: '[{"path":"/r/disk.sh","name":"disk","out":"51G free"},{"path":"/r/ci.sh","name":"ci","out":"{\\"text\\": \\"3 failing\\", \\"color\\": \\"red\\"}"}]',
  ai: '{"claude":{"tokens":1534000,"sessions":3,"hours":[0,0,0,0,0,0,0,0,1200,3400,0,0,0,0,0,0,0,0,0,0,0,0,0,0]},"codex":{"tokens":42000,"sessions":1},"running":{"claude":1,"codex":0}}',
  info: '{"kernel":"6.12.0","packages":812,"up":"3 hours, 2 minutes"}',
  mem: "12000000000 7500000000\n",
  // herdr's widget: this machine (one shell) and a saved one with three agents, and the screen of the
  // one waiting for an answer, as `herdr agent read` prints it after the widget's own first line.
  herdr: "Local\t\t" + herdrSnapshot([["w1", "phone", "unknown", null]]) + "\n"
    + "workbox\tf00d\t" + herdrSnapshot([["w1", "webapp", "working", "claude"], ["w2", "kernel", "blocked", "codex"], ["w4", "docs", "done", "claude"]]) + "\n",
  screenText: "0 f00d|w2:p1 blocked\n\n⏺ The regression is in the second bisect step; I'll rebuild with the\n  previous config and run the boot test again.\n\n"
    + "⏺ Bash(make -j8 && ./boot-test.sh)\n  ⎿  Running…\n\n" + "─".repeat(60) + "\n Do you want to proceed?\n ❯ 1. Yes\n   2. Yes, and don't ask again\n   3. No (esc)\n" + "─".repeat(60) + "\n",
};

// A `herdr api snapshot` answer with one workspace per [id, label, state, agent] and a pane in each.
function herdrSnapshot(spaces) {
  const panes = spaces.map((s) => {
    const pane = { pane_id: s[0] + ":p1", workspace_id: s[0], tab_id: s[0] + ":t1", agent_status: s[2], cwd: "/home/u/src/" + s[1],
                   foreground_cwd: "/home/u/src/" + s[1], terminal_title_stripped: s[3] ? "Fix the " + s[1] : "sh", focused: false, revision: 1 };
    if (s[3]) pane.agent = s[3];
    return pane;
  });
  return JSON.stringify({ id: "cli:api:snapshot", result: { type: "session_snapshot", snapshot: {
    workspaces: spaces.map((s, i) => ({ workspace_id: s[0], number: i + 1, label: s[1], agent_status: s[2], active_tab_id: s[0] + ":t1",
                                        focused: i === 0, pane_count: 1, tab_count: 1 })),
    tabs: [], panes: panes, agents: panes.filter((p) => p.agent),
    layouts: spaces.map((s) => ({ tab_id: s[0] + ":t1", workspace_id: s[0], focused_pane_id: s[0] + ":p1", panes: [] })),
  } } });
}

export function fakeFor(src) {
  if (src.kind === "clock") return NOW;
  if (src.kind.startsWith("android.")) return ANDROID[src.kind.slice(8)];
  if (src.kind === "http") {
    if (src.url && src.url.indexOf("format=j1") >= 0) return JSON.stringify(WTTR);
    if (src.url && src.url.indexOf("%t") >= 0) return "+11°C Partly cloudy";
    if (src.url && src.url.indexOf("%l") >= 0) return "Stockholm, Sweden";
    return "## 1.2.0\n- faster widgets\n- fonts\n## 1.1.0\n- faces\n";
  }
  if (src.kind === "stream") return "0.034512\n";
  if (src.kind === "file") return "";
  if (Object.prototype.hasOwnProperty.call(CMD, src.name)) return CMD[src.name];
  return src.json ? "{}" : "42";
}
