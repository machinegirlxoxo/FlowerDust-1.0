#ifndef VOLUMETRIC_FOG_H
#define VOLUMETRIC_FOG_H

#include "core/math/triangle_mesh.h"
#include "scene/3d/spatial.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"
#include "scene/resources/texture.h"

class MeshInstance;

// A box of fog placed by hand.
class VolumetricFogVolume : public Spatial {
	GDCLASS(VolumetricFogVolume, Spatial);

	Vector3 extents = Vector3(3, 1.5, 3);
	float density = 0.2;
	Color color = Color(0.45, 0.5, 0.55);
	float edge_softness = 0.3;
	bool fill_interiors = false;

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void set_extents(const Vector3 &p_extents) { extents = Vector3(MAX(p_extents.x, 0.01), MAX(p_extents.y, 0.01), MAX(p_extents.z, 0.01)); }
	Vector3 get_extents() const { return extents; }
	void set_density(float p_density) { density = p_density; }
	float get_density() const { return density; }
	void set_color(const Color &p_color) { color = p_color; }
	Color get_color() const { return color; }
	void set_edge_softness(float p_softness) { edge_softness = p_softness; }
	float get_edge_softness() const { return edge_softness; }
	void set_fill_interiors(bool p_fill) { fill_interiors = p_fill; }
	bool get_fill_interiors() const { return fill_interiors; }
};

// Internal node, one per viewport. Draws the fog of the Environment and of the
// volumes, and keeps it out of interiors. A grid over the scene's meshes is
// classified by casting rays: a cell with a roof above it and walls around it
// is indoors.
class VolumetricFogRenderer : public Node {
	GDCLASS(VolumetricFogRenderer, Node);

	enum {
		MAX_LIGHTS = 16,
		MAX_VOLUMES = 16,
		MAX_AXIS_CELLS = 256,
		MAX_CELLS = 400000,
	};

	RID instance;
	Ref<Mesh> quad;
	Ref<ShaderMaterial> material;
	Ref<Texture3D> interior_map;
	Ref<ImageTexture> light_data;
	Ref<ImageTexture> volume_data;
	Vector<ObjectID> lights;
	Vector<ObjectID> suns;
	PoolVector<Vector3> solid_faces; // Opaque triangles, which block the sun.
	Ref<TriangleMesh> solid_mesh;
	Ref<Texture3D> sun_map;
	Vector3 baked_sun_dir;

	Vector3 grid_min;
	Vector3 grid_size;
	int cells[3];
	Vector<uint8_t> interior;
	int frames_until_bake = 2;
	ObjectID baked_scene = 0;

	void _collect(Node *p_node, PoolVector<Vector3> &r_faces);
	void _add_mesh(const Ref<Mesh> &p_mesh, const Transform &p_xform, PoolVector<Vector3> &r_faces);
	bool _is_enclosed(const Ref<TriangleMesh> &p_mesh, const Vector3 &p_from, float p_length) const;
	Ref<Texture3D> _make_map(const Vector<uint8_t> &p_cells) const;
	void _add_solid(const Ref<Mesh> &p_mesh, const Transform &p_xform, const Ref<Material> &p_override, const MeshInstance *p_instance = nullptr);
	void _bake_sun(const Vector3 &p_to_sun);
	void _update_sun(bool p_enabled);
	void _update_lights();
	void _upload(Ref<ImageTexture> &r_texture, const StringName &p_uniform, const PoolVector<uint8_t> &p_data, int p_width, int p_height);
	void _update();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void bake_interiors();
	bool is_interior(const Vector3 &p_global_position) const;
	int get_interior_cell_count() const;

	VolumetricFogRenderer();
};

#endif // VOLUMETRIC_FOG_H
