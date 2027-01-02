#include "rtgi_volume.h"

#include "core/math/math_funcs.h"
#include "core/os/os.h"
#include "core/print_string.h"
#include "core/project_settings.h"
#include "core/sort_array.h"
#include "rtgi_shaders.h"
#include "scene/resources/material.h"
#include "scene/resources/sky.h"
#include "scene/resources/texture.h"
#include "servers/visual_server.h"

#define DATA_WIDTH 1024

// Packs RGBA float texels into a texture DATA_WIDTH wide.
static void _upload(RID p_tex, const Vector<float> &p_data) {
	VisualServer *vs = VisualServer::get_singleton();
	int texels = MAX(1, p_data.size() / 4);
	int h = (texels + DATA_WIDTH - 1) / DATA_WIDTH;
	PoolVector<uint8_t> bytes;
	bytes.resize(DATA_WIDTH * h * 16);
	{
		PoolVector<uint8_t>::Write w = bytes.write();
		memset(w.ptr(), 0, bytes.size());
		if (p_data.size()) {
			memcpy(w.ptr(), p_data.ptr(), p_data.size() * sizeof(float));
		}
	}
	Ref<Image> img;
	img.instance();
	img->create(DATA_WIDTH, h, false, Image::FORMAT_RGBAF, bytes);
	if ((int)vs->texture_get_width(p_tex) != DATA_WIDTH || (int)vs->texture_get_height(p_tex) != h) {
		vs->texture_allocate(p_tex, DATA_WIDTH, h, 0, Image::FORMAT_RGBAF, VS::TEXTURE_TYPE_2D, 0);
	}
	vs->texture_set_data(p_tex, img);
}

static void _push(Vector<float> &r, const Vector3 &v, float w) {
	r.push_back(v.x);
	r.push_back(v.y);
	r.push_back(v.z);
	r.push_back(w);
}

Color RTGIVolume::_texture_average(const Ref<Texture> &p_texture) {
	ObjectID id = p_texture->get_instance_id();
	if (texture_cache.has(id)) {
		return texture_cache[id];
	}
	Color average(1, 1, 1, 1);
	Ref<Image> img = p_texture->get_data();
	if (img.is_valid() && !img->empty()) {
		img = img->duplicate();
		if (!img->is_compressed() || img->decompress() == OK) {
			Color sum(0, 0, 0, 0);
			img->lock();
			for (int y = 0; y < 8; y++) {
				for (int x = 0; x < 8; x++) {
					sum += img->get_pixel(x * img->get_width() / 8, y * img->get_height() / 8).to_linear();
				}
			}
			img->unlock();
			average = sum * (1.0 / 64.0);
		}
	}
	texture_cache[id] = average;
	return average;
}

RTGIQuality RTGIQuality::get() {
	RTGIQuality q;
	q.preset = CLAMP(int(GLOBAL_GET("rendering/quality/rtgi/preset")), 0, 4);
	if (q.preset == 0) {
		q.max_rays = GLOBAL_GET("rendering/quality/rtgi/max_rays_per_probe");
		q.spacing_scale = 1;
		q.reflections = q.shadows = q.visibility_rays = true;
		q.cache_texels = GLOBAL_GET("rendering/quality/rtgi/surface_cache_texels");
		q.proxy_object_size = GLOBAL_GET("rendering/quality/rtgi/proxy_object_size");
		q.build_triangles = GLOBAL_GET("rendering/quality/rtgi/build_triangles_per_update");
		return q;
	}
	// Custom (unused here), Low, Medium, High, Very Low.
	static const int rays[5] = { 0, 48, 96, 256, 32 };
	static const float spacing[5] = { 1, 1, 1, 1, 1 };
	static const bool reflections[5] = { true, true, true, true, false };
	static const bool traced[5] = { true, false, true, true, false };
	static const int texels[5] = { 0, 1 << 17, 1 << 18, 1 << 19, 1 << 16 };
	static const float proxy[5] = { 0, 0.15, 0.1, 0.05, 0.2 };
	static const int build[5] = { 0, 10000, 20000, 40000, 8000 };
	q.max_rays = rays[q.preset];
	q.spacing_scale = spacing[q.preset];
	q.reflections = reflections[q.preset];
	q.shadows = traced[q.preset];
	// Without these rays sky light gets through walls, so no preset drops them.
	q.visibility_rays = true;
	q.cache_texels = texels[q.preset];
	q.proxy_object_size = proxy[q.preset];
	q.build_triangles = build[q.preset];
	return q;
}

void RTGIVolume::_material_colors(const Ref<Material> &p_mat, Color &r_albedo, Color &r_emission) {
	r_albedo = Color(0.6, 0.6, 0.6);
	r_emission = Color(0, 0, 0);
	Ref<SpatialMaterial> sm = p_mat;
	if (sm.is_valid()) {
		r_albedo = sm->get_albedo().to_linear();
		Ref<Texture> t = sm->get_texture(SpatialMaterial::TEXTURE_ALBEDO);
		if (t.is_valid()) {
			r_albedo *= _texture_average(t);
		}
		if (sm->get_feature(SpatialMaterial::FEATURE_EMISSION)) {
			r_emission = sm->get_emission().to_linear() * sm->get_emission_energy();
		}
		return;
	}
	Ref<ShaderMaterial> shm = p_mat;
	if (shm.is_valid()) {
		Variant v = shm->get_shader_param("albedo");
		if (v.get_type() == Variant::COLOR) {
			r_albedo = Color(v).to_linear();
		}
	}
}

// What a custom shader cuts out of its surface, as far as it can be told from
// outside: a shader that sets ALPHA_SCISSOR, and the first of its albedo
// textures that has an alpha channel.
static Ref<Texture> _shader_cutout(const Ref<ShaderMaterial> &p_mat, float &r_threshold, bool &r_two_sided) {
	Ref<Shader> shader = p_mat.is_valid() ? p_mat->get_shader() : Ref<Shader>();
	if (shader.is_null()) {
		return Ref<Texture>();
	}
	const String code = shader->get_code();
	r_two_sided = code.find("cull_disabled") >= 0;
	if (code.find("ALPHA_SCISSOR") < 0) {
		return Ref<Texture>();
	}
	Ref<Texture> found;
	List<PropertyInfo> params;
	shader->get_param_list(&params);
	for (List<PropertyInfo>::Element *E = params.front(); E; E = E->next()) {
		const StringName name = String(E->get().name).replace_first("shader_param/", "");
		const Variant value = p_mat->get_shader_param(name);
		if (String(name).find("scissor") >= 0 && value.get_type() == Variant::REAL) {
			r_threshold = CLAMP(float(value), 0.01f, 0.99f);
		}
		Ref<Texture> texture = value;
		if (found.is_null() && texture.is_valid() && String(name).find("normal") < 0) {
			Ref<Image> img = texture->get_data();
			if (img.is_valid() && img->detect_alpha() != Image::ALPHA_NONE) {
				found = texture;
			}
		}
	}
	return found;
}

static float _half_area(const AABB &p_box) {
	Vector3 s = p_box.size;
	return s.x * s.y + s.y * s.z + s.z * s.x;
}

// A small linear copy of a material texture with the material's color applied,
// as SpatialMaterial would: (color * texture or color + texture) * energy.
// Returns 0 if the texture cannot be read.
uint64_t RTGIVolume::_get_tile(const Ref<Texture> &p_texture, const Color &p_color, float p_energy, bool p_add) {
	uint64_t key = hash_djb2_one_64(p_texture->get_instance_id());
	key = hash_djb2_one_64(Variant(p_color).hash(), key);
	key = hash_djb2_one_64(Variant(p_energy).hash(), key);
	key = hash_djb2_one_64(p_add, key);
	if (tile_cache.has(key)) {
		return key;
	}
	Ref<Image> img = p_texture->get_data();
	if (img.is_null() || img->empty()) {
		return 0;
	}
	img = img->duplicate();
	if (img->is_compressed() && img->decompress() != OK) {
		return 0;
	}
	img->clear_mipmaps();
	img->convert(Image::FORMAT_RGBA8);
	// Halve first so large textures are averaged, not skipped over.
	while (img->get_width() >= TILE_SIZE * 2 && img->get_height() >= TILE_SIZE * 2) {
		img->shrink_x2();
	}
	img->resize(TILE_SIZE, TILE_SIZE, Image::INTERPOLATE_BILINEAR);
	Color tint = p_color.to_linear();
	Vector<float> texels;
	img->lock();
	for (int y = 0; y < TILE_SIZE; y++) {
		for (int x = 0; x < TILE_SIZE; x++) {
			Color c = img->get_pixel(x, y).to_linear();
			const float alpha = p_add ? 1 : c.a * tint.a;
			c = (p_add ? c + tint : c * tint) * p_energy;
			_push(texels, Vector3(c.r, c.g, c.b), alpha);
		}
	}
	img->unlock();
	tile_cache[key] = texels;
	return key;
}

