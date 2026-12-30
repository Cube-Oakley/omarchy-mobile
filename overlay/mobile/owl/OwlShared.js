.pragma library
// What every OWL widget shares: the theme's colors as omalauncher names
// them, colors in the forms QML's Canvas and rich text read, the stream
// budget, a node's signature (to tell what changed between two renders),
// and how an .owl file's sizes map onto the home grid. Plain JavaScript,
// one copy per QML engine.

// omalauncher runs at most 4 different streams at once, across widgets.
var MAX_STREAMS = 4;
var streams = 0;
function takeStream() {
    if (streams >= MAX_STREAMS) return false;
    streams++;
    return true;
}
function giveStream() { streams = Math.max(0, streams - 1); }

function hexRgb(hex) {
    var v = String(hex).replace("#", "");
    if (v.length === 8) v = v.slice(2);
    return [parseInt(v.slice(0, 2), 16), parseInt(v.slice(2, 4), 16), parseInt(v.slice(4, 6), 16)];
}
function mix(a, b, t) {
    var x = hexRgb(a), y = hexRgb(b);
    var out = "#";
    for (var i = 0; i < 3; i++) {
        var c = Math.round(x[i] + (y[i] - x[i]) * t);
        out += (c < 16 ? "0" : "") + c.toString(16);
    }
    return out;
}

var ANSI = ["background", "red", "green", "yellow", "blue", "magenta", "cyan", "foreground",
            "muted", "bright_red", "bright_green", "bright_yellow", "bright_blue", "bright_magenta",
            "bright_cyan", "bright_foreground"];

