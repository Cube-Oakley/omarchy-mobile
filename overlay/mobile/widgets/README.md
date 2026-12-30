# Home screen widgets

Widgets come in two kinds: QML plugins, below, and omalauncher's OWL widgets,
one `.owl` file each (`../owl/README.md`).

## QML plugins

A widget is a folder in `~/.local/share/omarchy-mobile/widgets/` (the shell's
`install.sh` puts `clock/` and `system/` there; an app's installer can add
its own):

- `manifest.json`: `{"id", "name", "description", "sizes": [[w, h], ...]}`,
  sizes in grid cells, the first being the one offered first. Editing the
  home screen lists every widget found. A tap on a widget while editing
  selects it, and the handles on its edges and corners resize it in whole
  cells: to the nearest of its sizes, or, with `"minSize": [w, h]` in the
  manifest, to any size from that up (the widget lays itself out for any
  `spanX` and `spanY`). Sizes are cells of the 4-column grid; on a 5- or
  6-column grid the same shapes are offered scaled up as well (4 x 2 is
  also 6 x 3 on 6 columns). OWL widgets resize from their own `minSize` up,
  as on omalauncher.
- `Widget.qml`: the root item fills its cells. It must declare these, which
  the home screen sets:
  - `property var host`: the home screen. `host.open(appId)` opens an app
    (from the widget, with the launch animation), `host.weather` is the
    shell's weather (what `omarchy-mobile-weather status` prints),
    `host.weatherWanted()` asks for it when old, `host.weatherOpened()`
    shows the forecast.
  - `property bool active`: true while the widget's page is on screen and
    the screen is on. Fetch, tick and animate only then; nothing runs
    while an app is in front, the drawer is open or the screen is off.
  - `property int spanX`, `property int spanY`: its size in cells, to lay
    itself out for each size.

`import OmarchyMobile` gives `MobileTheme` (colours, font, corner radius) and
the shell's controls. While the home screen is being edited, a widget takes
no input.

## OWL widgets

An `.owl` file in `~/.config/omalauncher/widgets/` (omalauncher's own
folder, so its widgets copy over unchanged) or in
`~/.local/share/omarchy-mobile/owl-widgets/` (the ones the shell ships) is a
widget too, listed in the sheet as `owl:<file name>` with the name and
`meta { description }` it declares. Its sizes are omalauncher's 6-column
cells mapped onto this grid. The home screen loads `owl/OwlWidget.qml` for
it with the same `host`, `active`, `spanX` and `spanY`, plus `file`; that
runs the file only while `active`, as above, and draws it in a tile's frame.
Saving the file applies it at once; a file that doesn't compile shows why
in its tile and in `~/.config/omalauncher/widgets/.errors/`. Both folders
are watched, so a file copied in shows without a restart.

The same folders hold omalauncher's other two kinds, which aren't tiles and
aren't listed in the sheet: a `face "name" { }` file is a whole home page
left of the first page of tiles, and an `app "name" { }` file an app in the
drawer that opens in a window of its own (`../owl/README.md`, Faces and
Apps).
