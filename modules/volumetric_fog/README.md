# Volumetric fog

- Global fog: enable `Volumetric Fog` on the Environment of a WorldEnvironment.
- Local fog: add a `VolumetricFogVolume` node and set its `extents`, `density`
  and `color`. `fill_interiors` lets a volume place fog indoors.
- Interiors are detected from the scene's meshes shortly after start. After
  geometry changes: `get_tree().call_group("volumetric_fog", "bake_interiors")`.
- Put characters and other moving meshes in the `fog_ignore` group.
- Fog cards: add a `FogCard` node where you want a wisp or bank. Set `size`,
  `density`, `color`, `emissive` and `wind`. Alpha and normal textures are
  optional. Cards draw over the volumetric fog and ignore its interior test.
- `Use Sky Light` colors the global fog with RTGI's sky color and energy, in
  place of the two fog colors.
- `Sun Scattering` lights the fog with the first visible DirectionalLight and
  shadows it behind opaque meshes, indoors too. It is traced on the CPU, so
  moving objects cast no shafts, and gaps smaller than the interior cell size
  blur. Lower that size for crisper shafts.

Limits: 16 volumes, 16 omni/spot lights, halos cast no shadows, transparent
surfaces are fogged by the depth behind them.