// The theme's colors.toml values with the names omalauncher fills in for
// themes that leave them out (its ThemeColors), so a widget's `yellow` or
// `color11` reads the same here as there.
var themeCache = { key: "", map: null };
function themeMap(colors) {
    var key = JSON.stringify(colors || {});
    if (key === themeCache.key) return themeCache.map;
    var c = {};
    var src = colors || {};
    for (var k in src) {
        var v = src[k];
        if (typeof v === "string" && /^#[0-9a-fA-F]{6}([0-9a-fA-F]{2})?$/.test(v)) c[k] = v.toLowerCase();
    }
    function def(name, value) { if (!c[name] && value) c[name] = value; }
    def("background", c.color0);
    def("foreground", c.color7);
    var numbered = [["red", 1], ["green", 2], ["yellow", 3], ["blue", 4], ["magenta", 5], ["cyan", 6],
                    ["bright_red", 9], ["bright_green", 10], ["bright_yellow", 11], ["bright_blue", 12],
                    ["bright_magenta", 13], ["bright_cyan", 14]];
    for (var i = 0; i < numbered.length; i++) def(numbered[i][0], c["color" + numbered[i][1]]);
    def("magenta", c.purple);
    def("bright_magenta", c.bright_purple);
    def("bright_foreground", c.color15 || c.foreground);
    def("lighter_background", c.color0 || c.background);
    def("dark_foreground", c.color8 || c.foreground);
    def("muted", c.color8 || c.dark_foreground);
    def("selection", c.selection_background || c.color8 || c.color0 || c.background);
    if (c.orange) def("brown", mix(c.orange, "#000000", 0.5));
    if (c.background) def("dark_background", mix(c.background, "#000000", 0.25));
    var bright = ["red", "yellow", "green", "cyan", "blue", "magenta"];
    for (i = 0; i < bright.length; i++) if (c[bright[i]]) def("bright_" + bright[i], mix(c[bright[i]], "#ffffff", 0.2));
    def("purple", c.magenta);
    def("bright_purple", c.bright_magenta);
    for (i = 0; i < ANSI.length; i++) def("color" + i, c[ANSI[i]]);
    themeCache = { key: key, map: c };
    return c;
}

// A theme color by its OWL name, as omalauncher's palette gives it:
// `muted` is the theme's dark_foreground and `border` its muted. fallback
// holds the shell's own colors for a theme that has none of these.
function owlColor(map, name, fallback) {
    switch (name) {
    case "accent": return map.accent || fallback.accent;
    case "foreground": return map.foreground || fallback.foreground;
    case "background": return map.background || fallback.background;
    case "muted": return map.dark_foreground || fallback.muted;
    case "surface": return map.lighter_background || fallback.surface;
    case "border": return map.muted || fallback.border;
    case "white": return "#ffffff";
    case "black": return "#000000";
    }
    return map[name] || null;
}

// "#rrggbb" or Qt's "#aarrggbb" as CSS rgba(), which Canvas and rich text
// read the same way everywhere.
var cssCache = {};
var cssCount = 0;
function css(color) {
    if (typeof color !== "string" || color.charAt(0) !== "#") return "rgba(0,0,0,0)";
    var hit = cssCache[color];
    if (hit) return hit;
    var v = color.slice(1);
    var a = 1;
    if (v.length === 8) {
        a = parseInt(v.slice(0, 2), 16) / 255;
        v = v.slice(2);
    }
    var out = "rgba(" + parseInt(v.slice(0, 2), 16) + "," + parseInt(v.slice(2, 4), 16) + ","
              + parseInt(v.slice(4, 6), 16) + "," + (Math.round(a * 1000) / 1000) + ")";
    // Colors that animate would otherwise pile up.
    if (++cssCount > 512) { cssCache = {}; cssCount = 0; }
    cssCache[color] = out;
    return out;
}

// What a node shows apart from its children and its drawing: two renders
// with the same signature need no update of that node.
function signature(node) {
    return JSON.stringify([node.type, node.props, node.handlers, node.animations || null, node.component || null]);
}

// ---- the home grid ----

// An .owl file's size is in cells of omalauncher's grid: 6 square cells
// across. Ours has `columns` cells across, each cellW x cellH.
function mapSize(size, columns, rows, cellW, cellH) {
    var owlCell = cellW > 0 ? cellW * columns / 6 : 1;
    var w = Math.round(size[0] * columns / 6);
    var h = cellH > 0 ? Math.round(size[1] * owlCell / cellH) : Math.round(size[1] * columns / 6);
    return [Math.max(1, Math.min(columns, w)), Math.max(1, Math.min(rows, h))];
}

// The size the file asks for first, then a few others it still fits
// (never below its minSize): full width, half width, a row taller.
function sizesFor(size, minSize, columns, rows, cellW, cellH) {
    var base = mapSize(size || [3, 3], columns, rows, cellW, cellH);
    var least = mapSize(minSize || [1, 1], columns, rows, cellW, cellH);
    var half = Math.ceil(columns / 2);
    var out = [];
    function offer(w, h) {
        if (w < least[0] || h < least[1] || w > columns || h > rows) return;
        for (var i = 0; i < out.length; i++) if (out[i][0] === w && out[i][1] === h) return;
        out.push([w, h]);
    }
    offer(base[0], base[1]);
    offer(columns, base[1]);
    offer(half, base[1]);
    offer(base[0], base[1] + 1);
    offer(least[0], least[1]);
    if (!out.length) out.push(base);
    return out.slice(0, 4);
}

// The other way: a tile of spanX x spanY cells, in omalauncher's cells,
// for the widget's `cols` and `rows`.
function owlCells(spanX, spanY, columns, cellW, cellH) {
    var owlCell = cellW > 0 ? cellW * columns / 6 : 1;
    return [Math.max(1, Math.round(spanX * 6 / columns)),
            Math.max(1, cellH > 0 ? Math.round(spanY * cellH / owlCell) : Math.round(spanY * 6 / columns))];
}

// What the widget sheet shows of a file, from its first few KB, without
// compiling it: the kind, the name, the sizes and meta's description, and a
// face's page.
function header(text, fileName) {
    var body = String(text || "").replace(/^(\s*\/\/[^\n]*\n)+/, "");
    var first = /^\s*(widget|face|app|panel)\b\s*(?:"((?:[^"\\]|\\.)*)")?/.exec(body);
    var size = /^\s*size\s*:\s*(\d+)\s*x\s*(\d+)/m.exec(body);
    var min = /^\s*minSize\s*:\s*(\d+)\s*x\s*(\d+)/m.exec(body);
    var page = /^\s*page\s*:\s*(-?\d+)/m.exec(body);
    var description = /\bdescription\s*:\s*"((?:[^"\\]|\\.)*)"/.exec(body);
    var plain = fileName.replace(/\.owl$/, "").replace(/^\d+-/, "");
    var name = first && first[2] ? first[2] : plain;
    return {
        kind: first ? first[1] : "",
        name: name.charAt(0).toUpperCase() + name.slice(1),
        description: description ? description[1].replace(/\\(.)/g, "$1") : "",
        size: size ? [parseInt(size[1]), parseInt(size[2])] : null,
        minSize: min ? [parseInt(min[1]), parseInt(min[2])] : null,
        page: page ? parseInt(page[1]) : null
    };
}

// ---- faces and apps ----

