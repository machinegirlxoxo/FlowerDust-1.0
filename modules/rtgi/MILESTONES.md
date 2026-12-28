# RTGI milestones

Goal: close as much of the gap to Lumen as Godot 3's GLES3 renderer allows,
with original code. Hardware ray tracing is out of scope (not available here).

| # | Milestone | State |
|---|---|---|
| 10 | History: per-pixel frame count, four-sample reprojection, clamp only on real change | Done, software renderer only |
| 11 | Quality presets: screen probe spacing and ray count, a phone preset | Next |
| 12 | Open worlds: update geometry gradually, skip tiny distant objects, low detail far away | |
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
