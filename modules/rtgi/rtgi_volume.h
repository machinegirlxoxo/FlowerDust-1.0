/**************************************************************************/
/*  rtgi_volume.h                                                         */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#ifndef RTGI_VOLUME_H
#define RTGI_VOLUME_H

#include "core/map.h"
#include "rtgi_compute.h"
#include "scene/3d/camera.h"
#include "scene/3d/light.h"
#include "scene/3d/mesh_instance.h"
#include "scene/3d/multimesh_instance.h"
#include "scene/resources/environment.h"

// One traced mesh. A MeshInstance or CSG root gives one; a GridMap gives one per
// cell and a MultiMeshInstance one per instance.
struct RTGIMesh {
	Spatial *node;
	Ref<Mesh> mesh;
	Transform local; // Relative to the node.
	int element; // Which one of the node's meshes.
	bool proxy; // Far away: trace its bounding box instead.

	Transform get_global_transform() const { return node->get_global_transform() * local; }
};

// rendering/quality/rtgi/preset: 0 Custom, 1 Low, 2 Medium, 3 High, 4 Very Low.
// A preset only ever turns Environment features off, never on.
struct RTGIQuality {
	int preset;
	int max_rays;
	float spacing_scale; // Applied to the Environment's probe spacing.
	bool reflections, shadows, visibility_rays;
	int cache_texels;
	float proxy_object_size;
	int build_triangles;

	static RTGIQuality get();
};

// The ray tracing state for one World: a BVH of nearby triangles and a set of
// nested probe grids ("cascades") that follow the camera. Each cascade has twice
// the probe spacing of the one before and fewer rays.
class RTGIVolume {
public:
	enum {
		NX = 10,
		NY = 6,
		NZ = 10,
		PROBES = NX * NY * NZ,
		MAX_CASCADES = 4,
		MAX_LIGHTS = 16,
		MAX_TRIS = 200000, // Unique triangles: instances of a mesh share them.
		MAX_INSTANCES = 4096,
		TILE_SIZE = 64, // Material textures are traced at this resolution.
		MAX_TILES = 128,
		TRI_TEXELS = 6,
		CACHE_WIDTH = 512,
		CACHE_PER_UPDATE = 1 << 14,
		IDLE_INTERVAL = 8,
	};

private:
	struct Tri {
		Vector3 v0, v1, v2; // Mesh space.
		Color albedo, emission;
		bool casts_shadow;
		Vector2 uv0, uv1, uv2;
		int albedo_tile, emission_tile; // Into BLAS::tiles, -1 for none.
	};
	struct Prim {
		AABB aabb;
		Vector3 center;
		int id;
	};
	struct Node3 {
		AABB aabb;
		int skip;
		int leaf; // 0 for inner nodes, else first_primitive * 8 + count.
	};
	// The tree over one mesh with one set of materials, ready for the GPU.
	struct BLAS {
		AABB aabb;
		Vector<float> nodes, tris;
		Vector<uint64_t> tiles; // Textures the triangles use.
	};
	struct Instance {
		ObjectID id;
		uint64_t blas;
		Transform transform, local;
		int element;
		bool visible;
		int node_start, tri_start; // Into the static part of the scene texture.
		int cache_table; // One entry per triangle, -1 if not cached.
	};
	struct Cascade {
		Vector3 origin;
		bool valid;
		int updates;
		uint64_t last_update;
	};

	Ref<Environment> env;

	RID shader_trace, shader_blend;
	RID mat_trace, mat_blend[2];
	RID vp_trace, vp_blend[2];
	RID canvas[4], item[4];
	RID tex_lights, tex_scene;
	// The surface cache: lighting stored on each instance's triangles.
	RID shader_cache, mat_cache, vp_cache;
	int cache_texels, cache_owner_start, cache_generation;
	uint64_t cache_updates;
	bool cache_fill;
	bool resources_ready;
	RTGICompute compute;

	// Sizes the resources were made for.
	int max_rays;
	int preset;
	int cascade_count;
	float spacing0;
	float max_distance;

	Map<uint64_t, BLAS> blas_cache;
	Map<uint64_t, Vector<float>> tile_cache; // Linear texels, tint applied.
	Vector<Instance> instances;
	int instance_capacity;
	int node_texels; // Size of all BLAS nodes; triangles follow them.
	uint64_t scene_hash;
	bool has_geometry;
	// Triangles of new trees built by the rebuild in progress, and whether
	// some meshes were left for a later one.
	int built_tris;
	bool build_pending;
	Map<uint64_t, Array> mesh_cache;
	Map<ObjectID, Color> texture_cache;

	Vector3 anchor;
	bool has_anchor;

	Vector<float> light_data;
	Vector<Vector3> reflection_lights; // Five entries per light.
	int light_count;

	Cascade cascades[MAX_CASCADES];
	uint64_t update_count;
	uint64_t tick_count;
	int still_ticks;
	int current;
	uint32_t env_revision;
	bool env_sent;

	void _create_resources();
	void _free_resources();
	void _reset_history();
	Color _texture_average(const Ref<Texture> &p_texture);
	uint64_t _get_tile(const Ref<Texture> &p_texture, const Color &p_color, float p_energy, bool p_add);
	void _material_colors(const Ref<Material> &p_mat, Color &r_albedo, Color &r_emission);
	void _rebuild_geometry(const Vector<RTGIMesh> &p_meshes);
	uint64_t _get_blas(const RTGIMesh &p_mesh, int &r_tri_total, Map<uint64_t, Array> &r_used_arrays);
	static int _build_node(Vector<Prim> &r_prims, Vector<Node3> &r_nodes, int p_from, int p_count, int p_depth);
	static void _pack_nodes(const Vector<Node3> &p_nodes, Vector<float> &r_data);
	int _static_start() const;
	void _layout_cache(int p_table_start, Vector<float> &r_data);
	void _pack_dynamic(Vector<float> &r_data) const;
	void _update_transforms();
	Vector3 _target_origin(int p_cascade, const Transform &p_camera) const;
	void _send_environment();

public:
	ObjectID camera_id;
	Vector<ObjectID> light_ids;
	bool seen; // Set by the scene scan.

	const Ref<Environment> &get_environment() const { return env; }
	void set_environment(const Ref<Environment> &p_env);
	void set_meshes(const Vector<RTGIMesh> &p_meshes, const Vector3 &p_camera_pos);
	Vector3 update_anchor(const Vector3 &p_camera_pos);
	void prepare(); // (Re)creates GPU resources if settings need it.
	void update(Camera *p_camera, RID p_root_viewport);

	RTGIVolume();
	~RTGIVolume();
};

#endif
