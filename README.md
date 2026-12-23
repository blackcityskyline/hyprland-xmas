# hyprland-xmas

New Year effects plugin for Hyprland 0.57 (C++ and OpenGL). Current stage: falling snow with parallax and cursor wind, and one garland strung through the gaps of the tiled layout.

## Try it

Run it in a nested Hyprland first. A crashing plugin takes the whole session with it.

```sh
make
hyprctl plugin load "$PWD/xmas.so"
hyprctl xmas toggle
hyprctl plugin unload "$PWD/xmas.so"
```

## Options (`plugin:xmas:*`)

| Option | Default | Range |
|---|---|---|
| `enabled` | true | |
| `snow` | true | |
| `pause_fullscreen` | true | |
| `full_redraw` | true | less CPU, more GPU; false redraws only around flakes |
| `density` | 0.45 | 0–1 |
| `size` | 1.0 | 0.3–3 |
| `speed` | 1.0 | 0–4 |
| `wind` | 12 px/s | -300–300 |
| `cursor_wind` | 1.0 | 0–10 |
| `cursor_push` | 90 px | 0–400, only with `melt` off |
| `melt` | true | the cursor catches flakes and they melt on it |
| `melt_time` | 0.9 s | 0.2–5 |
| `melt_radius` | 10 px | 2–60 |
| `spin` | true | swirl the cursor to speed up the snow |
| `spin_turns` | 3 | circles needed, 1–10 |
| `spin_boost` | 4 | fall speed at full swirl, 1–10 |
| `fps` | 30 | 10–240 |
| `garland` | true | one garland over the tiled windows |
| `garland_borders` | true | true: only windows with compositor borders; false: regardless of borders |
| `garland_focus` | true | lamps touching the focused window change colour |
| `garland_focus_color` | `0xff7fc8ff` | that colour |
| `garland_glow` | 0.55 | 0–1 |
| `garland_wire` | 0 | 0 copper, 1 green |
| `garland_seed` | 4 | rehang variant |
| `garland_fps` | 10 | 5–60 |

```lua
hl.config({ plugin = { xmas = { density = 0.6, garland_borders = false, garland_focus_color = "rgb(ff6a6a)" } } })
hl.bind("SUPER + F12", function() hl.plugin.xmas.toggle() end)
```

Rotated monitors are not handled yet.
