# RTGI milestones

Goal: close as much of the gap to Lumen as Godot 3's GLES3 renderer allows,
with original code. Hardware ray tracing is out of scope (not available here).

| # | Milestone | State |
|---|---|---|
| 10 | History: per-pixel frame count, four-sample reprojection, clamp only on real change | Done, software renderer only |
| 11 | PC quality presets: screen probe spacing and ray count | Done, software renderer only |
| 12 | Open worlds, part 1: skip tiny distant objects, faster rebuilds | Done, software renderer only |
| 12b | Open worlds, part 2: spread rebuilds over frames, low detail far away | Partly done, software renderer only |
| 13 | Extra screen probes on thin objects and edges | Skipped: little to gain (see below) |
| 14 | Short range ambient occlusion | Done: Godot's SSAO already works |
| 15 | Reflection denoiser | Next |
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

## Milestone 12 results

`rendering/quality/rtgi/min_object_size` (default 0.02): an object is not traced
if its longest side is smaller than this times its distance. Glowing objects and
GridMap cells are always kept. 0 traces everything.

Test scene: 8000 cubes of 0.3, 1 and 2 units over 240 x 240 units, max distance
60. Unoptimized Linux build; an optimized build should take less time.

| | Traced objects | Geometry rebuild |
|---|---|---|
| Before (no skip, old cache layout) | about 3550 | not measured |
| No skip, new cache layout | about 3550 | about 50 ms |
| Skip, old cache layout | about 1600 | about 52 ms |
| Skip, new cache layout | about 1600 | about 31 ms |

The demo room image is unchanged. Rebuilds still happen in one frame.

## Milestones 13 and 14

13: In the demo room, about 0.02% of pixels had no screen probe on their own
surface, and about 0.3% with 17 thin poles added. Those pixels already use the
world probes, so a second set of screen probes is not worth its memory and
complexity for now.

14: No new code. Turn on `ssao_enabled` in the Environment. A radius of 0.5 and
intensity of 1 is a reasonable start.

## Milestone 12b results

Settings under `rendering/quality/rtgi` (0 turns each of the first three off):

- `build_triangles_per_update` (20000): new trees are built over several updates,
  nearest first.
- `proxy_object_size` (0.1): an object smaller than this times its distance is
  traced as its bounding box, in one average color.
- `cache_full_detail_distance` (16): farther surfaces get fewer cache texels.
- `surface_cache_texels` (262144): size of the surface cache.

Test: 4000 spheres (200 meshes) over 240 x 240 units, max distance 60, camera
driving 60 units. Optimized build, llvmpipe, 16 rays, screen probe gather off,
one run each. Old is the first three settings at 0.

| | Old | New |
|---|---|---|
| First rebuild | 292 ms | 29 ms, complete after three updates |
| Later rebuilds while driving | 54 to 86 ms | 21 to 40 ms |
| Worst frame (not drawn, CPU only) | 91 ms | 43 ms |

The two final images differ by 1 to 2 levels out of 255 on average. Faint square
patches show under some spheres with stand-ins.

Still limiting big worlds: each rebuild repacks and uploads the whole scene and
relights the whole surface cache; the node tree is scanned in full; at most 4096
instances and 200000 triangles; meshes past the budget are missing until a later
update; positions lose precision far from the origin.

## Quality presets

`rendering/quality/rtgi/preset`. Custom uses the single settings. The others
override them, and never switch on something the Environment has off.

| | Very Low | Low | Medium | High |
|---|---|---|---|---|
| Rays per world probe, at most | 32 | 48 | 96 | 256 |
| Screen probe spacing | 16 px | 8 px | 6 px | 4 px |
| Importance sampling | off | off | on | on |
| Reflections | off | on | on | on |
| Ray traced shadows | off | off | on | on |
| Probe visibility rays | on | on | on | on |
| Surface cache texels | 65536 | 131072 | 262144 | 524288 |
| Box stand-in size | 0.2 | 0.15 | 0.1 | 0.05 |
| Triangles built per update | 8000 | 10000 | 20000 | 40000 |
| Demo room, ms per frame | 394 | 481 | 584 | 669 |
| Difference from High, levels of 255 | 1.8 | 0.9 | 0.6 | - |

Demo room, 640x360, llvmpipe, optimized build, one run each. The Environment's
64 rays per probe applied, so High did not reach 256. Real graphics cards will
behave differently. GLES2 has no ray traced GI at any preset.

## Open outdoor scenes

| # | Milestone | State |
|---|---|---|
| A | Missed probe rays read the Environment's sky | Done, software renderer only |
| B | Rays pass through cut out foliage; two sided surfaces are lit on both sides | Done, software renderer only |
| C | Large meshes traced in more detail, no black patches from coarse copies | Done; faint patches remain on rolling terrain |
| D | Default distances raised from 10 / 40 to 20 / 60 | Done |
| E | No sky light in closed spaces | Done, software renderer only |

- `rtgi_sky_from_environment` (default on) uses a ProceduralSky or PanoramaSky
  background, times the background energy and `rtgi_sky_energy`. With any other
  background, or with it off, `rtgi_sky_color` is used as before. The sun disk
  of a ProceduralSky is left out and bright spots in a panorama are clamped:
  use a DirectionalLight for the sun.
- Closed spaces rely on `rtgi_probe_visibility_rays`. Turning it off lets sky
  light through walls.
- Surface cache patches larger than half the probe spacing are not used, so
  that outdoor light does not smear inside along ground that runs under a wall.
- Sun light seen through thin walls in the shadow map is not part of RTGI and is
  unchanged.
- These changes cost speed: on llvmpipe at 480x270, frames took 18% (open
  ground) to 77% (foliage canopy) longer. Not measured on a real GPU.