// Builds a bounding volume hierarchy using a binned surface area heuristic,
// which gives rays noticeably fewer boxes to visit than a median split.
int RTGIVolume::_build_node(Vector<Prim> &r_prims, Vector<Node3> &r_nodes, int p_from, int p_count, int p_depth) {
	enum { BINS = 12 };
	int index = r_nodes.size();
	r_nodes.push_back(Node3());

	Prim *t = r_prims.ptrw();
	AABB box = t[p_from].aabb;
	AABB centers(t[p_from].center, Vector3());
	for (int i = p_from; i < p_from + p_count; i++) {
		box.merge_with(t[i].aabb);
		centers.expand_to(t[i].center);
	}
	box.grow_by(0.001);

	int leaf = 0;
	if (p_count <= 4) {
		leaf = p_from * 8 + p_count;
	} else {
		int best_axis = -1;
		int best_bin = 0;
		float best_cost = 1e30;
		// Very deep trees fall back to halving, to bound recursion.
		for (int axis = 0; axis < 3 && p_depth < 40; axis++) {
			float lo = centers.position[axis];
			float extent = centers.size[axis];
			if (extent < 1e-6) {
				continue;
			}
			AABB bin_box[BINS];
			int bin_count[BINS] = {};
			for (int i = p_from; i < p_from + p_count; i++) {
				int b = CLAMP(int((t[i].center[axis] - lo) / extent * BINS), 0, BINS - 1);
				bin_box[b] = bin_count[b] ? bin_box[b].merge(t[i].aabb) : t[i].aabb;
				bin_count[b]++;
			}
			float right_cost[BINS] = {};
			AABB acc;
			int n = 0;
			for (int b = BINS - 1; b > 0; b--) {
				if (bin_count[b]) {
					acc = n ? acc.merge(bin_box[b]) : bin_box[b];
					n += bin_count[b];
				}
				right_cost[b] = n ? _half_area(acc) * n : 0;
			}
			n = 0;
			for (int b = 0; b < BINS - 1; b++) {
				if (bin_count[b]) {
					acc = n ? acc.merge(bin_box[b]) : bin_box[b];
					n += bin_count[b];
				}
				if (n == 0 || n == p_count) {
					continue;
				}
				float cost = _half_area(acc) * n + right_cost[b + 1];
				if (cost < best_cost) {
					best_cost = cost;
					best_axis = axis;
					best_bin = b;
				}
			}
		}

		int half = p_count / 2;
		if (best_axis >= 0) {
			float lo = centers.position[best_axis];
			float extent = centers.size[best_axis];
			int mid = p_from;
			for (int i = p_from; i < p_from + p_count; i++) {
				if (CLAMP(int((t[i].center[best_axis] - lo) / extent * BINS), 0, BINS - 1) <= best_bin) {
					SWAP(t[i], t[mid]);
					mid++;
				}
			}
			half = mid - p_from;
		}
		_build_node(r_prims, r_nodes, p_from, half, p_depth + 1);
		_build_node(r_prims, r_nodes, p_from + half, p_count - half, p_depth + 1);
	}
	Node3 &n = r_nodes.write[index];
	n.aabb = box;
	n.leaf = leaf;
	n.skip = r_nodes.size();
	return index;
}

void RTGIVolume::_pack_nodes(const Vector<Node3> &p_nodes, Vector<float> &r_data) {
	for (int i = 0; i < p_nodes.size(); i++) {
		const Node3 &n = p_nodes[i];
		_push(r_data, n.aabb.position, n.skip);
		_push(r_data, n.aabb.position + n.aabb.size, n.leaf);
	}
}

// Returns the key of the mesh's tree, building it if needed. 0 if there is
// nothing to trace.
// The material a node draws one surface with.
static Ref<Material> _surface_material(const RTGIMesh &p_mesh, int p_surface) {
	GeometryInstance *gi = Object::cast_to<GeometryInstance>(p_mesh.node);
	Ref<Material> mat;
	if (gi) {
		mat = gi->get_material_override();
	}
	MeshInstance *mi = Object::cast_to<MeshInstance>(p_mesh.node);
	if (mat.is_null() && mi) {
		mat = mi->get_surface_material(p_surface);
	}
	if (mat.is_null()) {
		mat = p_mesh.mesh->surface_get_material(p_surface);
	}
	return mat;
}

static int _cast_shadows_setting(const RTGIMesh &p_mesh) {
	GeometryInstance *gi = Object::cast_to<GeometryInstance>(p_mesh.node);
	return gi ? gi->get_cast_shadows_setting() : GeometryInstance::SHADOW_CASTING_SETTING_ON;
}