// The faces in home's order, nearest page 1 first: by their page (0 just
// left of page 1, -1 further left), then by file name. One whose place is
// taken goes further left, as omalauncher puts it on the empty page there.
// A face that asks for a page right of page 1 sits left as well: here those
// pages are the grid's.
function faceOrder(faces) {
    var list = faces.slice();
    list.sort(function (a, b) {
        var pa = a.page === null || a.page === undefined || a.page > 0 ? 0 : a.page;
        var pb = b.page === null || b.page === undefined || b.page > 0 ? 0 : b.page;
        if (pa !== pb) return pb - pa;
        var fa = a.fileName || "", fb = b.fileName || "";
        return fa < fb ? -1 : fa > fb ? 1 : 0;
    });
    return list;
}

// One per file name, the later folder's winning (omalauncher's own over the
// shipped ones).
function byFileName(entries) {
    var seen = {};
    var out = [];
    for (var i = 0; i < entries.length; i++) {
        var at = seen[entries[i].fileName];
        if (at === undefined) {
            seen[entries[i].fileName] = out.length;
            out.push(entries[i]);
        } else out[at] = entries[i];
    }
    return out;
}

// A face's background as one color for the status bar over it: a color as
// it is, a gradient's color at the top (its last one when it runs upward),
// else none.
function topColor(background) {
    if (typeof background === "string") return background;
    var colors = background && typeof background === "object" ? background.colors || [] : [];
    if (!colors.length) return "";
    var upward = background.type === "linear" && background.y0 > background.y1;
    return String(colors[upward ? colors.length - 1 : 0]);
}

