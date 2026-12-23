# hyprland-xmas

New Year effects plugin for Hyprland 0.57 (C++ and OpenGL). Current stage: falling snow with parallax and cursor wind, drifts on window edges, and one garland strung through the gaps of the tiled layout.

## Try it

Run it in a nested Hyprland first. A crashing plugin takes the whole session with it.

```sh
make
hyprctl plugin load "$PWD/xmas.so"
hyprctl xmas toggle
hyprctl plugin unload "$PWD/xmas.so"
```
The wallpaper preparation tool is `xmas-prep` (`tools/xmas-prep`). CLI:

```sh
xmas-prep wallpaper.png              # prepare now
xmas-prep status                     # cache, model, sidecar, hook status
xmas-prep install-hook --fit fill    # register the skwd postProcessing hook
xmas-prep uninstall-hook             # remove the hook
```

The wallpaper preparation tool lives in `tools/xmas-prep` (with `tools/prep.py`). `make install-tool` installs it to `~/.local/bin/xmas-prep` and `~/.local/share/hyprland-xmas/prep.py`; `hyprpm.toml` runs that target on build/update.

## Wallpaper snow

Prepare a flat wallpaper (depth model, local offline inference):

```sh
tools/xmas-prep wallpaper.png
# tune foreground cutoff / monitor / fit:
tools/xmas-prep wallpaper.png --threshold 0.45 --fit cover --output LVDS-1
# skip the model and use your own mask or depth map:
tools/xmas-prep wallpaper.png --mask fg.png
tools/xmas-prep wallpaper.png --depth depth.png --depth-cutoff 0.5
```

If the wallpaper has a prepared **skwd drawing cache** (`~/.cache/skwd-wall-v2/drawing-v1/prepared`), the tool reuses its detailed lineart/depth/subject channels (or generates one with `skwd-wall-draw --device cpu`); otherwise it falls back to the local Depth Anything V2 model. Use `--no-skwd` to force the model, `--no-download` to forbid network, `--save-mask` to keep the mask. `tools/prep.py` is the lower-level mask -> contours converter.

The sidecar goes to `~/.cache/hyprland-xmas/current.json` and is hot-reloaded by the plugin. `wallpaper_mode = "always" | "empty" | "off"`.

## Default config

Every option with its default. Copy it into your config and change what you need.

```lua
hl.config({ plugin = { xmas = {
    enabled             = true,  -- master switch
    pause_fullscreen    = true,  -- hide the snow under fullscreen windows
    full_redraw         = true,  -- true: less CPU, more GPU

    -- snow
    snow                = true,
    density             = 0.45,  -- 0..1
    size                = 1.0,   -- 0.3..3
    speed               = 1.0,   -- 0..4
    fps                 = 30,    -- 10..240
    wind                = 12,    -- px/s, -300..300
    cursor_wind         = 1.0,   -- 0..10, gusts from cursor movement
    cursor_wind_follow  = true,  -- false: cursor does not change snowfall wind

    -- snowdrifts on the lower edges of windows
    drifts              = true,  -- they break off when a window moves or closes
    drift_max           = 16,    -- px, 4..60
    drift_rate          = 1.0,   -- 0..20, how fast they grow
    shovel              = true,  -- the cursor ploughs them
    drift_color         = "rgb(dce3ee)", -- lit side of lying snow
    drift_shade         = "rgb(9aaac6)", -- shaded side
    drift_opacity       = 0.86,  -- 0.1..1
    drift_ambient       = 0.5,   -- 0..1, how much snow on wallpaper and layers takes their light
    drift_place         = "window", -- window | screen: drifts on lower window edge or monitor bottom
    glint               = 1.0,   -- 0..5, sparkles catching on lying snow; 0 = none

    -- snow on wallpaper foreground contours (tools/prep.py makes the sidecar)
    wallpaper_mode      = "always", -- "always" | "empty" | "off"
    wallpaper_sidecar   = "~/.cache/hyprland-xmas/current.json",

    -- snow on wayland layers (optional)
    layer_drifts        = false,
    layer_edges         = "top",  -- top | bottom | left | right | both | all
    layer_rounding      = 8,      -- px
    layer_exclude       = "skwd-paper,depthscape:,wallpaper",

    -- cursor
    melt                = true,  -- catch flakes, they melt on the cursor
    melt_time           = 0.9,   -- s, 0.2..5
    melt_radius         = 10,    -- px, 2..60
    spin                = true,  -- swirl the cursor to speed up the snow
    spin_turns          = 3,     -- circles to start, 1..10
    spin_boost          = 4,     -- times faster at full swirl, 1..10
    cursor_push         = 90,    -- px, 0..400, works only with melt = false

    -- garland
    garland             = true,
    garland_borders     = true,  -- true: only windows with borders, false: all tiled windows
    garland_focus       = true,  -- tint the lamps touching the focused window
    garland_color       = "rgb(ffa726)",  -- amber   \ take turns
    garland_color_2     = "rgb(ff3b30)",  -- red     /
    garland_focus_color   = "rgb(10b4ff)",  -- blue  \ the same at the focused window
    garland_focus_color_2 = "rgb(2ef5a0)",  -- mint  /
    garland_focus_dim   = 0.25,  -- 0..1, how much lamps away from the focus dim
    garland_floating    = true,  -- floating windows get their own garland
    garland_glow        = 0.55,  -- 0..1
    garland_wire        = 0,     -- 0 the hue of the lamps, 1 green
    garland_wire_shade  = 0.4,   -- 0.05..1, how dark the wire is
    garland_seed        = 4,     -- 0..9999, another way of hanging it
    garland_fps         = 10,    -- 5..60
}}})

hl.bind("SUPER + F12", function() hl.plugin.xmas.toggle() end)
```

Rotated monitors are not handled yet.