uint64_t RTGIVolume::_get_blas(const RTGIMesh &p_mesh, int &r_tri_total, Map<uint64_t, Array> &r_used_arrays) {
	Ref<Mesh> mesh = p_mesh.mesh;
	Ref<ArrayMesh> am = mesh;

	struct Surface {
		int index;
		uint64_t array_key;
		Tri proto;
		Vector3 uv_scale, uv_offset;
	};
	Vector<Surface> surfaces;
	uint64_t key = hash_djb2_one_64(mesh->get_instance_id());
	key = hash_djb2_one_64(Variant(mesh->get_aabb()).hash(), key);
	Vector<uint64_t> tiles;
	for (int s = 0; s < mesh->get_surface_count(); s++) {
		if (am.is_valid() && am->surface_get_primitive_type(s) != Mesh::PRIMITIVE_TRIANGLES) {
			continue;
		}
		Ref<Material> mat = _surface_material(p_mesh, s);
		Surface surface;
		surface.index = s;
		_material_colors(mat, surface.proto.albedo, surface.proto.emission);
		// Alpha tested and textured transparent surfaces have holes that rays pass
		// through. Other transparent surfaces cast no traced shadow.
		Ref<SpatialMaterial> sm = mat;
		const bool scissor = sm.is_valid() && sm->get_flag(SpatialMaterial::FLAG_USE_ALPHA_SCISSOR);
		const bool transparent = sm.is_valid() && sm->get_feature(SpatialMaterial::FEATURE_TRANSPARENT);
		surface.proto.cutout = 0;
		if ((scissor || transparent) && sm->get_texture(SpatialMaterial::TEXTURE_ALBEDO).is_valid()) {
			surface.proto.cutout = scissor ? CLAMP(sm->get_alpha_scissor_threshold(), 0.01f, 0.99f) : 0.5f;
		}
		surface.proto.two_sided = sm.is_valid() && sm->get_cull_mode() == SpatialMaterial::CULL_DISABLED;
		surface.proto.casts_shadow = _cast_shadows_setting(p_mesh) != GeometryInstance::SHADOW_CASTING_SETTING_OFF &&
				(surface.proto.cutout > 0 || !(transparent || scissor));
		surface.proto.albedo_tile = -1;
		surface.proto.emission_tile = -1;
		surface.uv_scale = Vector3(1, 1, 1);
		Ref<ShaderMaterial> shm = mat;
		if (shm.is_valid()) {
			float threshold = 0.5;
			bool two_sided = false;
			Ref<Texture> holes = _shader_cutout(shm, threshold, two_sided);
			surface.proto.two_sided = two_sided;
			uint64_t tile = holes.is_valid() ? _get_tile(holes, Color(1, 1, 1), 1, false) : 0;
			if (tile) {
				surface.proto.cutout = threshold;
				surface.proto.albedo_tile = tiles.size();
				tiles.push_back(tile);
			}
		}
		// Triplanar materials keep the texture's average color.
		if (sm.is_valid() && !sm->get_flag(SpatialMaterial::FLAG_UV1_USE_TRIPLANAR)) {
			surface.uv_scale = sm->get_uv1_scale();
			surface.uv_offset = sm->get_uv1_offset();
			Ref<Texture> albedo_tex = sm->get_texture(SpatialMaterial::TEXTURE_ALBEDO);
			Ref<Texture> emission_tex = sm->get_texture(SpatialMaterial::TEXTURE_EMISSION);
			uint64_t tile = albedo_tex.is_valid() ? _get_tile(albedo_tex, sm->get_albedo(), 1, false) : 0;
			if (tile) {
				surface.proto.albedo_tile = tiles.size();
				tiles.push_back(tile);
			}
			tile = 0;
			if (sm->get_feature(SpatialMaterial::FEATURE_EMISSION) && emission_tex.is_valid() && !sm->get_flag(SpatialMaterial::FLAG_EMISSION_ON_UV2)) {
				tile = _get_tile(emission_tex, sm->get_emission(), sm->get_emission_energy(), sm->get_emission_operator() == SpatialMaterial::EMISSION_OP_ADD);
			}
			if (tile) {
				surface.proto.emission_tile = tiles.size();
				tiles.push_back(tile);
			}
		}

		surface.array_key = hash_djb2_one_64(key, hash_djb2_one_64(s));
		surface.array_key = hash_djb2_one_64(mesh->surface_get_array_len(s), surface.array_key);
		surfaces.push_back(surface);
	}
	for (int i = 0; i < surfaces.size(); i++) {
		key = hash_djb2_one_64(surfaces[i].array_key, key);
		key = hash_djb2_one_64(Variant(surfaces[i].proto.albedo).hash(), key);
		key = hash_djb2_one_64(Variant(surfaces[i].proto.emission).hash(), key);
		key = hash_djb2_one_64(surfaces[i].proto.casts_shadow, key);
		key = hash_djb2_one_64(surfaces[i].proto.two_sided, key);
		key = hash_djb2_one_64(Variant(surfaces[i].proto.cutout).hash(), key);
		key = hash_djb2_one_64(Variant(surfaces[i].uv_scale).hash(), key);
		key = hash_djb2_one_64(Variant(surfaces[i].uv_offset).hash(), key);
	}
	for (int i = 0; i < tiles.size(); i++) {
		key = hash_djb2_one_64(tiles[i], key);
	}

	key = hash_djb2_one_64(p_mesh.proxy, key);
	// Only meshes over the cap change with it.
	int full_tris = 0;
	for (int i = 0; i < surfaces.size(); i++) {
		int indices = mesh->surface_get_array_index_len(surfaces[i].index);
		full_tris += (indices > 0 ? indices : mesh->surface_get_array_len(surfaces[i].index)) / 3;
	}
	// A large mesh such as terrain needs far more triangles to stay close to
	// what is drawn.
	const int cap = mesh->get_aabb().get_longest_axis_size() > LARGE_MESH_SIZE ? MIN(mesh_tris * 8, int(MAX_LARGE_MESH_TRIS)) : mesh_tris;
	if (!p_mesh.proxy && full_tris > cap) {
		key = hash_djb2_one_64(cap, key);
	}

	if (blas_cache.has(key)) {
		return key;
	}

	// Building trees is the slow part, so spread it over several updates.
	// Meshes arrive nearest first.
	int budget = RTGIQuality::get().build_triangles;
	if (budget > 0 && built_tris >= budget) {
		build_pending = true;
		return 0;
	}

	Vector<Tri> tris;
	if (p_mesh.proxy && surfaces.size()) {
		// Twelve triangles around the mesh, in its average color.
		Tri tri = surfaces[0].proto;
		tri.slack = 0;
		Color sum(0, 0, 0);
		for (int i = 0; i < surfaces.size(); i++) {
			sum += surfaces[i].proto.albedo;
		}
		tri.albedo = sum * (1.0 / surfaces.size());
		tri.albedo_tile = -1;
		tri.emission_tile = -1;
		AABB box = mesh->get_aabb();
		tiles.clear();
		for (int axis = 0; axis < 3; axis++) {
			for (int side = 0; side < 2; side++) {
				int u = (axis + 1) % 3, w = (axis + 2) % 3;
				Vector3 corner[4];
				for (int c = 0; c < 4; c++) {
					Vector3 p = box.position;
					p[axis] += side ? box.size[axis] : 0;
					p[u] += (c == 1 || c == 2) ? box.size[u] : 0;
					p[w] += (c >= 2) ? box.size[w] : 0;
					corner[c] = p;
				}
				for (int half = 0; half < 2; half++) {
					tri.v0 = corner[0];
					tri.v1 = corner[half + 1];
					tri.v2 = corner[half + 2];
					// The shaders take cross(v2 - v0, v1 - v0) as the front.
					float out = (tri.v2 - tri.v0).cross(tri.v1 - tri.v0)[axis];
					if ((out > 0) != (side == 1)) {
						SWAP(tri.v1, tri.v2);
					}
					tris.push_back(tri);
				}
			}
		}
	}
	for (int i = 0; i < surfaces.size() && !p_mesh.proxy; i++) {
		const Surface &surface = surfaces[i];
		// Reading a mesh back from the GPU is slow, so keep what was read.
		Array arrays = mesh_cache.has(surface.array_key) ? mesh_cache[surface.array_key] : mesh->surface_get_arrays(surface.index);
		if (arrays.size() != Mesh::ARRAY_MAX) {
			continue;
		}
		mesh_cache[surface.array_key] = arrays;
		r_used_arrays[surface.array_key] = arrays;

		Tri tri = surface.proto;
		tri.slack = 0;
		// Skinned meshes are traced in rest pose, so they cast no traced shadow.
		tri.casts_shadow = tri.casts_shadow && arrays[Mesh::ARRAY_BONES].get_type() == Variant::NIL;
		PoolVector<Vector3> verts = arrays[Mesh::ARRAY_VERTEX];
		PoolVector<int> indices = arrays[Mesh::ARRAY_INDEX];
		int count = indices.size() ? indices.size() : verts.size();
		PoolVector<Vector3>::Read vr = verts.read();
		PoolVector<int>::Read ir = indices.read();
		PoolVector<Vector2> uvs = arrays[Mesh::ARRAY_TEX_UV];
		PoolVector<Vector2>::Read uvr = uvs.read();
		Vector2 scale(surface.uv_scale.x, surface.uv_scale.y);
		Vector2 offset(surface.uv_offset.x, surface.uv_offset.y);
		if (uvs.size() != verts.size()) {
			tri.albedo_tile = -1;
			tri.emission_tile = -1;
		}
		for (int k = 0; k + 2 < count; k += 3) {
			tri.v0 = vr[indices.size() ? ir[k] : k];
			tri.v1 = vr[indices.size() ? ir[k + 1] : k + 1];
			tri.v2 = vr[indices.size() ? ir[k + 2] : k + 2];
			if (uvs.size() == verts.size()) {
				tri.uv0 = uvr[indices.size() ? ir[k] : k] * scale + offset;
				tri.uv1 = uvr[indices.size() ? ir[k + 1] : k + 1] * scale + offset;
				tri.uv2 = uvr[indices.size() ? ir[k + 2] : k + 2] * scale + offset;
			}
			tris.push_back(tri);
		}
	}
	// Detailed meshes would use up the triangle limit, so trace a coarser copy:
	// corners in the same grid cell merge, and flattened triangles drop out.
	if (!p_mesh.proxy && tris.size() > cap) {
		float cell = mesh->get_aabb().get_longest_axis_size() / 128.0;
		Vector<Tri> simple;
		for (int pass = 0; pass < 16 && cell > 0; pass++, cell *= 1.4) {
			Map<Vector3, Vector3> corners;
			simple.clear();
			for (int i = 0; i < tris.size(); i++) {
				Tri t = tris[i];
				Vector3 *v[3] = { &t.v0, &t.v1, &t.v2 };
				for (int c = 0; c < 3; c++) {
					const Vector3 key = (*v[c] / cell).floor();
					if (!corners.has(key)) {
						corners[key] = *v[c];
					}
					*v[c] = corners[key];
				}
				if (t.v0 != t.v1 && t.v1 != t.v2 && t.v2 != t.v0) {
					simple.push_back(t);
				}
			}
			if (simple.size() <= cap) {
				break;
			}
		}
		if (simple.size()) {
			tris = simple;
			// The copy does not quite match what is drawn, so shadow and visibility
			// rays that start on the drawn surface skip hits this close to it.
			for (int i = 0; i < tris.size(); i++) {
				tris.write[i].slack = cell * 2;
			}
		}
	}
	if (tris.empty()) {
		return 0;
	}
	if (r_tri_total + tris.size() > MAX_TRIS) {
		// Small objects can still be traced as their box. A large mesh, such as
		// a room, must not: the box would close over the camera.
		if (!p_mesh.proxy && mesh->get_aabb().get_longest_axis_size() < 4.0) {
			RTGIMesh box = p_mesh;
			box.proxy = true;
			return _get_blas(box, r_tri_total, r_used_arrays);
		}
		WARN_PRINT_ONCE("Ray traced GI: triangle limit reached, some meshes are not traced.");
		return 0;
	}
	r_tri_total += tris.size();
	built_tris += tris.size();

	Vector<Prim> prims;
	prims.resize(tris.size());
	for (int i = 0; i < tris.size(); i++) {
		Prim &p = prims.write[i];
		p.aabb = AABB(tris[i].v0, Vector3());
		p.aabb.expand_to(tris[i].v1);
		p.aabb.expand_to(tris[i].v2);
		p.center = (tris[i].v0 + tris[i].v1 + tris[i].v2) / 3.0;
		p.id = i;
	}
	Vector<Node3> nodes;
	_build_node(prims, nodes, 0, prims.size(), 0);

	BLAS blas;
	blas.aabb = nodes[0].aabb;
	_pack_nodes(nodes, blas.nodes);
	for (int i = 0; i < prims.size(); i++) {
		const Tri &t = tris[prims[i].id];
		_push(blas.tris, t.v0, t.uv2.x);
		_push(blas.tris, t.v1 - t.v0, t.uv2.y);
		_push(blas.tris, t.v2 - t.v0, t.albedo_tile);
		_push(blas.tris, Vector3(t.albedo.r, t.albedo.g, t.albedo.b), (t.casts_shadow ? 1 : 0) + 16 * int(Math::round(MIN(t.slack, 10.0f) * 100)) + (t.two_sided ? 2 : 0) + (t.cutout > 0 ? 4 + t.cutout * 0.5 : 0));
		_push(blas.tris, Vector3(t.emission.r, t.emission.g, t.emission.b), t.emission_tile);
		_push(blas.tris, Vector3(t.uv0.x, t.uv0.y, t.uv1.x), t.uv1.y);
	}
	blas.tiles = tiles;
	blas_cache[key] = blas;
	return key;
}

