# Niri Shot

A screenshot tool **native to Niri**: a `wlr-layer-shell` surface on the
`overlay` layer, not an XDG window. That is why it has no window-open animation,
does not enter the tiling or the focus chain of workspaces, and **works from
Niri's overview**, capturing what is on screen at that moment.

## Usage

| Input | Action |
|---|---|
| Drag | Create the area / move it from inside |
| Edges and corners | Resize the area |
| Arrows / Shift+Arrows | Move the area 1 px / 10 px |
| `1` `V` | Move tool |
| `2` `R` | Rectangle |
| `3` `L` | Line |
| `4` `A` | Arrow |
| `5` `T` | Text |
| `6` `F` | Filled rectangle |
| `7` `H` | Highlighter |
| `8` `B` | Blur / redact |
| `Tab` / Shift+Tab | Switch tool |
| `C` / Shift+C | Next / previous color |
| Wheel, `[` `]` | Line width / text size |
| `Ctrl+Z` | Undo |
| `Ctrl+Shift+Z` or `Ctrl+Y` | Redo |
| `Backspace` / `Delete` / `E` | Delete the last annotation (undoable) |
| `Ctrl+A` | Select the whole screen |
| `Enter` | Save and copy |
| `Ctrl+C` | Save and copy |
| `Ctrl+S` | Save without copying |
| `Esc` | Cancel the drag / the text / exit |
| Right click | Cancel the drag / the text / exit |
| `?` / `F1` | Show or hide all keyboard shortcuts |

While typing text: `Enter` confirms, `Esc` cancels, `Backspace` deletes the last
character and `[` `]` change the font size.

Screenshots go to your XDG pictures directory plus `Screenshots` (for example
`~/Imágenes/Screenshots` on a Spanish system, `~/Pictures/Screenshots`
otherwise), named `niri-shot-YYYYMMDD-HHMMSS.png`. You can change it with
`--output-dir` or the `NIRI_SHOT_DIR` variable.

## Dependencies

On Arch/CachyOS:

```sh
sudo pacman -S --needed base-devel wayland cairo libxkbcommon wl-clipboard
```

`wayland-cursor` comes with `wayland`; `libpng` is pulled in by Cairo.
Notifications use `notify-send` when available (optional).

## Build and install

```sh
make
make install    # ~/.local/bin/niri-shot + .desktop entry
```

The binary is a single C executable; there is no extra language runtime.

## CLI

```
niri-shot                    Open the interactive overlay
niri-shot --output NAME      Capture that output (focused one by default)
niri-shot --output-dir DIR   Output directory
niri-shot --no-copy          Do not copy to the clipboard
niri-shot --no-notify        Do not notify
niri-shot --capture-test F   Capture the whole output to F and exit
niri-shot --smoke-test       Test overlay, draws and exits by itself
niri-shot --verbose          Debug logs
```

In `--smoke-test` the overlay opens for 2 seconds, sets an example selection,
draws a rectangle/line/arrow/text, tests undo/redo and saves the PNG to
`--output-dir` (or the default directory). It is useful to check the compositor
integration without touching the keyboard.
