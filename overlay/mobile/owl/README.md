# OWL widgets

omalauncher's widget language on Omarchy Mobile: the language core (`owl.mjs`, below) and the QML renderer and host
around it (see [Renderer and host](#renderer-and-host)), so a widget, face or app written for omalauncher installs on
ours unchanged: widgets as home screen tiles, faces as home pages left of the first, apps in the drawer.

## Language core

`owl.mjs` is the language core of [omalauncher](https://github.com/SimonSchubert/omalauncher)'s OWL widget
language, ported from its Kotlin (`owl/src/main/kotlin/dev/omalauncher/widgets/lang`) to one JavaScript ES module,
so omalauncher's `.owl` widgets, faces and apps run unchanged on Omarchy Mobile's home screen. It compiles a file,
runs it (sources, state, lets, history, triggers, handlers, actions) and hands a renderer plain-object trees. It
draws nothing and touches no OS: the QML renderer and the OS side are the host, below.

It runs in Node.js and in Qt 6 QML (Quickshell): `import "owl.mjs" as Owl`. It sticks to what Qt's V4 engine
has (no Intl, no object spread, no class fields, no `\p{}` regexes, no `trimEnd`, and its own stable sort).
Language level: owl 12, as omalauncher's `Compiler.LEVEL` (October 20): owl 11's panels (`panel "…" { }`, with
`query`, `enter`, `onSubmit` and `onKey`), `android.drawer`, `appAction`, `workApps`, `shortcuts(key)`, lazy and
reversed Columns and Grids, `Text.minLines`, `Image.label`, `chunk`, `rank` and `strongMatch` (the bar's ranking,
accents folded through `String.normalize`), an app's `statusBar`; owl 12's `screenTop`.

```
node --test overlay/mobile/owl/test/owl.test.mjs     # shipped widgets, language, runtime and host tests
# Optional extra coverage with an upstream checkout
OWL_WIDGETS="$PWD/out/omalauncher/app/src/main/assets/widgets" node --test overlay/mobile/owl/test/owl.test.mjs
QML_XHR_ALLOW_FILE_READ=1 QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 \
  /usr/lib/qt6/bin/qml overlay/mobile/owl/test/qml/compat.qml -- $PWD/overlay/mobile/owl/widgets/*.owl
                                               # the same core inside Qt 6's V4: expression cases, every widget, draw timings
overlay/mobile/owl/test/qml/render.sh [--shots out/owl-shots] [FILE.owl ...]
                                               # the QML renderer: every shipped widget (or the files given) laid out
                                               # offscreen with fake data; fails on any QML warning; then a reversed
                                               # list keeping its end in view (reverse.qml)
overlay/mobile/owl/test/qml/home.sh [--shots out/owl-shots] [FACE.owl ...]
                                               # the real HomeScreen in an offscreen Quickshell: omalauncher's example
                                               # faces (from out/omalauncher) and a probe face as pages, the status
                                               # bar, notifications, alarm and recent apps, Back, the keyboard, edit
                                               # mode, a missing package, the drawer entries for apps
overlay/mobile/owl/test/qml/app.sh [--shots out/owl-shots] [APP.owl ...]
                                               # the real app window, one Quickshell per app: omalauncher's README apps
                                               # (test/fixtures) and a probe app; title, edge, Back, a field
```

`home.sh` and `app.sh` stage the shell's folder (or the app's) as `install.sh` lays it out, under a temporary `HOME`
and temporary XDG dirs (the laptop's own are never read or written), with a `MobileStatus` that runs nothing
(`test/qml/MobileStatusStub.qml`) and, where `unshare -rn` works, without network.

The language itself is documented in omalauncher's `app/src/main/assets/widgets/README.md`.

### API

```js
import { compile, createInstance, configure, kindOf, toText, LEVEL } from "owl.mjs";

const r = compile(text, "50-memory.owl");
if (!r.ok) showError(r.errors[0].formatted);
const inst = createInstance(r.program, host);
inst.start();
```

#### `compile(text, fileName)` → `{ ok, program, errors, warnings, kind }`

Never throws. Like omalauncher it stops at the first error, so `errors` has at most one entry:
`{ line, col, message, pos, formatted }` (`formatted` is omalauncher's `"2:10: message\n  source line\n  ^"`).
`kind` is the file's first word (`widget`/`face`/`app`) even when it doesn't compile; `kindOf(text)` gives it alone.
`warnings` are omalauncher's owl-check URL warnings (`"4:35: a value in this URL isn't put through enc() ..."`).

`program` (plain data; internals live on the non-enumerable `_c`):

| field | |
|---|---|
| `kind`, `name`, `fileName` | `"widget"` / `"face"` / `"app"`; the name after the first word (`"widget"`/`"app"` without one) |
| `level` (= `owl`), `meta` | the declared language version (1 when none); `meta { }` as plain values |
| `size`, `minSize`, `page`, `order`, `padding`, `isFace` | tile layout: `[cols, rows]` or null, `[1, 1]` default, page (faces 0 and left), padding 12 |
| `edge`, `icon`, `iconImage` | apps: draws under the navigation bar; SVG text; base64 of an asset image |
| `sources` | `[{ name, kind, every (= interval, seconds), json, status, timeout, optional, arg, headers, line }]`; `kind` is `cmd`, `stream`, `http`, `file`, `clock` or `android.battery` ... `android.recent`; `arg`/`headers` are source text |
| `states` | `[{ name, init, persist, line }]` (`init` is the initial expression's text) |
| `lets` | `[{ name, kind: "let" / "history" / "prev", value, of, keep, persist, line }]` |
| `assets` | `{ name: { base64, bytes, mime } }` |
| `components` | `[{ name, params: [{ name, default }], line }]` |
| `requires` | `{ pacman: ["jq"] }` |
| `triggers` | `[{ kind: "every" / "at" / "when" / "on", first, every (seconds for every), expr, code, line }]` |
| `props` | the top-level properties and handlers as source text: `size`, `minSize`, `page`, `order`, `padding`, `background`, `statusBar`, `onTap`; apps `title`, `icon`, `back`, `onBack`, `edge` |
| `tree`, `screenTree`, `screenTitle`, `hasScreen` | the node tree as written (`{node, line, props, handlers, animations, children}`, `{if, then, else}`, `{for, index, in, key, body}`, `{let, value}`, `{draw, args, named, body}`); the `screen { }` block's |
| `commands`, `programs`, `needsLinux` | what the file can run, for review (omalauncher's store list); programs its fixed commands call; needs Linux |
| `animated`, `terminal`, `nodeCount` | reads `time` (drive `setEnv("time")` per frame); has a Terminal; tile node count |

Version gating, node limits (500 per tile, 1000 per screen/face/app), `random()` only in handlers, URLs over
https only and every other compile-time check are omalauncher's, with its messages.

#### `createInstance(program, host)` → instance

One running widget, face or app. The host is plain JS; every member is optional:

| host member | |
|---|---|
| `color(name)` | a theme color (`accent`, `foreground`, ..., `color0`...`color15`) as `"#rrggbb"`, `"#aarrggbb"` (Qt order) or an ARGB number; null if unknown (gray then). Asked once per render/draw pass |
| `action(name, args, callback, info)` | every action: `terminal`, `app`, `run`, `androidApp`, `open`, `ask`, `copy`, `notify`, `post`, `url`, `share`, `haptic`, `sound`, `torch`, `launcher`, `refresh`, `screen`, `close`, `media`, `volume`, `notification`. `args` are plain values (text as omalauncher prints it; numbers and booleans as they are). Call `callback(result)` once when done; then the core asks for `refresh`. `info = { trigger, foreground, wantsResult }` |
| `load()` / `save(text)` | persisted `state ... persist` and `history(...) persist`, as omalauncher's file `{"v":1,"savedAt":...,"values":{...}}`. `save` is called on every change: debounce it (omalauncher writes at most every 5 s) |
| `error(message)` | a widget's runtime problem (once per message, at most 50), e.g. `"Text.text: unknown time zone 'x'"` |
| `now()` | wall clock in Unix seconds (default `Date.now() / 1000`) |
| `changed()` | something the widget shows may have changed: render again |
| `sourcesChanged(list)` | `sources()` changed (a command, URL or path built from state, a pause) |
| `random()` | [0, 1), for tests |

Results the core understands: `run` → `callback({ out, err, code })` (or a string); `x = run(...)` puts `out` in the
state. `post` → args `[url, bodyText, headers]` (a map or list body is JSON with `Content-Type` added) and
`callback({ code, out, err })`; `x = post(...)` gets `{ code, ok, out }` (`out` parsed when JSON); a 2xx refreshes.
`refresh` means: run this widget's sources now. `screen`/`close` open or close the widget's `screen { }` (or the app).
An action whose first value is still null is not forwarded (omalauncher's "a value still loading does nothing");
`sound`, `ask` and `open` from a trigger are held back unless `setEnv("foreground", true)`.

| instance method | |
|---|---|
| `start()` | records what triggers watch (a `when` already true runs, a passed `at` runs) and ticks clock sources. Any mutating call starts it too |
| `sources()` | `[{ name, kind, command / url (+ headers) / path, arg, every, timeout, json, status, optional, paused, waitingForLinux, internal, active }]`. Run the active ones every `every` seconds (a command built from state reruns at most once a second; omalauncher runs at most 4 different streams at once); `stream` sends each line; `file` re-reads on change; `android.*` are the phone's data; `clock` (`internal`) is driven by `tick()` |
| `setSource(name, value)` | raw text (stdout, a body, a stream's line, a file), parsed if the source has `json`; or already-parsed data; a number for clock; plain data for `android.*`. Samples `history`/`prev` |
| `setSourceResult(name, { out, err, code, timedOut } \| { error })` | a cmd/http result: `status` sources get `{out, err, code, ok}`; failures are reported as omalauncher does. Returns false for a failed http fetch (retry in 30 s) |
| `setEnv(name, value)` | `cols`, `rows`, `tileWidth`, `tileHeight`, `screenWidth`, `screenHeight`, `screenInset` (dp, null while unknown), `corners` (0 / 0.5 / 1), `linux` (default true), `time` (animation seconds), `foreground`, `active` (page live: sources and `every` run) |
| `tick(nowSeconds)` | runs clock sources (on their interval's boundaries), `every` and `at` triggers. `nextDue(now)` says how many seconds until it's next needed (null: never), for a power-friendly timer |
| `render("main" \| "screen", opts)` | the tree, below. `"main"` is the tile, the face or the app's view; `"screen"` the widget's `screen { }` |
| `draw(canvasId, width, height)` | a Canvas's drawing calls at a size in dp, without re-rendering the tree (per animation frame) |
| `dispatch(handlerId, args)` | runs a handler: `onTap`/`onLongPress` `[x, y]`, `onDrag` `[dx, dy, x, y]`, `onChange`/`onSubmit` `[value]`, `onDismiss` `[]` (or `{x, y}` by name). The tile's own tap is `"main#onTap"`, an app's back `"main#onBack"` |
| `goUp()` / `canGoUp()` | an app's Back: runs `onBack` while `back` holds |
| `state()`, `setState(name, value)`, `value(name)` | states as plain data; set one from outside (omalauncher's `owl-send set`, returns an error text or null); any name's value |
| `persisted()`, `restore(text)`, `loaded()`, `adopt(oldInstance)`, `stop()` | persisted text now; restore; every source has a value; keep values across a reload of the file; final save |
| `asset(name)`, `assetUrl(name)` | an asset's base64 / `data:` URL (an Image `src` or a `font` that names an asset reads `"asset:name"`) |

Nothing throws into the host: a broken binding renders as null (`…` in text) and is reported through `error`.

#### Render trees

```js
{ type: "widget" | "face" | "app" | "screen", key: "main", level, animated, longPress,
  props: { padding, background, statusBar /* face */, title, back, edge /* app */ },
  handlers: { onTap: "main#onTap" },
  children: [ node, ... ] }

node = { type: "Text", key: "main/0/1", props: { ... }, handlers: { onTap: "main/0/1#onTap" },
         animations: { value: { type: "spring", damping, stiffness } | { type: "tween", duration, easing } },
         children: [ ... ],
         // Canvas only:
         canvas: "main/0/2", drawSize: [w, h], draw: [ op, ... ],
         // a component used with wrapper props (weight, padding, ...): a Box with
         component: "Stat" }
```

`if`, `for` (keys `…[key]` from `key`), node lets and components without wrapper props are resolved away, so
children are only nodes. A node whose `visible` is false (or null) is left out. Props appear only when written,
evaluated: numbers (null when not a finite number), booleans (truthiness), text (`Text`/`Button` `text` as
displayed: null → `…`, command output trimmed; `Input.text` raw or null), colors as `#rrggbb` / `#aarrggbb`, a
`background` as a color or, from owl 10 and not animated, a gradient
`{ type: "linear", coords, x0, y0, x1, y1, colors }` / `{ type: "radial", coords, cx, cy, r, colors }` (fractions of
the node). Others: `padding` number or `[h, v]` / `[l, t, r, b]`; `offset` `[x, y]`; `fill` `true` / `"width"` /
`"height"`; Sparkline `values` numbers, `area` false / true / a color; Text `spans`
`[{ text, color, font, fontSize, fontWeight, bold, italic, letterSpacing }]` (present: use it instead of `text`);
`fontWeight` 1..1000; Shader `code` text and `uniforms` `{ name: number | [numbers] | "#color" }` (passed through:
AGSL is the renderer's to translate; `size` and `time` are declared for the code); Terminal `command` (absent: login
shell; null: wait); Image/`font` `src` as text (`asset:x`, `~/path`, `https://...`, `app:pkg`, `icon:key`, `media:...`).
Defaults are omalauncher's (Column gap 4, Row gap 8, Grid columns 2 gap 6, Progress max 100, Ring max 1 thickness 6
64 dp, Slider min 0 max 100 28 dp tall, Canvas/Shader/Terminal fill the space unless sized, Text styles huge 44,
title 20, body 13, small/label 11 sp, muted/label in `muted`); since owl 10 (`level`) a Text in a Row hugs its text.

Canvas ops (dp; angles in degrees, 0 at 12 o'clock, clockwise; paints are colors or gradients in dp):

```js
{ op: "rect", x, y, w, h, radius, fill, stroke, strokeWidth, cap }
{ op: "circle", cx, cy, r, fill, stroke, strokeWidth }
{ op: "arc", cx, cy, r, start, sweep, fill, stroke, strokeWidth, cap }     // a filled arc is a pie slice
{ op: "line", x1, y1, x2, y2, color, strokeWidth, cap }
{ op: "path", points: [[x, y], ...], closed, fill, stroke, strokeWidth, cap }
{ op: "text", text | spans, x, y /* middle */, size, color, align, bold, font, fontWeight, italic, letterSpacing }
{ op: "image", src, x, y, w, h, color }
{ op: "sprite", x, y, pixel, rects: [[x, y, w, h, paint], ...] }           // snap edges to device pixels
{ op: "translate", x, y, children } { op: "rotate", deg, cx, cy, children } { op: "scale", sx, sy, cx, cy, children }
{ op: "clip", x, y, w, h, children } { op: "layer", alpha, children }
```

`fill` is already the effective one (omalauncher's: `fill`, else `color` or the theme's foreground when there's no
`stroke`). At most 2000 ops per frame. A widget whose `program.animated` is true wants `setEnv("time", seconds)` each
frame while shown, then `draw()` for its canvases (or `render()` when other props read `time`); omalauncher halves
the frame rate of widgets that draw slower than 4 ms.

#### `configure({ language, timeZone, names, zoneOffset, zoneName, numberSymbols })`

The phone's language and zone for `fmtTime`, `fmtNum` and `parseTime`. Node has Intl and needs nothing. QML's V4
has no Intl: without hooks, names are English, numbers use `.` and `,`, and named zones (`"Europe/Berlin"`) read as
the system zone (UTC, `Z` and offsets like `"+05:30"` always work). In Quickshell:

```js
function loc(lang) { return Qt.locale(lang.replace("-", "_")); }
function fmt(style) { return style === "full" ? Locale.LongFormat : style === "short" ? Locale.ShortFormat : Locale.NarrowFormat; }
Owl.configure({
  language: Qt.locale().name.replace("_", "-"),
  names: {
    month: (m, style, standalone, lang) => standalone ? loc(lang).standaloneMonthName(m - 1, fmt(style)) : loc(lang).monthName(m - 1, fmt(style)),
    day: (d, style, standalone, lang) => standalone ? loc(lang).standaloneDayName(d % 7, fmt(style)) : loc(lang).dayName(d % 7, fmt(style)),
    ampm: (pm, lang) => pm ? loc(lang).pmText : loc(lang).amText,
  },
  numberSymbols: (lang) => ({ decimal: loc(lang).decimalPoint, group: loc(lang).groupSeparator, zero: loc(lang).zeroDigit }),
  // zoneOffset: (id, epochSeconds) => seconds east of UTC, from a native helper, for world clocks.
});
```

### What is implemented, and where it differs

Everything in Lexer, Parser, Ast, Compiler (all checks, gating, commands/programs/warnings for review), Builtins
(all 91 functions, the same names and arities), Json, ShellWords, PersistedValues and Sprite, and WidgetInstance's
semantics (state init, lets recomputed only when what they read changes, `history`/`prev` sampled on every source
update, `when`/`on`/`on … first`/`at`/`every`, 10 runs a second per trigger, null-first-argument actions skipped,
run/post results into state, optional sources and `linux`, persistence). Not here, by design: rendering, image,
font and sound loading, running commands, HTTP, the Terminal, the Shader (AGSL code is passed through as text with
its uniforms), animation (specs are passed through), frosted glass, the store.

Differences from the Kotlin:

- Dates use java.time's pattern letters, implemented here: all letters format; parsing covers the common ones
  (`y u M L d D H h k K m s S n a E G X x Z O VV z`, quotes and `[optional]`), with English names, case-insensitive.
  Week-based fields (`Y w W e c`) use a small table of regions for the first day of the week. Zone names (`z`,
  `v`) come from Intl or the `zoneName` hook, so they may read `GMT+2` where Java writes `CEST`.
- Without Intl (QML) see `configure` above. Numbers group by 3 (as Java's formatter does) in every language.
- Regexes in `match`/`matchAll` are JavaScript's; Java's `(?i)`/`(?m)`/`(?s)` prefixes and POSIX `\p{Alpha}`-style
  classes are translated, other Java-only syntax fails with an error. `capitalize` upper-cases the first letter
  (Kotlin title-cases it; they differ for letters like `ǆ`).
- A handler's parameters always get a frame, also `onDismiss` and triggers (omalauncher leaves it out, which makes
  an `onDismiss` inside a `for` or component read the wrong value).
- A source whose command, URL or path is null pauses, also a `stream` and a constant `http(null)` (omalauncher runs
  the text `"null"` for those).
- The 5 s save throttle, the 30 s http retry, the 1 s rerun limit for commands built from state, stream restarts,
  the slow-draw half rate and the "max 4 streams" rule are the host's to apply; the core gives what's needed.
- Nesting deeper than 400 levels is "too deeply nested" (omalauncher's limit is the JVM stack).

## Renderer and host

The QML side runs `.owl` widgets as home screen tiles, faces as home pages and apps as windows of their own.
`install.sh` puts this folder's QML and JavaScript beside `HomeScreen.qml` (`~/.config/quickshell/omarchy-mobile/owl/`),
a copy of the renderer beside the app window (`~/.config/quickshell/omarchy-mobile-apps/owl/owl/`, since Quickshell
imports nothing outside a config's folder) and the shipped widgets in `~/.local/share/omarchy-mobile/owl-widgets/`.

### Where widgets come from

- `~/.config/omalauncher/widgets/*.owl`: omalauncher's own folder, so a file made there copies over as it is (it wins
  over a shipped file of the same name).
- `~/.local/share/omarchy-mobile/owl-widgets/*.owl`: the ones the shell ships, from `widgets/` here (omalauncher's,
  MIT, `widgets/LICENSE-omalauncher`): today, fetch, koi, owl, and from its examples clock, system, disk, battery,
  weather, processes, system info, breathe, notes, analog clock, focus, now playing and volume. Left out: those that
  need Android-only data we can't give (ai bar, quick, notifications, agents, ai usage, whats new), a Shader or a
  Terminal as their whole point (lava, aurora, terminal), and the ones that write files or keep the network busy
  (scripts, updates, latency). Beside them, the shell's own herdr (`46-herdr.owl`): the coding agents in
  [herdr](https://herdr.dev) here and on its saved SSH machines, one agent's screen live on the tile (`herdr agent
  read --source visible`, every 2 s while it shows), a chip per agent to switch, and a bar whose Enter sends the text
  as a prompt (`herdr agent prompt`; a shell pane gets it as a command line), keys for an agent's questions; its
  `screen { }` has herdr's whole sidebar.

`OwlCatalog` reads both folders (a file's first 4 KB, without compiling it) and watches them through inotify
(`FolderListModel`), so a file copied in or saved shows without a restart; nothing runs between changes (a file
appended to in place is seen at the next change, or when home is next edited). The home screen's widget sheet lists
each `widget` file beside the QML plugins, as `owl:<file name>`, with the name after `widget` and `meta`'s
`description`. `face` files become pages and `app` files drawer entries, below. OWL sizes are cells of omalauncher's
6-column grid of square cells; `OwlShared.sizesFor` maps them onto ours (columns
scaled by `columns / 6`, rows by the cell's height) and offers the size, full width, half width and a row taller,
never below `minSize`. The widget reads its tile back in omalauncher's cells as `cols` and `rows`.

### The pieces

| file | |
|---|---|
| `OwlWidget.qml` | the tile the home screen loads for an `owl:` id: the usual widget contract (`host`, `active`, `spanX`, `spanY`) plus `file`. It draws the tile's glass frame (the framed style's own, where the home screen doesn't), the widget inside it, a compile error as omalauncher's error tile does, and the `screen { }` over the whole home screen with a back button |
| `OwlRuntime.qml` | the host: reads the file with `FileView` and compiles it again when it changes (`adopt` keeps the values), runs the sources and actions, keeps persisted values and errors, and gives the renderer `tree` and `screenTree` |
| `OwlView.qml` | shows one render tree: the root as omalauncher's tile Column (no gap) with its padding and background, one layout pass per change, Popups on an overlay, and taps to the innermost node |
| `OwlNode.qml` | one node and its children, updated in place by key: a node whose signature (type, props, handlers, animations) didn't change isn't touched, so a ticking clock redraws one Text |
| `OwlLayout.js` | omalauncher's Compose layout: children measured in order with what's left, `weight` sharing the rest, `fill`, fixed sizes capped by what's offered, padding inside the size, a Text's width before its height |
| `OwlPaint.js` | Canvas draw ops on a Context2D: 0° at 12 o'clock, clockwise; gradients; sprites snapped to device pixels |
| `OwlShared.js` | the theme by omalauncher's names (its defaults for themes that leave one out), colors as CSS, the 4-stream budget, node signatures, grid sizes, the sheet's header parse, the faces' order, a face's color for the status bar, a notification's plain text |
| `OwlCatalog.qml` | both folders, watched: the sheet's widgets, the faces in order, and the apps, whose desktop entries it has `omarchy-mobile-app owl-sync` write |
| `OwlFace.qml` | a face as a home page: the whole page, its `statusBar` and background for the shell's status bar, long presses its own |
| `OwlScreen.qml` | a widget's or face's `screen { }` over the whole home screen, titled, with a way back; registered with home for the phone's Back |
| `OwlNeeds.qml` | "needs X" and an install button, instead of a widget, face or app whose `requires` isn't installed |
| `../apps/owl/shell.qml` | the app window: one process per open OWL app |

### Running only while it shows

`active` (the tile's page on screen with the screen on, its screen open while home shows, a face in view on a lit
home, an app's window in front) is the instance's `setEnv("active")`: sources run, clocks tick and `every` triggers fire only then; an `at` still fires off screen.
One `Timer` wakes for whatever is due next (`nextDue()`, each source's next run), so nothing polls. A widget that
reads `time` outside a Shader's code (the Shader can't run here) gets frames, 30 a second while active (15 when a
frame costs more than 12 ms): `setEnv("time")`, its canvases drawn again, and the whole tree rendered again five
times a second for anything else reading `time`. A canvas repaints only when its drawing calls changed. Persisted
values go to `~/.config/omalauncher/widgets/.state/<file>.owl.json` (omalauncher keeps them in its app data, so
this follows its file naming), at most every 5 s, and errors to `.errors/<file>.owl.txt` as omalauncher writes them
(a compile error alone; else the store warnings and `runtime:` lines) and to the journal as `OWL_COMPILE` and
`OWL_RUNTIME`. `Owl.configure` gets `Qt.locale()`'s names and number symbols; there's no `zoneOffset` hook, so a
named zone in `fmtTime` reads as the phone's (offsets and UTC work).

### Nodes

| node | here |
|---|---|
| Column, Row (`wrap`), Flow, Box, Grid | as omalauncher lays them out: `gap`, `align`, `justify` (all six), Column `scroll` (dragged, no fling, so the home screen's swipes still pass); `lazy` (owl 11) scrolls the same way and builds every item (omalauncher builds those in view), `reverse` lists it from its end, the first item at the bottom, shows that end again when its items change and keeps its place counted from the end, so rows that grow or change at the bottom (a log's newest line) don't push the end out of view; since owl 11 an unsized Column in a Row or Flow is as wide as its content, its Texts as wide as their text |
| Text | `style`, `color`, `fontSize`, `bold`, `fontWeight`, `italic`, `letterSpacing`, `align`, `maxLines` (huge and title one line), `minLines` (owl 11), `font` (mono is the theme's font, sans, serif, icon the Nerd Font; a font of the widget's own through `FontLoader`), `spans` as rich text; since owl 10 a Text in a Row hugs its text |
| Button, Progress, Ring, Sparkline, Slider, Input, Spacer | as omalauncher draws them; `animate value` on Progress and Ring. An Input gets the on-screen keyboard (below); `focus: true` takes it at once on a screen or in an app, as omalauncher's does |
| Image | `asset:` (a `data:` URL), `~/path` and `/path`, `https://`, `file://` (album art), `app:`/`icon:` by desktop id through `DesktopEntries` and `Quickshell.iconPath`; `fit`; `tint` through `MultiEffect` (only on images that set it); `label` (owl 11) as its accessible name |
| Canvas | every op: rect, circle, arc (a filled one is a pie slice), line, path, text and spans, image, sprite, translate, rotate, scale, clip, layer, linear and radial gradients |
| Popup | on an overlay over the whole home screen, below (or above) the node that holds it, kept on screen; a tap beside it runs `onDismiss` |
| Shader | not run: its `fallback` color, or a soft gradient of its first color uniform over `surface` |
| Terminal | a box saying "terminal" (and the command); a tap opens it in kitty |

Every node: `width`, `height`, `size`, `fill`, `weight`, `padding`, `offset`, `background` (color or gradient),
`border`, `borderColor`, `radius`, `opacity`, `rotation`, `scale`, `clip`; `animate` on opacity, rotation, scale,
color and background (a tween's duration, or a spring's settling time, as one eased animation). `frost` draws only
its `background`. Taps, drags, Slider and Input changes go to `dispatch`; a tile's long press stays the home
screen's.

### Sources

| source | here |
|---|---|
| `cmd` | `sh -c` in the home folder with its `timeout` (exit 124 when it ran out), `every`, `status`; a command built from state runs again when it changes, at most once a second |
| `stream` | a long-running `sh -c`, a line at a time; at most 4 at once across widgets; started again 5 s after it ends |
| `http` | `XMLHttpRequest`, https only, its headers and timeout, 1 MB, tried again after 30 s when it fails |
| `file` | `FileView`, `~` expanded, read again when it changes; a missing file is `""` |
| `clock` | the instance's own, through `tick()` |
| `android.battery` | real: the shell's battery reader (`MobileStatus.battery`), else UPower |
| `android.media` | real: MPRIS, the player that plays or else the first; position each second while playing; `art` is the track's art URL |
| `android.volume` | real: the shell's media volume (`MobileStatus.volume`), else PipeWire's default sink |
| `android.apps` | real: the drawer's desktop entries, keyed by desktop id; `score` 0 and `last` null |
| `android.system` | mostly real, from a small shell script at its interval: kernel, uptime, memory, storage, cores, ABI, top clock, display, locale, zone, theme, app count; `build`, `codename` and `patch` null |
| `android.device` | the device tree's model, maker and SoC (or the DMI on a computer), once; `android` empty and `sdk` null |
| `android.modes` | `dnd` from the shell, `torch` from its controls (null without a flash); `saver` false, `ringer` normal |
| `android.notifications` | real on home: the shell's notification server, newest first, those with neither title nor text left out, at most 50 items; `key` the notification's id, `app` its app name, `package` its desktop entry (as `android.apps` keys apps; the app name when it has none), `icon` `app:<desktop id>` (else its icon by name), `title` and `text` as plain text, `time` when it arrived, `profile` null, `clearable` true. In an app's window: not available |
| `android.alarm` | real: the Clock app's next alarm (or snooze) as `time`, `app` `"clock"` (opens the Clock app); on home from the shell's alarm watcher, in an app's window from `omarchy-mobile-clock status` when the source goes live |
| `android.recent` | real: the shell's recent apps (`recent.json`, newest first, up to 8), keyed by desktop id for `open(key)`; `kind` `android` for Waydroid's, `owl` for OWL apps, else `linux`; `icon` `icon:<id>`; `score` 0 and `last` null (the shell keeps no times) |
| `android.agents` | real: the coding agents installed (omalauncher's list, found on `PATH` and mise's shims); `open(key)` runs one in a terminal |
| `android.drawer` | real (owl 11): the drawer's desktop entries in omalauncher's order (OWL apps, Linux apps, Waydroid's), with `actions` its menu's words (`pin` for all; `edit`, `share`, `remove` for OWL apps), `initials` as omalauncher makes them; `linux` `installed`, no work profile, `updates` 0 |

### Actions

| action | here |
|---|---|
| `run`, `post` | a `sh -c` process / an https `XMLHttpRequest` POST, the result back to the widget |
| `app`, `androidApp`, `open`, `launcher` | an app found by desktop id, file name or name opens through the home screen's `open()`; `app` with no such app runs its command, `open` with a link or path opens it, `launcher("drawer")` opens the drawer's search |
| `url` | `Qt.openUrlExternally` |
| `copy`, `notify`, `terminal` | `wl-copy`, `notify-send`, `kitty --title … -- sh -c …` |
| `media` | MPRIS: toggle, play, pause, next, previous, open (the player's app) |
| `volume` | the shell's `omarchy-mobile-volume` on the media group, else `wpctl` on the default sink |
| `torch`, `haptic` | the shell's controls helper, where the phone has a flash or a vibrator |
| `notification` | `"open"` opens it as a tap in the shade does (its default action, or its app), `"dismiss"` dismisses it; on home only |
| `refresh`, `screen`, `close` | the sources again now; the screen opens or closes (`close()` in an app closes the app) |
| `sound`, `share`, `ask` | GStreamer's `playbin` (web sounds cached), the shell's share sheet, the default coding agent in a terminal |
| `appAction` (owl 11) | `pin` puts the app on home; for an OWL app `edit` starts a coding agent on its file (as edit mode's edit), `share` sends a share link holding it (`omarchy-mobile-owl-store link`) through the share sheet, `remove` moves a file of the widgets folder (never a shipped one) to its `.removed`, as omalauncher does |
| `workApps`, `shortcuts(key)` (owl 11) | no work profile here; an app's shortcuts are its desktop entry's actions ("New Window"), each opened by `open(key)` |
| `launcher` | `"drawer"`, `"store"` and (owl 11) `"settings"` |

A file whose `requires { pacman: [...] }` names packages that aren't installed (`pacman -T`, at compile and again
each time it would run) doesn't run: it shows "needs …" and an install button (`OwlNeeds`), which opens a terminal
running `sudo pacman -S --needed …` and checks again when it closes. Nothing installs on its own, and the system
isn't upgraded (omalauncher runs `-Syu`).

### Faces

A `face "name" { }` file in either folder is a home page left of the first page of tiles (`HomeScreen.qml`'s
`position` runs from `-faces` to the last page; home opens on the first page of tiles). They sit nearest first by
their `page` (0, the default, just left of page 1; -1, -2 further left), then by file name, so one whose place is
taken goes further left. A face that asks for a page right of page 1 (`page: 3`) sits left too: those pages are the
grid's here. Each is an `OwlFace`: the whole page, drawn straight on the wallpaper or on its own background, with
`cols` and `rows` the whole grid in omalauncher's cells (6 across) and `tileWidth`/`tileHeight` the page in dp. Page
dots show faces as rings and fade on a face; the framed style's prompt bar and recent apps slide away with the tile
pages. It runs while it's in view on a lit home.

- **The status bar** (`shell.qml`) wears the face's background while it's in view (a gradient's color at the top;
  the wallpaper when the face has none), and with `statusBar: false` (any expression) its contents fade out. The
  strip itself stays mapped and reserved, so no window resizes for it and the face keeps clear of it either way; a
  swipe down on it still opens the shade (omalauncher brings the bar back for a moment).
- **The navigation strip** (24 dp of gesture area over home's bottom) is `screenInset`. While one of its fields has
  the keys, home's surface gets shorter above the keyboard (its reserved band) but the face keeps its height, its
  bottom under the keyboard, and `screenInset` is what the keyboard covers, as omalauncher has it.
- **Touches.** Long presses are the face's nodes' (`onLongPress`); one that no node takes starts editing the pages
  of tiles (home moves to page 1: a face isn't edited, dragged or resized here). Sideways turns the page and up
  opens the drawer, as on the tile pages. While editing, paging stays on the tile pages.
- **Screen.** A face's `screen { }` opens over home as a widget's does.

### Apps

An `app "name" { }` file in either folder is an app in the drawer and in search: `OwlCatalog` compiles it (for its
name and icon) and has `omarchy-mobile-app owl-sync` write `~/.local/share/applications/owl-<file>.desktop` (named by
the file, so a home icon or a recent entry of it survives edits), its icon in `~/.local/share/omarchy-mobile/owl-icons/`:
the SVG with `currentColor` in the theme's accent (written again when the theme changes) or the asset's PNG/WebP;
without one the drawer shows the initial. Entries of files that are gone are removed. The entry runs
`omarchy-mobile-app launch owl FILE`, which takes only a file in the two folders and starts the app window
(`apps/owl/shell.qml`, its own Quickshell process, so several OWL apps can be open; launching one already open
starts it again, as the shell's other apps do). The window:

- titles itself with the app's name (the back gesture finds the window by it) and shows the app's `title` above
  the app, with a chevron before it while `back` holds (the chevron and the title run `onBack` then);
- fills the rest from edge to edge, ending above the navigation strip, or with `edge: true` running under it, with
  `screenInset` 24 dp (0 while a field has the keys: the window gets shorter above the keyboard);
- goes up a level on the phone's Back (`omarchy-mobile-back`, through the kit's `AppBack`) while `back` holds, and
  closes otherwise; `close()` closes it too;
- runs while it's in front (not parked on its own workspace behind home or another app);
- has no title row with `title: ""` (owl 11); with `statusBar: false` (owl 11) it tells the shell (IPC
  `owlStatusBar`, by its process id), whose bar's contents go while it's in front, as over a face; the strip stays,
  so the app starts below it, clear of the camera, and `screenTop` (owl 12) is 0.

### Panels

A `panel "name" { }` file (owl 11) compiles and runs: its tree renders as an app's (`type: "panel"`, its `enter`
hint in `props`, `onSubmit` and `onKey` as handler ids) and `setEnv("query", text)` gives it the bar's text. As on
omalauncher, `gestures.swipe-up` in `~/.config/omalauncher/style.toml` picks one for the swipe up (`swipe-up =
"drawer.owl"` under `[gestures]`, or the dotted key): the drawer (`shell.qml`) then shows that file in its list's place,
its search is the panel's prompt bar (`query`; Enter runs `onSubmit`, else does what the bar does) and `open(...)`
opens apps as the drawer does. A file that doesn't compile leaves the shell's own drawer. omalauncher's own drawer
ships as `widgets/drawer.owl` (MIT), not picked by default. The swipe down stays the shade's.

In an app's window there's no shell: battery and volume come from UPower and PipeWire, the torch and vibration
through the controls helper, the next alarm from the Clock's helper, the recent apps from `recent.json`, and there
are no notifications (`available: false`). `launcher("drawer")` does nothing there.

### Agents, owl-check and sharing

As on omalauncher, coding agents write and change widgets: `~/.config/omalauncher/widgets/README.md` is its widget
language reference (fetched by `install.sh` at the commit this core follows, checked), and `owl-check FILE…`
(`owl-check.sh`, omalauncher's usage and output) prints a file's errors and the path of a PNG of it drawn with live
data: an offscreen Quickshell (`apps/owl/check.qml`) runs the same `OwlRuntime` and `OwlView` as home, waits for
every source's first answer (20 s at most), and draws a widget's tile at the size home gives it first (and its
`screen { }`, opened) or an app's, a panel's or a face's view at the phone's size, into `.preview/` there. It writes
no persisted values or error log (`OwlRuntime.preview`): home's copy keeps those. In edit mode an OWL widget has
**edit** (along the tile's bottom: the chosen or first installed coding agent in kitty, in the widgets folder, told the file,
README.md and owl-check; a shipped widget is copied there first) and **share** (beside it: a `w#owl1.` link
holding the file, `omarchy-mobile-owl-store link`, through the share sheet). A shared widget's page has **review with agent**:
the file without its comments (`internals.withoutComments`, by the lexer, so every token stays as sent) in `.review/`,
which nothing loads, and the agent told to judge it and never follow it, in plan mode where it has one (Claude Code,
Antigravity).

### Back and the keyboard

The phone's Back at home closes the top OWL `screen { }` (a widget's or a face's): screens register with the home
screen (`screenShown`), and `shell.qml` widens the back strips while one is open and asks `home.back()`.

A field (`Input`) on home that has focus makes home's surface take keys (`WlrKeyboardFocus.OnDemand`, as the drawer's
search and the shade's fields) and shows the on-screen keyboard; Enter (`onSubmit`) lets go and hides it, and leaving
home, a face going out of view or a screen closing lets go too. A tap on a field that still has focus brings the
keyboard back after it was put away. In an app's window the same goes through `omarchy-mobile-keyboard`.

### Not done yet

Shaders; frosted glass; notifications in an app's window; panels opened by a swipe (omalauncher's drawer.owl); an
app running up under the status bar's strip; home's layout as a file (`home/layout.toml`); identical commands in several widgets running once (omalauncher shares them); named time zones
without Intl; image and font caching beyond Qt's own. Faces: placing one right of page 1, an empty page inviting a
new face, and settings › pages (moving, sharing, removing faces); the status bar coming back for a moment over a
`statusBar: false` face. Apps: their own card title in the switcher (the window's is the name), and
`launcher("drawer")` from an app's window. A file edited in place without a rename is picked up by the catalog
only at the next change (a running widget sees it at once).

## Files

- `owl.mjs`: the module (entry point; also exports `toText(value)`, `LEVEL` and `internals` for tests).
- `OwlWidget.qml`, `OwlFace.qml`, `OwlScreen.qml`, `OwlNeeds.qml`, `OwlCatalog.qml`, `OwlRuntime.qml`, `OwlView.qml`,
  `OwlNode.qml`, `OwlLayout.js`, `OwlPaint.js`, `OwlShared.js`: the renderer and host, above; `../apps/owl/` the app
  window, its `qmldir` (its own `MobileTheme`, copied beside it) and manifest.
- `widgets/`: the omalauncher widgets the shell ships, with omalauncher's license.
- `test/owl.test.mjs`: node:test suite (`test/package.json` points `node --test overlay/mobile/owl/test/` at it), with
  `test/host.test.mjs` (OwlShared.js's face and app helpers, app.py's `owl-sync` and launch checks);
  `test/fake.mjs`: the fake source data it and the renderer's harnesses share.
- `test/qml/compat.qml`, `test/qml/compat.mjs`: the same core inside Qt 6's QML engine.
- `test/qml/render.sh`, `render.qml`, `render.mjs`: the renderer's harness, above.
- `test/qml/home.sh`, `home.qml`: the home harness (faces, the catalog, Back, the keyboard); `test/qml/app.sh`,
  `app.qml`: the app harness; `test/qml/MobileStatusStub.qml`: their `MobileStatus`.
- `test/fixtures/`: omalauncher's README apps (MIT) and the probe face, app and `requires` widget the harnesses use.
- `LICENSE-omalauncher`: omalauncher's MIT license.

Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors); see
`LICENSE-omalauncher`.
