# Volumetric fog

- Global fog: enable `Volumetric Fog` on the Environment of a WorldEnvironment.
- Local fog: add a `VolumetricFogVolume` node and set its `extents`, `density`
  and `color`. `fill_interiors` lets a volume place fog indoors.
- Interiors are detected from the scene's meshes shortly after start. After
  geometry changes: `get_tree().call_group("volumetric_fog", "bake_interiors")`.
- Put characters and other moving meshes in the `fog_ignore` group.

Limits: 16 volumes, 16 omni/spot lights, halos cast no shadows, transparent
surfaces are fogged by the depth behind them.