// Gives every triangle of every instance a square patch of cache texels, sized
// by its longest edge. Appends a table (patch start and size per triangle) and
// an owner map (which point of which surface each cache texel lights).
void RTGIVolume::_layout_cache(int p_table_start, Vector<float> &r_data) {
	// Table entries, limited like the cache itself.
	int entries = 0;
	Vector<float> edges;
	const int max_texels = CLAMP(RTGIQuality::get().cache_texels, 1 << 16, 1 << 20);
	edges.resize(max_texels);
	float *edge = edges.ptrw();
	for (int i = 0; i < instances.size(); i++) {
		Instance &in = instances.write[i];
		const BLAS &blas = blas_cache[in.blas];
		int count = blas.tris.size() / (TRI_TEXELS * 4);
		in.cache_table = -1;
		if (entries + count > max_texels) {
			continue;
		}
		in.cache_table = p_table_start + entries;
		entries += count;
		const float *t = blas.tris.ptr();
		// Far surfaces get fewer texels, down to a quarter each way.
		float detail = 1.0;
		float near_range = GLOBAL_GET("rendering/quality/rtgi/cache_full_detail_distance");
		if (near_range > 0 && has_anchor) {
			AABB box = in.transform.xform(blas.aabb);
			Vector3 closest(CLAMP(anchor.x, box.position.x, box.position.x + box.size.x),
					CLAMP(anchor.y, box.position.y, box.position.y + box.size.y),
					CLAMP(anchor.z, box.position.z, box.position.z + box.size.z));
			detail = CLAMP(near_range / MAX(anchor.distance_to(closest), 0.001f), 0.25f, 1.0f);
		}
		for (int j = 0; j < count; j++) {
			const float *d = t + j * TRI_TEXELS * 4;
			Vector3 e1 = in.transform.basis.xform(Vector3(d[4], d[5], d[6]));
			Vector3 e2 = in.transform.basis.xform(Vector3(d[8], d[9], d[10]));
			edge[entries - count + j] = MAX(MAX(e1.length(), e2.length()), e1.distance_to(e2)) * detail;
		}
	}

	edges.resize(entries);

	// Coarsen until everything fits.
	float size = spacing0 / 8.0;
	for (int tries = 0; tries < 16; tries++, size *= 2) {
		int64_t total = 0;
		for (int i = 0; i < edges.size(); i++) {
			int res = CLAMP(int(Math::ceil(edges[i] / size)), 1, 64);
			total += res * res;
		}
		if (total <= max_texels) {
			break;
		}
	}

	// Count first, so the data can be written into one allocation. Growing it a
	// value at a time was most of the cost of moving through a large scene.
	cache_owner_start = p_table_start + entries;
	Vector<int> sides;
	sides.resize(edges.size());
	int *side = sides.ptrw();
	cache_texels = 0;
	for (int i = 0; i < edges.size(); i++) {
		int res = CLAMP(int(Math::ceil(edges[i] / size)), 1, 64);
		if (cache_texels + res * res > max_texels) {
			res = 0; // Lit at the hit instead.
		}
		side[i] = res;
		cache_texels += res * res;
	}

	int table_at = r_data.size();
	r_data.resize(table_at + (edges.size() + cache_texels) * 4);
	float *table = r_data.ptrw() + table_at;
	float *owner = table + edges.size() * 4;
	int e = 0;
	int texel = 0;
	for (int i = 0; i < instances.size(); i++) {
		const Instance &in = instances[i];
		if (in.cache_table < 0) {
			continue;
		}
		int count = blas_cache[in.blas].tris.size() / (TRI_TEXELS * 4);
		for (int j = 0; j < count; j++, e++) {
			int res = side[e];
			*table++ = texel;
			*table++ = res;
			*table++ = 0;
			*table++ = 0;
			for (int y = 0; y < res; y++) {
				for (int x = 0; x < res; x++) {
					float u = (x + 0.5) / res;
					float v = (y + 0.5) / res;
					// Keep points inside the triangle, a little off its edges.
					float over = MAX(1.0, (u + v) / 0.98);
					*owner++ = j;
					*owner++ = i;
					*owner++ = u / over;
					*owner++ = v / over;
				}
			}
			texel += res * res;
		}
	}

	VisualServer *vs = VisualServer::get_singleton();
	Size2 view(CACHE_WIDTH, MAX(1, (cache_texels + CACHE_WIDTH - 1) / CACHE_WIDTH));
	vs->viewport_set_size(vp_cache, view.x, view.y);
	vs->viewport_set_clear_mode(vp_cache, VS::VIEWPORT_CLEAR_ONLY_NEXT_FRAME);
	vs->canvas_item_clear(item[3]);
	vs->canvas_item_add_rect(item[3], Rect2(Point2(), view), Color(1, 1, 1, 1));
	cache_generation++;
	cache_fill = true;
}

// The scene texture starts with the parts that change when things move: a
// header, the top level tree and the instances. Whole rows are reserved for
// them, so they can be uploaded without touching the triangles.
int RTGIVolume::_static_start() const {
	int texels = 1 + instance_capacity * 12;
	return (texels + DATA_WIDTH - 1) / DATA_WIDTH * DATA_WIDTH;
}

void RTGIVolume::_pack_dynamic(Vector<float> &r_data) const {
	Vector<Prim> prims;
	for (int i = 0; i < instances.size(); i++) {
		const Instance &in = instances[i];
		// A flattened (zero scale) instance cannot be hit.
		if (!in.visible || Math::abs(in.transform.basis.determinant()) < 1e-12) {
			continue;
		}
		Prim p;
		p.aabb = in.transform.xform(blas_cache[in.blas].aabb);
		p.center = p.aabb.position + p.aabb.size * 0.5;
		p.id = i;
		prims.push_back(p);
	}
	Vector<Node3> nodes;
	if (prims.size()) {
		_build_node(prims, nodes, 0, prims.size(), 0);
	}

	int instance_start = 1 + instance_capacity * 4;
	int static_start = _static_start();
	_push(r_data, Vector3(nodes.size(), instance_start, static_start), static_start + node_texels);
	_pack_nodes(nodes, r_data);
	while (r_data.size() < instance_start * 4) {
		r_data.push_back(0);
	}
	for (int i = 0; i < prims.size(); i++) {
		const Instance &in = instances[prims[i].id];
		// World to mesh space. Ray distances stay the same because the
		// direction is not normalized after transforming.
		Transform inv = in.transform.affine_inverse();
		for (int r = 0; r < 3; r++) {
			_push(r_data, inv.basis.elements[r], inv.origin[r]);
		}
		_push(r_data, Vector3(in.node_start, blas_cache[in.blas].nodes.size() / 8, in.tri_start), in.cache_table);
	}
	int remap_start = instance_start + instance_capacity * 4;
	while (r_data.size() < remap_start * 4) {
		r_data.push_back(0);
	}
	Vector<int> place;
	place.resize(instances.size());
	for (int i = 0; i < place.size(); i++) {
		place.write[i] = -1;
	}
	for (int i = 0; i < prims.size(); i++) {
		place.write[prims[i].id] = instance_start + i * 4;
	}
	for (int i = 0; i < instances.size(); i++) {
		const Transform &xf = instances[i].transform;
		_push(r_data, Vector3(place[i], 0, 0), 0);
		for (int r = 0; r < 3; r++) {
			_push(r_data, xf.basis.elements[r], xf.origin[r]);
		}
	}
	while (r_data.size() < static_start * 4) {
		r_data.push_back(0);
	}
}