// A notification's summary or body as plain text: no markup, the common
// entities decoded, lines joined.
function plainText(text) {
    return String(text || "").replace(/<[^>]*>/g, "").replace(/&lt;/g, "<").replace(/&gt;/g, ">")
        .replace(/&quot;/g, "\"").replace(/&#39;|&apos;/g, "'").replace(/&amp;/g, "&").replace(/\s+/g, " ").trim();
}

// An SVG icon in the theme's accent: omalauncher draws currentColor so.
function tintSvg(svg, accent) {
    return String(svg).split("currentColor").join(accent);
}

// The running widgets by file name (one shell, one registry), for
// owl-send: a script sets a state of a running widget or refreshes it.
var runtimes = {};
function register(fileName, runtime) {
    var list = runtimes[fileName] || [];
    if (list.indexOf(runtime) < 0) list.push(runtime);
    runtimes[fileName] = list;
}
function unregister(fileName, runtime) {
    var list = (runtimes[fileName] || []).filter(function (r) { return r !== runtime; });
    if (list.length) runtimes[fileName] = list;
    else delete runtimes[fileName];
}
// An owl-send request ("name\ncmd[\nstate\nvalue]"): "ok" or "error: ...".
// A value that parses as JSON is JSON, else text. Every running copy of the
// widget (a tile and its face, say) gets it.
function receive(text) {
    var nl = text.indexOf("\n");
    var name = nl < 0 ? text : text.slice(0, nl);
    var rest = nl < 0 ? "" : text.slice(nl + 1);
    var cmd = rest.split("\n")[0];
    var list = runtimes[name] || [];
    var live = list.filter(function (r) { return r.inst; });
    if (!live.length) return "error: isn't running (it isn't on the home screen)";
    if (cmd === "refresh") {
        live.forEach(function (r) { r.refreshAll(); });
        return "ok";
    }
    if (cmd !== "set") return "error: unknown request " + cmd;
    var lines = rest.split("\n");
    var state = lines[1] || "";
    var raw = lines.slice(2).join("\n");
    var value;
    try { value = JSON.parse(raw); } catch (e) { value = raw; }
    for (var i = 0; i < live.length; i++) {
        var error = live[i].inst.setState(state, value);
        if (error) return "error: " + error;
    }
    return "ok";
}

// Coding agents, as omalauncher knows them (its linux/Agents.kt, Omarchy's
// omarchy-default-agent list): bin, name, description, and what starts one
// without a prompt when that's more than its bin.
var AGENTS = [
    ["claude", "Claude Code", "Anthropic's coding agent"],
    ["opencode", "OpenCode", "Open source agent, any model provider"],
    ["codex", "Codex", "OpenAI's coding agent"],
    ["grok", "Grok", "xAI's coding agent"],
    ["copilot", "GitHub Copilot", "GitHub's coding agent"],
    ["crush", "Crush", "Charm's agent for the terminal"],
    ["cursor-agent", "Cursor CLI", "Cursor's agent for the terminal"],
    ["agy", "Antigravity", "Google's Gemini coding agent"],
    ["pi", "Pi", "Minimal, extensible coding agent"],
    ["omp", "Oh My Pi", "Pi with tools and plugins built in"],
    ["ori", "Ori", "OpenRouter's coding agent", "ori code"],
    ["muse", "Muse Code", "Meta's coding agent"],
    ["kimi", "Kimi", "Moonshot AI's coding agent"]
].map(function (a) {
    return { bin: a[0], name: a[1], description: a[2], command: a[3] || a[0], key: "agent:" + a[0], icon: null };
});
function shellQuote(s) { return "'" + String(s).replace(/'/g, "'\\''") + "'"; }
// omalauncher's agentInvocation: the agent started with a first prompt;
// readOnly (for reading something untrusted) starts Claude Code and
// Antigravity in plan mode, where they can read but not run or change
// anything; the others have only the prompt.
function agentInvocation(bin, prompt, readOnly) {
    var q = shellQuote(String(prompt).charAt(0) === "-" ? " " + prompt : prompt);
    if (bin === "opencode") return "opencode --prompt " + q;
    if (bin === "claude" && readOnly) return "claude --permission-mode plan " + q;
    if (bin === "agy" && readOnly) return "agy --mode plan -i " + q;
    if (bin === "copilot" || bin === "agy") return bin + " -i " + q;
    if (bin === "ori") return "ori code --interactive --prompt " + q;
    if (bin === "kimi") return "kimi --prompt " + q + " && kimi --continue";
    return bin + " " + q;
}
// omalauncher's editWidgetCommand prompt, for a widget, a face or an app:
// the file, the language (README.md beside it) and owl-check. Packages are
// asked about first here: the phone keeps its system's versions.
function editPrompt(what, name, fileName) {
    return "I want to change the " + what + " \"" + name + "\" in " + fileName + ". Read README.md for the widget language and "
        + fileName + ", and run owl-check " + fileName + " to see it and its problems. Declare every package the file's"
        + " commands need in requires { pacman: [...] }, and ask me before installing anything: this phone's packages are"
        + " kept at the versions its system was built with. After saving, run owl-check <file>: it prints the errors and"
        + " the path of a PNG with live data; look at it to check the layout. Saved changes show up on my phone within"
        + " seconds. Ask me what to change.";
}

// A coding agent in kitty in dir, with a first prompt: the one the user
// picked (omalauncher/agent) if installed, else the first installed of
// omalauncher's list; a notice when there is none. The argv for
// Quickshell.execDetached. copy: a file copied into dir first unless one of
// its name is there (a shipped widget to edit).
function agentLaunch(dir, prompt, readOnly, title, copy) {
    var candidates = AGENTS.map(function (a) { return a.bin + "\t" + agentInvocation(a.bin, prompt, readOnly); });
    return ["sh", "-c",
        'dir=$1; title=$2; copy=$3; shift 3; PATH="$HOME/.local/share/mise/shims:$HOME/.local/bin:$PATH"; '
        + 'if [ -n "$copy" ] && [ ! -f "$dir/${copy##*/}" ]; then cp "$copy" "$dir/" || exit 1; fi; '
        + 'pick=$(cat "${XDG_CONFIG_HOME:-$HOME/.config}/omalauncher/agent" 2>/dev/null); line=; '
        + 'for c in "$@"; do b=${c%%\t*}; command -v "$b" >/dev/null 2>&1 || continue; '
        + '[ -z "$line" ] && line=$c; [ "$b" = "$pick" ] && line=$c; done; '
        + 'if [ -z "$line" ]; then notify-send --app-name Home "No coding agent installed" "Add one from the store first"; exit 1; fi; '
        + "exec kitty --title \"$title\" -- sh -c 'cd \"$1\" && eval \"$2\"; exec bash' owl-agent \"$dir\" \"${line#*\t}\"",
        "owl-agent", dir, title, copy || ""].concat(candidates);
}

// The installed ones ({default, installed}, android.agents' shape), found
// by owl/OwlRuntime.qml's scan; shared, so one scan serves every widget.
var agentsFound = { default: null, installed: [] };
var agentsScanned = 0;
function agentsFrom(bins, preferred) {
    var installed = AGENTS.filter(function (a) { return bins.indexOf(a.bin) >= 0; });
    var chosen = installed.filter(function (a) { return a.bin === preferred; })[0] || installed[0] || null;
    agentsFound = { default: chosen, installed: installed };
    agentsScanned = Date.now();
    return agentsFound;
}
