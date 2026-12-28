# RTGI milestones

Goal: close as much of the gap to Lumen as Godot 3's GLES3 renderer allows,
with original code. Hardware ray tracing is out of scope (not available here).

| # | Milestone | State |
|---|---|---|
| 10 | History: per-pixel frame count, four-sample reprojection, clamp only on real change | Done, software renderer only |
| 11 | PC quality presets: screen probe spacing and ray count | Done, software renderer only |
| 12 | Open worlds: update geometry gradually, skip tiny distant objects, low detail far away | Next |
| 13 | Extra screen probes on thin objects and edges | |
| 14 | Short range ambient occlusion | |
| 15 | Reflection denoiser | |
| 16 | Radiance cache for distant light | |
| 17 | Lighting for translucent surfaces, particles and fog | |
| 18 | Fuller surface cache | |

## Milestone 10 results

Demo room, 256x192, llvmpipe, old filter -> new filter. Differences are in
8-bit color levels.

| Test | Old | New |
|---|---|---|
| Sun, still, change per frame | 0.081 | 0.086 |
| Night, still, change per frame | 0.153 | 0.121 |
| Sun, camera moving, error against settled | 5.01 | 3.53 |
| Night, camera moving, error against settled | 4.73 | 2.87 |

Reaction to the sun switching off was about the same. Not tested: a real GPU,
phone, Windows, moving objects.

Settings under `rendering/quality/rtgi`: `smart_history` (off gives the old
filter) and `history_frames` (default 10; higher is steadier and slower).

## Milestone 11 results

`rendering/quality/rtgi/preset`: Custom, Low, Medium or High. Custom uses the
single settings (`screen_probe_spacing`, `max_rays_per_probe`,
`screen_probe_importance_sampling`). A preset overrides those three.

| Preset | Probe spacing | Max rays per probe | Importance sampling | ms per frame | Difference from High |
|---|---|---|---|---|---|
| High | 4 px | 256 | on | 1073 | - |
| Medium | 6 px | 96 | on | 941 | 0.52 |
| Low | 8 px | 48 | off | 781 | 0.84 |

Demo room, 640x480, llvmpipe, one run each; differences are in 8-bit color
levels. Real graphics cards will behave differently.