void RTGIVolume::_rebuild_geometry(const Vector<RTGIMesh> &p_meshes) {
	instances.clear();
	built_tris = 0;
	build_pending = false;
	Map<uint64_t, Array> used_arrays;
	Map<uint64_t, Vector2> offsets; // BLAS key to node and triangle start.
	Vector<float> node_data, tri_data;
	int tri_total = 0;
	// The more different meshes there are, the less detail each gets.
	Set<ObjectID> unique;
	for (int i = 0; i < p_meshes.size() && i < MAX_INSTANCES; i++) {
		if (!p_meshes[i].proxy) {
			unique.insert(p_meshes[i].mesh->get_instance_id());
		}
	}
	mesh_tris = MAX_MESH_TRIS;
	while (mesh_tris > MIN_MESH_TRIS && int64_t(mesh_tris) * unique.size() > MAX_TRIS) {
		mesh_tris /= 2;
	}
	// A node's copies of one mesh share a tree, so look it up only once.
	Map<uint64_t, uint64_t> found_keys;
	for (int i = 0; i < p_meshes.size() && instances.size() < MAX_INSTANCES; i++) {
		const RTGIMesh &m = p_meshes[i];
		uint64_t source = hash_djb2_one_64(m.proxy, hash_djb2_one_64(m.mesh->get_instance_id(), hash_djb2_one_64(m.node->get_instance_id())));
		if (!found_keys.has(source)) {
			found_keys[source] = _get_blas(m, tri_total, used_arrays);
		}
		uint64_t key = found_keys[source];
		if (!key) {
			continue;
		}
		if (!offsets.has(key)) {
			const BLAS &blas = blas_cache[key];
			offsets[key] = Vector2(node_data.size() / 4, tri_data.size() / 4);
			node_data.append_array(blas.nodes);
			tri_data.append_array(blas.tris);
		}
		Instance in;
		in.id = m.node->get_instance_id();
		in.element = m.element;
		in.local = m.local;
		in.blas = key;
		in.transform = m.get_global_transform();
		in.visible = true;
		in.node_start = offsets[key].x;
		in.tri_start = offsets[key].y;
		instances.push_back(in);
	}

	// Forget trees nothing uses. Arrays are only kept while their mesh is near.
	Vector<uint64_t> unused;
	for (Map<uint64_t, BLAS>::Element *E = blas_cache.front(); E; E = E->next()) {
		if (!offsets.has(E->key())) {
			unused.push_back(E->key());
		}
	}
	for (int i = 0; i < unused.size(); i++) {
		blas_cache.erase(unused[i]);
	}

	instance_capacity = 64;
	while (instance_capacity < instances.size()) {
		instance_capacity *= 2;
	}
	node_texels = node_data.size() / 4;

	// Textures go after the triangles, which then learn where theirs start.
	Map<uint64_t, int> placed;
	Vector<float> tile_data;
	int tile_start = _static_start() + node_texels + tri_data.size() / 4;
	float *w = tri_data.ptrw();
	for (Map<uint64_t, Vector2>::Element *E = offsets.front(); E; E = E->next()) {
		const BLAS &blas = blas_cache[E->key()];
		Vector<int> where;
		for (int i = 0; i < blas.tiles.size(); i++) {
			uint64_t tile = blas.tiles[i];
			if (!placed.has(tile) && placed.size() < MAX_TILES) {
				placed[tile] = tile_start + tile_data.size() / 4;
				tile_data.append_array(tile_cache[tile]);
			}
			// Past the limit a surface falls back to its average color.
			where.push_back(placed.has(tile) ? placed[tile] : -1);
		}
		int first = int(E->get().y) * 4;
		for (int i = first; i < first + blas.tris.size(); i += TRI_TEXELS * 4) {
			for (int slot = 2; slot <= 4; slot += 2) {
				int local = int(w[i + slot * 4 + 3]);
				w[i + slot * 4 + 3] = local < 0 ? -1 : where[local];
			}
		}
	}
	unused.clear();
	for (Map<uint64_t, Vector<float>>::Element *E = tile_cache.front(); E; E = E->next()) {
		if (!placed.has(E->key())) {
			unused.push_back(E->key());
		}
	}
	for (int i = 0; i < unused.size(); i++) {
		tile_cache.erase(unused[i]);
	}

	Vector<float> cache_data;
	_layout_cache(tile_start + tile_data.size() / 4, cache_data);

	Vector<float> data;
	_pack_dynamic(data);
	data.append_array(node_data);
	data.append_array(tri_data);
	data.append_array(tile_data);
	data.append_array(cache_data);
	_upload(tex_scene, data);
}

// Follows objects that moved, hid or were freed. Only the top of the scene
// texture changes.
void RTGIVolume::_update_transforms() {
	bool changed = false;
	for (int i = 0; i < instances.size(); i++) {
		Instance &in = instances.write[i];
		Spatial *node = Object::cast_to<Spatial>(ObjectDB::get_instance(in.id));
		bool visible = node && node->is_inside_tree() && node->is_visible_in_tree();
		Transform xf = visible ? node->get_global_transform() * in.local : in.transform;
		if (visible != in.visible || xf != in.transform) {
			in.visible = visible;
			in.transform = xf;
			changed = true;
		}
	}
	if (!changed) {
		return;
	}
	Vector<float> data;
	_pack_dynamic(data);
	PoolVector<uint8_t> bytes;
	bytes.resize(data.size() * sizeof(float));
	{
		PoolVector<uint8_t>::Write w = bytes.write();
		memcpy(w.ptr(), data.ptr(), bytes.size());
	}
	int rows = _static_start() / DATA_WIDTH;
	Ref<Image> img;
	img.instance();
	img->create(DATA_WIDTH, rows, false, Image::FORMAT_RGBAF, bytes);
	VisualServer::get_singleton()->texture_set_data_partial(tex_scene, img, 0, 0, DATA_WIDTH, rows, 0, 0, 0, 0);
	still_ticks = 0;
}

// Returns the point meshes are selected around. It only moves once the camera has
// gone some distance, so the BVH is not rebuilt for every step.
Vector3 RTGIVolume::update_anchor(const Vector3 &p_camera_pos) {
	float distance = env->get_rtgi_max_distance();
	if (!has_anchor || anchor.distance_to(p_camera_pos) > distance * 0.25) {
		anchor = p_camera_pos;
		has_anchor = true;
	}
	return anchor;
}

void RTGIVolume::set_meshes(const Vector<RTGIMesh> &p_meshes, const Vector3 &p_camera_pos) {
	uint64_t total = 5381;
	for (int i = 0; i < p_meshes.size(); i++) {
		const RTGIMesh &m = p_meshes[i];
		Ref<Mesh> mesh = m.mesh;
		uint64_t h = hash_djb2_one_64(m.node->get_instance_id());
		h = hash_djb2_one_64(m.element, h);
		h = hash_djb2_one_64(m.proxy, h);
		h = hash_djb2_one_64(mesh->get_instance_id(), h);
		h = hash_djb2_one_64(_cast_shadows_setting(m), h);
		h = hash_djb2_one_64(Variant(mesh->get_aabb()).hash(), h);
		for (int s = 0; s < mesh->get_surface_count(); s++) {
			Ref<Material> mat = _surface_material(m, s);
			Ref<SpatialMaterial> sm = mat;
			if (sm.is_valid()) {
				h = hash_djb2_one_64(Variant(sm->get_albedo()).hash(), h);
				h = hash_djb2_one_64(Variant(sm->get_emission()).hash(), h);
				h = hash_djb2_one_64(Variant(sm->get_emission_energy()).hash(), h);
				h = hash_djb2_one_64(sm->get_feature(SpatialMaterial::FEATURE_EMISSION), h);
				h = hash_djb2_one_64(sm->get_emission_operator(), h);
				h = hash_djb2_one_64(Variant(sm->get_uv1_scale()).hash(), h);
				h = hash_djb2_one_64(Variant(sm->get_uv1_offset()).hash(), h);
				for (int t = 0; t < 2; t++) {
					Ref<Texture> tex = sm->get_texture(t ? SpatialMaterial::TEXTURE_EMISSION : SpatialMaterial::TEXTURE_ALBEDO);
					h = hash_djb2_one_64(tex.is_valid() ? (uint64_t)tex->get_instance_id() : 0, h);
				}
			}
			h = hash_djb2_one_64(mat.is_valid() ? (uint64_t)mat->get_instance_id() : 0, h);
			h = hash_djb2_one_64(mesh->surface_get_array_len(s), h);
		}
		total += h;
	}
	has_geometry = true;
	if (total != scene_hash || build_pending) {
		scene_hash = total;
		uint64_t from = OS::get_singleton()->get_ticks_usec();
		_rebuild_geometry(p_meshes);
		print_verbose(vformat("RTGI rebuild: %d ms, %d of %d meshes, %d new triangles%s.",
				int((OS::get_singleton()->get_ticks_usec() - from) / 1000), instances.size(), p_meshes.size(), built_tris,
				build_pending ? ", more to come" : ""));
		still_ticks = 0;
		env_sent = false; // The data texture may have been reallocated.
		return;
	}
	// Same meshes, but cells or multimesh instances may have moved.
	Map<uint64_t, Transform> locals;
	for (int i = 0; i < p_meshes.size(); i++) {
		const RTGIMesh &m = p_meshes[i];
		locals[hash_djb2_one_64(m.element, hash_djb2_one_64(m.node->get_instance_id()))] = m.local;
	}
	for (int i = 0; i < instances.size(); i++) {
		Instance &in = instances.write[i];
		Map<uint64_t, Transform>::Element *E = locals.find(hash_djb2_one_64(in.element, hash_djb2_one_64(in.id)));
		if (E) {
			in.local = E->get();
		}
	}
}

