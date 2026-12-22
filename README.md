# hyprland-xmas

New Year effects plugin for Hyprland 0.57 (C++ and OpenGL). Current stage: falling snow with parallax and cursor wind, and a garland hung on the focused window.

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
| `idle_timeout` | 60 s | stop animating without input, 0 never |
| `density` | 0.45 | 0–1 |
| `size` | 1.0 | 0.3–3 |
| `speed` | 1.0 | 0–4 |
| `wind` | 12 px/s | -300–300 |
| `cursor_wind` | 1.0 | 0–10 |
| `cursor_push` | 90 px | 0–400 |
| `fps` | 30 | 10–240 |
| `garland` | true | needs window borders enabled |
| `garland_slack` | 0.5 | 0–1 |
| `garland_density` | 1.0 | 0.5–1.8 |
| `garland_glow` | 0.55 | 0–1 |
| `garland_wire` | 0 | 0 copper, 1 green |
| `garland_seed` | 3 | rehang variant |
| `garland_fps` | 15 | 5–60 |

```lua
hl.config({ plugin = { xmas = { density = 0.6, wind = 30 } } })
hl.bind("SUPER + F12", function() hl.plugin.xmas.toggle() end)
```

Rotated monitors are not handled yet.
