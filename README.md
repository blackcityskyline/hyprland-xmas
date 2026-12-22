# hyprland-xmas

New Year effects plugin for Hyprland 0.57 (C++ and OpenGL). Current stage: falling snow with parallax and cursor wind.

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
| `density` | 0.45 | 0–1 |
| `size` | 1.0 | 0.3–3 |
| `speed` | 1.0 | 0–4 |
| `wind` | 12 px/s | -300–300 |
| `cursor_wind` | 1.0 | 0–10 |
| `cursor_push` | 90 px | 0–400 |
| `fps` | 60 | 10–240 |

```lua
hl.config({ plugin = { xmas = { density = 0.6, wind = 30 } } })
hl.bind("SUPER + F12", function() hl.plugin.xmas.toggle() end)
```

Rotated monitors are not handled yet.