void RTGIVolume::_create_resources() {
	VisualServer *vs = VisualServer::get_singleton();

	shader_trace = vs->shader_create();
	vs->shader_set_code(shader_trace, String(RTGI_COMMON) + RTGI_SCENE + RTGI_TRACE);
	shader_cache = vs->shader_create();
	vs->shader_set_code(shader_cache, String(RTGI_COMMON) + RTGI_SCENE + RTGI_CACHE);
	mat_cache = vs->material_create();
	vs->material_set_shader(mat_cache, shader_cache);
	cache_texels = 0;
	GLOBAL_DEF("rendering/quality/rtgi/surface_cache", true);
	shader_blend = vs->shader_create();
	vs->shader_set_code(shader_blend, String(RTGI_COMMON) + RTGI_BLEND);

	tex_lights = vs->texture_create();
	tex_scene = vs->texture_create();
	tex_sky = vs->texture_create();
	sky_hash = 0;

	Size2 atlas_size(NX * NZ * 16, NY * 24 * cascade_count);
	Size2 sizes[4] = { Size2(max_rays, PROBES), atlas_size, atlas_size, Size2(CACHE_WIDTH, 1) };
	mat_trace = vs->material_create();
	vs->material_set_shader(mat_trace, shader_trace);
	for (int i = 0; i < 2; i++) {
		mat_blend[i] = vs->material_create();
		vs->material_set_shader(mat_blend[i], shader_blend);
	}
	RID mats[4] = { mat_trace, mat_blend[0], mat_blend[1], mat_cache };

	RID vps[4];
	for (int i = 0; i < 4; i++) {
		vps[i] = vs->viewport_create();
		vs->viewport_set_size(vps[i], sizes[i].x, sizes[i].y);
		vs->viewport_set_usage(vps[i], VS::VIEWPORT_USAGE_3D_NO_EFFECTS);
		vs->viewport_set_hdr(vps[i], true);
		vs->viewport_set_use_32_bpc_depth(vps[i], true);
		vs->viewport_set_disable_environment(vps[i], true);
		// Without this Godot ignores blend_disabled and blends by alpha,
		// which here holds a ray distance.
		vs->viewport_set_transparent_background(vps[i], true);
		vs->viewport_set_clear_mode(vps[i], VS::VIEWPORT_CLEAR_NEVER);
		vs->viewport_set_update_mode(vps[i], VS::VIEWPORT_UPDATE_DISABLED);
		canvas[i] = vs->canvas_create();
		vs->viewport_attach_canvas(vps[i], canvas[i]);
		item[i] = vs->canvas_item_create();
		vs->canvas_item_set_parent(item[i], canvas[i]);
		vs->canvas_item_add_rect(item[i], Rect2(Point2(), sizes[i]), Color(1, 1, 1, 1));
		vs->canvas_item_set_material(item[i], mats[i]);
		vs->viewport_set_active(vps[i], true);
	}
	vp_trace = vps[0];
	vp_blend[0] = vps[1];
	vp_blend[1] = vps[2];
	vp_cache = vps[3];

	light_data.clear();
	_upload(tex_lights, light_data);
	light_count = 0;
	scene_hash = 0;
	has_geometry = false;
	resources_ready = true;
	_reset_history();
}

void RTGIVolume::_free_resources() {
	if (!resources_ready) {
		return;
	}
	VisualServer *vs = VisualServer::get_singleton();
	if (env.is_valid()) {
		vs->environment_set_rtgi(env->get_rid(), false, RID(), RID(), PoolVector<Vector3>());
	}
	vs->free(vp_trace);
	vs->free(vp_blend[0]);
	vs->free(vp_blend[1]);
	vs->free(vp_cache);
	for (int i = 0; i < 4; i++) {
		vs->free(item[i]);
		vs->free(canvas[i]);
	}
	vs->free(mat_trace);
	vs->free(mat_blend[0]);
	vs->free(mat_blend[1]);
	vs->free(shader_trace);
	vs->free(shader_blend);
	vs->free(mat_cache);
	vs->free(shader_cache);
	vs->free(tex_lights);
	vs->free(tex_scene);
	vs->free(tex_sky);
	instances.clear();
	blas_cache.clear();
	tile_cache.clear();
	resources_ready = false;
	env_sent = false;
}

void RTGIVolume::_reset_history() {
	for (int i = 0; i < MAX_CASCADES; i++) {
		cascades[i].origin = Vector3(1e6, 1e6, 1e6); // Covers nothing.
		cascades[i].valid = false;
		cascades[i].updates = 0;
		cascades[i].last_update = 0;
	}
	update_count = 0;
	still_ticks = 0;
	current = 0;
	env_sent = false;
}

void RTGIVolume::set_environment(const Ref<Environment> &p_env) {
	if (env == p_env) {
		return;
	}
	if (env.is_valid()) {
		VisualServer::get_singleton()->environment_set_rtgi(env->get_rid(), false, RID(), RID(), PoolVector<Vector3>());
	}
	env = p_env;
	env_sent = false;
}

// The probe grid sits mostly ahead of the camera, where it can be seen.
Vector3 RTGIVolume::_target_origin(int p_cascade, const Transform &p_camera) const {
	float s = spacing0 * (1 << p_cascade);
	Vector3 half = Vector3(NX - 1, NY - 1, NZ - 1) * s * 0.5;
	Vector3 forward = -p_camera.basis.get_axis(2).normalized();
	Vector3 center = p_camera.origin + forward * half.x * 0.75;
	center.y = p_camera.origin.y + CLAMP(forward.y * half.x * 0.75, -half.y * 0.5, half.y * 0.5);
	Vector3 exact = (center - half) / s - Vector3(0.5, 0.5, 0.5);
	Vector3 origin = cascades[p_cascade].origin;
	for (int i = 0; i < 3; i++) {
		// Some slack stops the grid flickering between two positions.
		if (Math::abs(exact[i] - origin[i]) > 0.75) {
			origin[i] = Math::round(exact[i]);
		}
	}
	return origin;
}

// Bakes the light arriving from each direction into a small lat-long map that
// missed probe rays read. It comes from the Environment's sky when it has one,
// and from the flat sky color otherwise. Nothing else adds sky light to the
// probes, so a ray that cannot get out brings none in.
void RTGIVolume::_update_sky() {
	const float energy = env->get_rtgi_sky_energy();
	const Environment::BGMode mode = env->get_background();
	Ref<ProceduralSky> procedural;
	Ref<Texture> panorama;
	if (env->get_rtgi_sky_from_environment() && (mode == Environment::BG_SKY || mode == Environment::BG_COLOR_SKY)) {
		procedural = env->get_sky();
		Ref<PanoramaSky> pano_sky = env->get_sky();
		if (pano_sky.is_valid()) {
			panorama = pano_sky->get_panorama();
		}
	}
	const Basis to_sky = env->get_sky_orientation().inverse();
	const Color flat = env->get_rtgi_sky_color().to_linear() * energy;
	const float scale = energy * env->get_bg_energy();

	uint64_t hash = hash_djb2_one_64(Variant(flat).hash());
	hash = hash_djb2_one_64(Variant(scale).hash(), hash);
	hash = hash_djb2_one_64(Variant(to_sky).hash(), hash);
	if (procedural.is_valid()) {
		const Variant values[] = { procedural->get_sky_top_color(), procedural->get_sky_horizon_color(), procedural->get_sky_curve(), procedural->get_sky_energy(),
			procedural->get_ground_bottom_color(), procedural->get_ground_horizon_color(), procedural->get_ground_curve(), procedural->get_ground_energy() };
		for (int i = 0; i < 8; i++) {
			hash = hash_djb2_one_64(values[i].hash(), hash);
		}
	} else if (panorama.is_valid()) {
		hash = hash_djb2_one_64(panorama->get_instance_id(), hash);
	}
	if (hash == sky_hash) {
		return;
	}
	sky_hash = hash;
	still_ticks = 0;

	Ref<Image> img;
	if (panorama.is_valid()) {
		img = panorama->get_data();
		if (img.is_valid() && !img->empty()) {
			img = img->duplicate();
			if (img->is_compressed() && img->decompress() != OK) {
				img.unref();
			}
		} else {
			img.unref();
		}
	}
	const bool srgb = img.is_valid() && img->get_format() < Image::FORMAT_RF;
	if (img.is_valid()) {
		img->lock();
	}

	Vector<float> data;
	data.resize(SKY_WIDTH * SKY_HEIGHT * 4);
	float *w = data.ptrw();
	float average = 0;
	for (int y = 0; y < SKY_HEIGHT; y++) {
		for (int x = 0; x < SKY_WIDTH; x++) {
			Color sum(0, 0, 0);
			for (int s = 0; s < 16; s++) {
				const float phi = (x + (s % 4 + 0.5) / 4.0) / SKY_WIDTH * Math_TAU;
				const float theta = (y + (s / 4 + 0.5) / 4.0) / SKY_HEIGHT * Math_PI;
				Vector3 d(Math::sin(phi) * Math::sin(theta), Math::cos(theta), Math::cos(phi) * Math::sin(theta));
				// The same flips as the shader that draws the sky.
				d.z = -d.z;
				d = to_sky.xform(d);
				d.z = -d.z;
				const float angle = Math::acos(CLAMP(d.y, -1.0f, 1.0f));
				Color c = flat;
				if (procedural.is_valid()) {
					// Without the sun disk: a DirectionalLight provides the sun.
					if (d.y < 0) {
						const float t = (angle - Math_PI * 0.5) / (Math_PI * 0.5);
						c = procedural->get_ground_horizon_color().to_linear().linear_interpolate(procedural->get_ground_bottom_color().to_linear(), Math::ease(t, procedural->get_ground_curve()));
						c = c * (procedural->get_ground_energy() * scale);
					} else {
						const float t = angle / (Math_PI * 0.5);
						c = procedural->get_sky_horizon_color().to_linear().linear_interpolate(procedural->get_sky_top_color().to_linear(), Math::ease(1.0 - t, procedural->get_sky_curve()));
						c = c * (procedural->get_sky_energy() * scale);
					}
				} else if (img.is_valid()) {
					const float u = Math::fposmod(Math::atan2(d.x, d.z) / float(Math_TAU), 1.0f);
					c = img->get_pixel(MIN(int(u * img->get_width()), img->get_width() - 1), MIN(int(angle / Math_PI * img->get_height()), img->get_height() - 1));
					if (srgb) {
						c = c.to_linear();
					}
					c = c * scale;
				}
				sum += c;
			}
			sum = sum * (1.0 / 16.0);
			float *texel = w + (y * SKY_WIDTH + x) * 4;
			texel[0] = sum.r;
			texel[1] = sum.g;
			texel[2] = sum.b;
			texel[3] = 1;
			average += MAX(sum.r, MAX(sum.g, sum.b));
		}
	}
	if (img.is_valid()) {
		img->unlock();
		// A painted sun is far brighter than the rest of the sky and would make
		// the probes flicker. A DirectionalLight provides the sun.
		const float limit = average / (SKY_WIDTH * SKY_HEIGHT) * 8.0;
		for (int i = 0; i < SKY_WIDTH * SKY_HEIGHT; i++) {
			const float peak = MAX(w[i * 4], MAX(w[i * 4 + 1], w[i * 4 + 2]));
			if (peak > limit && peak > 0) {
				for (int c = 0; c < 3; c++) {
					w[i * 4 + c] *= limit / peak;
				}
			}
		}
	}
	_upload(tex_sky, data);
}

void RTGIVolume::_send_environment() {
	float full = CLAMP(env->get_rtgi_full_distance(), 0.0f, max_distance * 0.99f);
	PoolVector<Vector3> params;
	params.push_back(Vector3(NX, NY, NZ));
	params.push_back(Vector3(spacing0, cascade_count, env->get_rtgi_normal_bias()));
	params.push_back(Vector3(env->get_rtgi_energy(), full, max_distance));
	const RTGIQuality quality = RTGIQuality::get();
	params.push_back(Vector3(quality.visibility_rays && env->get_rtgi_probe_visibility_rays() ? 1 : 0,
			quality.shadows && env->get_rtgi_ray_traced_shadows() ? 1 : 0,
			quality.reflections && env->get_rtgi_reflections() ? env->get_rtgi_reflection_max_roughness() : 0));
	for (int i = 0; i < MAX_CASCADES; i++) {
		params.push_back(cascades[i].origin);
	}
	for (int i = 0; i < reflection_lights.size(); i++) {
		params.push_back(reflection_lights[i]);
	}
	VisualServer *vs = VisualServer::get_singleton();
	vs->environment_set_rtgi(env->get_rid(), true, vs->viewport_get_texture(vp_blend[current]), tex_scene, params);
	env_sent = true;
}

void RTGIVolume::prepare() {
	// A project wide ceiling, so that weaker cards can run heavier scenes.
	const RTGIQuality quality = RTGIQuality::get();
	int rays = CLAMP(MIN(env->get_rtgi_rays_per_probe(), quality.max_rays), 16, 256);
	float spacing = CLAMP(env->get_rtgi_probe_spacing() * quality.spacing_scale, 0.25f, 16.0f);
	float distance = MAX(env->get_rtgi_max_distance(), 1.0f);
	// Enough cascades to reach the maximum distance ahead of the camera.
	int count = 1;
	while (count < MAX_CASCADES && (NX - 1) * 0.5 * 1.75 * spacing * (1 << (count - 1)) < distance) {
		count++;
	}
	if (!resources_ready || quality.preset != preset || rays != max_rays || count != cascade_count || spacing != spacing0) {
		_free_resources();
		max_rays = rays;
		preset = quality.preset;
		cascade_count = count;
		spacing0 = spacing;
		_create_resources();
	}
	max_distance = distance;
}

void RTGIVolume::update(Camera *p_camera, RID p_root_viewport) {
	VisualServer *vs = VisualServer::get_singleton();

	prepare();
	if (!has_geometry) {
		return; // Tracing an empty scene would let sky light into the history.
	}
	_update_transforms();
	_update_sky();
	if (env_revision != env->get_rtgi_revision()) {
		env_revision = env->get_rtgi_revision();
		still_ticks = 0;
		env_sent = false;
	}

	// Lights, which may move every frame.
	Vector<float> d;
	int new_light_count = 0;
	Vector<Vector3> new_reflection_lights;
	// Bounced light falls off the same way the direct light does.
	const float soft = bool(GLOBAL_GET("rendering/quality/shading/soft_light_falloff")) ? 1 : 0;
	for (int i = 0; i < light_ids.size() && new_light_count < MAX_LIGHTS; i++) {
		Light *l = Object::cast_to<Light>(ObjectDB::get_instance(light_ids[i]));
		if (!l || !l->is_inside_tree() || !l->is_visible_in_tree()) {
			continue;
		}
		Transform xf = l->get_global_transform();
		Color c = l->get_color().to_linear() * l->get_param(Light::PARAM_ENERGY) * l->get_param(Light::PARAM_INDIRECT_ENERGY);
		if (l->is_negative()) {
			c = c * -1.0;
		}
		int type = 0;
		Vector3 dir = xf.basis.get_axis(2).normalized(); // Towards the light.
		float range = 0, att = 1, cos_angle = 0, spot_att = 1;
		if (Object::cast_to<OmniLight>(l)) {
			type = 1;
			range = l->get_param(Light::PARAM_RANGE);
			att = l->get_param(Light::PARAM_ATTENUATION);
		} else if (Object::cast_to<SpotLight>(l)) {
			type = 2;
			dir = -dir; // Cone axis.
			range = l->get_param(Light::PARAM_RANGE);
			att = l->get_param(Light::PARAM_ATTENUATION);
			cos_angle = Math::cos(Math::deg2rad(l->get_param(Light::PARAM_SPOT_ANGLE)));
			spot_att = l->get_param(Light::PARAM_SPOT_ATTENUATION);
		}
		_push(d, xf.origin, type);
		_push(d, dir, range);
		_push(d, Vector3(c.r, c.g, c.b), att);
		_push(d, Vector3(cos_angle, spot_att, 1), soft); // Rays always test visibility.
		if (new_reflection_lights.size() < 8 * 5) {
			Color direct = l->get_color().to_linear() * l->get_param(Light::PARAM_ENERGY) * (l->is_negative() ? -1.0 : 1.0);
			new_reflection_lights.push_back(xf.origin);
			new_reflection_lights.push_back(dir);
			new_reflection_lights.push_back(Vector3(direct.r, direct.g, direct.b));
			new_reflection_lights.push_back(Vector3(range, att, type));
			new_reflection_lights.push_back(Vector3(cos_angle, spot_att, soft));
		}
		new_light_count++;
	}
	bool lights_changed = new_light_count != light_count || d.size() != light_data.size() ||
			(d.size() && memcmp(d.ptr(), light_data.ptr(), d.size() * sizeof(float)) != 0);
	if (lights_changed) {
		light_data = d;
		light_count = new_light_count;
		_upload(tex_lights, light_data);
		still_ticks = 0;
	}

	bool reflection_lights_changed = new_reflection_lights.size() != reflection_lights.size();
	for (int i = 0; !reflection_lights_changed && i < new_reflection_lights.size(); i++) {
		reflection_lights_changed = new_reflection_lights[i] != reflection_lights[i];
	}
	if (reflection_lights_changed) {
		reflection_lights = new_reflection_lights;
		env_sent = false;
	}

	Transform camera = p_camera->get_camera_transform();
	for (int i = 0; i < cascade_count; i++) {
		if (_target_origin(i, camera) != cascades[i].origin) {
			still_ticks = 0;
		}
	}

	// Once nothing has changed for long enough to converge, only trickle.
	tick_count++;
	still_ticks++;
	static const int schedules[MAX_CASCADES][8] = {
		{ 0 }, { 0, 1 }, { 0, 1, 0, 2 }, { 0, 1, 0, 2, 0, 1, 0, 3 }
	};
	static const int lengths[MAX_CASCADES] = { 1, 2, 4, 8 };
	int length = lengths[cascade_count - 1];
	bool idle = still_ticks > 90 * length;
	if (idle && tick_count % IDLE_INTERVAL != 0) {
		if (!env_sent) {
			_send_environment();
		}
		return;
	}

	int c = schedules[cascade_count - 1][update_count % length];
	if (update_count < (uint64_t)cascade_count) {
		c = update_count; // Fill every cascade once, straight away.
	}
	Cascade &cascade = cascades[c];
	Vector3 origin_prev = cascade.origin;
	Vector3 origin_new = _target_origin(c, camera);
	float cascade_spacing = spacing0 * (1 << c);
	int cascade_rays = MAX(16, max_rays >> MIN(c, 2));

	// Cascades updated less often take bigger steps to converge as fast.
	int elapsed = cascade.valid ? CLAMP((int)(update_count - cascade.last_update), 1, length) : 1;
	float blend = 1.0 - Math::pow(CLAMP(env->get_rtgi_hysteresis(), 0.0f, 0.99f), (float)elapsed);
	blend = MAX(blend, 1.0f / float(cascade.updates + 1));

	Vector3 axis(Math::randf() - 0.5, Math::randf() - 0.5, Math::randf() - 0.5);
	Basis rot(axis.length() > 0.01 ? axis.normalized() : Vector3(0, 1, 0), Math::randf() * Math_TAU);

	int next = 1 - current;
	RID prev_tex = vs->viewport_get_texture(vp_blend[current]);
	RID ray_tex = vs->viewport_get_texture(vp_trace);

	RID mats[3] = { mat_trace, mat_blend[next], mat_cache };
	for (int i = 0; i < 3; i++) {
		vs->material_set_param(mats[i], "spacing0", spacing0);
		vs->material_set_param(mats[i], "nx", float(NX));
		vs->material_set_param(mats[i], "ny", float(NY));
		vs->material_set_param(mats[i], "nz", float(NZ));
		vs->material_set_param(mats[i], "rays", float(cascade_rays));
		vs->material_set_param(mats[i], "ray_rotation", Transform(rot, Vector3()));
		vs->material_set_param(mats[i], "cascade", c);
		vs->material_set_param(mats[i], "origin_new", origin_new);
		vs->material_set_param(mats[i], "cam_pos", camera.origin);
		vs->material_set_param(mats[i], "range_max", max_distance);
		vs->material_set_param(mats[i], "prev_atlas", prev_tex);
	}
	static const char *origin_names[MAX_CASCADES] = { "origin0", "origin1", "origin2", "origin3" };
	// The probe rays and the surface cache light surfaces the same way.
	bool use_cache = bool(GLOBAL_GET("rendering/quality/rtgi/surface_cache")) && cache_texels > 0;
	RID lit[2] = { mat_trace, mat_cache };
	for (int m = 0; m < 2; m++) {
		vs->material_set_param(lit[m], "scene", tex_scene);
		vs->material_set_param(lit[m], "lights", tex_lights);
		vs->material_set_param(lit[m], "light_count", light_count);
		vs->material_set_param(lit[m], "bounce", env->get_rtgi_bounce());
		vs->material_set_param(lit[m], "normal_bias", env->get_rtgi_normal_bias());
		vs->material_set_param(lit[m], "probe_visibility", RTGIQuality::get().visibility_rays && env->get_rtgi_probe_visibility_rays() ? 1.0 : 0.0);
		vs->material_set_param(lit[m], "cascades", cascade_count);
		// Earlier light is read where each cascade was when it was last written.
		for (int i = 0; i < MAX_CASCADES; i++) {
			vs->material_set_param(lit[m], origin_names[i], cascades[i].origin);
		}
	}
	vs->material_set_param(mat_trace, "sky_map", tex_sky);
	vs->material_set_param(mat_trace, "cache", vs->viewport_get_texture(vp_cache));
	vs->material_set_param(mat_trace, "cache_generation", use_cache ? float(cache_generation) : 0.0f);
	if (use_cache) {
		// Small scenes refresh the whole cache each time, larger ones a slice.
		int slices = (cache_texels + CACHE_PER_UPDATE - 1) / CACHE_PER_UPDATE;
		vs->material_set_param(mat_cache, "cache_generation", float(cache_generation));
		vs->material_set_param(mat_cache, "owner_start", cache_owner_start);
		vs->material_set_param(mat_cache, "texel_count", cache_texels);
		vs->material_set_param(mat_cache, "slices", slices);
		vs->material_set_param(mat_cache, "phase", cache_fill ? -1 : int(cache_updates++ % slices));
		cache_fill = false;
	}
	vs->material_set_param(mat_blend[next], "origin_prev", origin_prev);
	vs->material_set_param(mat_blend[next], "ray_data", ray_tex);
	vs->material_set_param(mat_blend[next], "blend", blend);
	vs->material_set_param(mat_blend[next], "max_distance", float(cascade_spacing * Math::sqrt(3.0) * 1.5));

	// Child viewports draw before their parents: trace first, then blend,
	// and all of it before the main viewport.
	vs->viewport_set_parent_viewport(vp_blend[0], p_root_viewport);
	vs->viewport_set_parent_viewport(vp_blend[1], p_root_viewport);
	vs->viewport_set_parent_viewport(vp_trace, vp_blend[next]);
	vs->viewport_set_update_mode(vp_trace, VS::VIEWPORT_UPDATE_ONCE);
	if (use_cache) {
		vs->viewport_set_parent_viewport(vp_cache, vp_trace);
		vs->viewport_set_update_mode(vp_cache, VS::VIEWPORT_UPDATE_ONCE);
	}
	vs->viewport_set_update_mode(vp_blend[next], VS::VIEWPORT_UPDATE_ONCE);

	cascade.origin = origin_new;
	cascade.valid = true;
	cascade.updates++;
	cascade.last_update = update_count;
	update_count++;
	current = next;
	_send_environment();
}

RTGIVolume::RTGIVolume() {
	resources_ready = false;
	max_rays = 0;
	preset = 0;
	cascade_count = 0;
	spacing0 = 0;
	max_distance = 0;
	scene_hash = 0;
	has_geometry = false;
	has_anchor = false;
	built_tris = 0;
	build_pending = false;
	instance_capacity = 64;
	node_texels = 0;
	cache_texels = 0;
	cache_owner_start = 0;
	cache_generation = 0;
	cache_updates = 0;
	cache_fill = false;
	light_count = 0;
	tick_count = 0;
	env_revision = 0;
	camera_id = 0;
	seen = false;
	_reset_history();
}

RTGIVolume::~RTGIVolume() {
	_free_resources();
}
