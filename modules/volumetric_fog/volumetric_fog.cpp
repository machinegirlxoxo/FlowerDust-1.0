#include "volumetric_fog.h"

#include "core/math/math_funcs.h"
#include "fog_shader.h"
#include "scene/3d/light.h"
#include "scene/3d/mesh_instance.h"
#include "scene/main/viewport.h"
#include "scene/resources/primitive_meshes.h"
#include "scene/resources/world.h"
#include "servers/visual_server.h"

void VolumetricFogVolume::_notification(int p_what) {
	if (p_what == NOTIFICATION_ENTER_TREE) {
		add_to_group("_volumetric_fog_volumes");
		// Volumes work without any WorldEnvironment too.
		Viewport *viewport = get_viewport();
		if (!viewport->has_meta("_volumetric_fog") || !ObjectDB::get_instance(ObjectID(uint64_t(viewport->get_meta("_volumetric_fog"))))) {
			VolumetricFogRenderer *renderer = memnew(VolumetricFogRenderer);
			viewport->set_meta("_volumetric_fog", renderer->get_instance_id());
			viewport->call_deferred("add_child", renderer);
		}
	}
}

void VolumetricFogVolume::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_extents", "extents"), &VolumetricFogVolume::set_extents);
	ClassDB::bind_method(D_METHOD("get_extents"), &VolumetricFogVolume::get_extents);
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "extents"), "set_extents", "get_extents");
	ClassDB::bind_method(D_METHOD("set_density", "density"), &VolumetricFogVolume::set_density);
	ClassDB::bind_method(D_METHOD("get_density"), &VolumetricFogVolume::get_density);
	ADD_PROPERTY(PropertyInfo(Variant::REAL, "density", PROPERTY_HINT_RANGE, "0,4,0.001,or_greater"), "set_density", "get_density");
	ClassDB::bind_method(D_METHOD("set_color", "color"), &VolumetricFogVolume::set_color);
	ClassDB::bind_method(D_METHOD("get_color"), &VolumetricFogVolume::get_color);
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "color"), "set_color", "get_color");
	ClassDB::bind_method(D_METHOD("set_edge_softness", "softness"), &VolumetricFogVolume::set_edge_softness);
	ClassDB::bind_method(D_METHOD("get_edge_softness"), &VolumetricFogVolume::get_edge_softness);
	ADD_PROPERTY(PropertyInfo(Variant::REAL, "edge_softness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_edge_softness", "get_edge_softness");
	ClassDB::bind_method(D_METHOD("set_fill_interiors", "fill"), &VolumetricFogVolume::set_fill_interiors);
	ClassDB::bind_method(D_METHOD("get_fill_interiors"), &VolumetricFogVolume::get_fill_interiors);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "fill_interiors"), "set_fill_interiors", "get_fill_interiors");
}

void VolumetricFogRenderer::_add_mesh(const Ref<Mesh> &p_mesh, const Transform &p_xform, PoolVector<Vector3> &r_faces) {
	if (p_mesh.is_null()) {
		return;
	}
	PoolVector<Face3> faces = p_mesh->get_faces();
	PoolVector<Face3>::Read read = faces.read();
	for (int i = 0; i < faces.size(); i++) {
		for (int j = 0; j < 3; j++) {
			r_faces.push_back(p_xform.xform(read[i].vertex[j]));
		}
	}
}

void VolumetricFogRenderer::_collect(Node *p_node, PoolVector<Vector3> &r_faces) {
	if (p_node->is_in_group("fog_ignore")) {
		return;
	}

	Light *light = Object::cast_to<Light>(p_node);
	if (light) {
		if (Object::cast_to<DirectionalLight>(light)) {
			suns.push_back(light->get_instance_id());
		} else {
			lights.push_back(light->get_instance_id());
		}
	}

	Spatial *spatial = Object::cast_to<Spatial>(p_node);
	if (spatial && spatial->is_visible_in_tree() && spatial->get_viewport()->find_world() == get_viewport()->find_world()) {
		Transform to_world = spatial->get_global_transform();
		MeshInstance *mi = Object::cast_to<MeshInstance>(spatial);
		if (mi) {
			_add_mesh(mi->get_mesh(), to_world, r_faces);
			_add_solid(mi->get_mesh(), to_world, mi->get_material_override(), mi);
		} else if (spatial->has_method("get_meshes")) {
			// CSG shapes and GridMaps: pairs of Transform and Mesh.
			Array meshes = spatial->call("get_meshes");
			for (int i = 0; i + 1 < meshes.size(); i += 2) {
				const Transform offset = meshes[i];
				_add_mesh(meshes[i + 1], to_world * offset, r_faces);
				_add_solid(meshes[i + 1], to_world * offset, Ref<Material>());
			}
		}
	}

	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect(p_node->get_child(i), r_faces);
	}
}

// Indoors means most upward rays hit a roof and most level rays hit a wall.
// Alleys fail the first test, porches and awnings fail the second.
bool VolumetricFogRenderer::_is_enclosed(const Ref<TriangleMesh> &p_mesh, const Vector3 &p_from, float p_length) const {
	const float roof_threshold = 0.75;
	const float wall_threshold = 0.65;
	Vector3 point, normal;

	const int roof_rays = 9;
	int hits = 0;
	for (int i = 0; i < roof_rays; i++) {
		Vector3 dir(0, 1, 0);
		if (i > 0) {
			float elevation = Math::deg2rad(i <= 4 ? 75.0f : 55.0f);
			float angle = (i - 1) * Math_PI * 0.5 + (i <= 4 ? 0.0 : Math_PI * 0.25);
			dir = Vector3(Math::cos(angle) * Math::cos(elevation), Math::sin(elevation), Math::sin(angle) * Math::cos(elevation));
		}
		// Only surfaces that face up or down are roofs. A tall wall beside an
		// open courtyard or alley also stops steep rays.
		if (p_mesh->intersect_segment(p_from, p_from + dir * p_length, point, normal) && Math::abs(normal.y) > 0.3) {
			hits++;
		}
		// Most cells are open air: stop once the roof test cannot pass.
		if (hits + (roof_rays - 1 - i) < roof_threshold * roof_rays) {
			return false;
		}
	}
	if (hits < roof_threshold * roof_rays) {
		return false;
	}

	const int wall_rays = 12;
	hits = 0;
	for (int i = 0; i < wall_rays; i++) {
		float angle = (i + 0.37) * Math_TAU / wall_rays;
		Vector3 dir = Vector3(Math::cos(angle), 0, Math::sin(angle));
		if (p_mesh->intersect_segment(p_from, p_from + dir * p_length, point, normal)) {
			hits++;
		}
	}
	return hits >= wall_threshold * wall_rays;
}

void VolumetricFogRenderer::bake_interiors() {
	ERR_FAIL_COND(!is_inside_tree());

	lights.clear();
	suns.clear();
	solid_faces = PoolVector<Vector3>();
	PoolVector<Vector3> faces;
	_collect(get_viewport(), faces);
	frames_until_bake = -1;

	// The grid covers all the geometry, so no room is left out.
	AABB bounds;
	{
		PoolVector<Vector3>::Read read = faces.read();
		for (int i = 0; i < faces.size(); i++) {
			if (i == 0) {
				bounds.position = read[0];
			} else {
				bounds.expand_to(read[i]);
			}
		}
	}
	bounds.grow_by(1.0);
	grid_min = bounds.position;
	grid_size = bounds.size;

	Ref<Environment> env = get_viewport()->find_world()->get_environment();
	float cell_size = env.is_valid() ? MAX(env->get_volumetric_fog_interior_cell_size(), 0.1f) : 0.5f;
	while (Math::ceil(grid_size.x / cell_size) * Math::ceil(grid_size.y / cell_size) * Math::ceil(grid_size.z / cell_size) > MAX_CELLS ||
			grid_size[grid_size.max_axis()] / cell_size > MAX_AXIS_CELLS) {
		cell_size *= 1.1;
	}
	for (int i = 0; i < 3; i++) {
		cells[i] = CLAMP(int(Math::ceil(grid_size[i] / cell_size)), 1, MAX_AXIS_CELLS);
	}
	const int total = cells[0] * cells[1] * cells[2];
	interior.resize(total);
	uint8_t *w = interior.ptrw();
	memset(w, 0, total);

	const Vector3 step(grid_size.x / cells[0], grid_size.y / cells[1], grid_size.z / cells[2]);

	if (faces.size() >= 3) {
		Ref<TriangleMesh> mesh;
		mesh.instance();
		mesh->create(faces);
		const float length = grid_size.length();

		for (int z = 0; z < cells[2]; z++) {
			for (int y = 0; y < cells[1]; y++) {
				for (int x = 0; x < cells[0]; x++) {
					Vector3 p = grid_min + Vector3(x + 0.5, y + 0.5, z + 0.5) * step;
					if (_is_enclosed(mesh, p, length)) {
						w[(z * cells[1] + y) * cells[0] + x] = 255;
					}
				}
			}
		}

		// Texture filtering would blend indoor cells with the outdoor ones on
		// the far side of a thin wall, leaking fog into the room. Clear those
		// too. Cells seen through a door or window are left alone.
		Vector<uint8_t> detected = interior;
		const uint8_t *r = detected.ptr();
		w = interior.ptrw();
		Vector3 point, normal;
		for (int z = 0; z < cells[2]; z++) {
			for (int y = 0; y < cells[1]; y++) {
				for (int x = 0; x < cells[0]; x++) {
					const int index = (z * cells[1] + y) * cells[0] + x;
					if (r[index]) {
						continue;
					}
					Vector3 p = grid_min + Vector3(x + 0.5, y + 0.5, z + 0.5) * step;
					for (int n = 0; n < 27 && !w[index]; n++) {
						const int nx = x + n % 3 - 1;
						const int ny = y + (n / 3) % 3 - 1;
						const int nz = z + n / 9 - 1;
						if (nx < 0 || ny < 0 || nz < 0 || nx >= cells[0] || ny >= cells[1] || nz >= cells[2] || !r[(nz * cells[1] + ny) * cells[0] + nx]) {
							continue;
						}
						Vector3 q = grid_min + Vector3(nx + 0.5, ny + 0.5, nz + 0.5) * step;
						if (mesh->intersect_segment(p, q, point, normal)) {
							w[index] = 255;
						}
					}
				}
			}
		}
	}

	solid_mesh.unref();
	if (solid_faces.size() >= 3) {
		solid_mesh.instance();
		solid_mesh->create(solid_faces);
	}
	baked_sun_dir = Vector3(); // The sun map is made again when needed.

	interior_map = _make_map(interior);
	material->set_shader_param("interior_map", interior_map);
	material->set_shader_param("grid_min", grid_min);
	material->set_shader_param("grid_size", grid_size);
}

Ref<Texture3D> VolumetricFogRenderer::_make_map(const Vector<uint8_t> &p_cells) const {
	Ref<Texture3D> map;
	map.instance();
	map->create(cells[0], cells[1], cells[2], Image::FORMAT_R8, Texture3D::FLAG_FILTER);
	const int slice = cells[0] * cells[1];
	for (int z = 0; z < cells[2]; z++) {
		PoolVector<uint8_t> data;
		data.resize(slice);
		{
			PoolVector<uint8_t>::Write write = data.write();
			memcpy(write.ptr(), p_cells.ptr() + z * slice, slice);
		}
		Ref<Image> image;
		image.instance();
		image->create(cells[0], cells[1], false, Image::FORMAT_R8, data);
		map->set_layer_data(image, z);
	}
	return map;
}

// Glass and other see-through surfaces let the sun in.
void VolumetricFogRenderer::_add_solid(const Ref<Mesh> &p_mesh, const Transform &p_xform, const Ref<Material> &p_override, const MeshInstance *p_instance) {
	if (p_mesh.is_null()) {
		return;
	}
	for (int s = 0; s < p_mesh->get_surface_count(); s++) {
		Ref<Material> mat = p_override;
		if (mat.is_null() && p_instance && s < p_instance->get_surface_material_count()) {
			mat = p_instance->get_surface_material(s);
		}
		if (mat.is_null()) {
			mat = p_mesh->surface_get_material(s);
		}
		const SpatialMaterial *spatial = Object::cast_to<SpatialMaterial>(mat.ptr());
		if (spatial && spatial->get_feature(SpatialMaterial::FEATURE_TRANSPARENT)) {
			continue;
		}
		if (p_mesh->surface_get_primitive_type(s) != Mesh::PRIMITIVE_TRIANGLES) {
			continue;
		}
		const Array arrays = p_mesh->surface_get_arrays(s);
		const PoolVector<Vector3> vertices = arrays[Mesh::ARRAY_VERTEX];
		const PoolVector<int> indices = arrays[Mesh::ARRAY_INDEX];
		const int count = indices.size() ? indices.size() : vertices.size();
		PoolVector<Vector3>::Read v = vertices.read();
		PoolVector<int>::Read idx = indices.read();
		for (int i = 0; i + 2 < count; i += 3) {
			for (int c = 0; c < 3; c++) {
				solid_faces.push_back(p_xform.xform(v[indices.size() ? idx[i + c] : i + c]));
			}
		}
	}
}

// Casts a ray from every cell toward the sun.
void VolumetricFogRenderer::_bake_sun(const Vector3 &p_to_sun) {
	Vector<uint8_t> lit;
	lit.resize(cells[0] * cells[1] * cells[2]);
	uint8_t *w = lit.ptrw();
	const Vector3 step(grid_size.x / cells[0], grid_size.y / cells[1], grid_size.z / cells[2]);
	const Vector3 reach = p_to_sun * grid_size.length();
	Vector3 point, normal;
	for (int z = 0; z < cells[2]; z++) {
		for (int y = 0; y < cells[1]; y++) {
			for (int x = 0; x < cells[0]; x++) {
				const Vector3 p = grid_min + Vector3(x + 0.5, y + 0.5, z + 0.5) * step;
				const bool blocked = solid_mesh.is_valid() && solid_mesh->intersect_segment(p, p + reach, point, normal);
				w[(z * cells[1] + y) * cells[0] + x] = blocked ? 0 : 255;
			}
		}
	}
	// Soften the steps left by the grid, one axis at a time.
	const int stride[3] = { 1, cells[0], cells[0] * cells[1] };
	for (int axis = 0; axis < 3; axis++) {
		const Vector<uint8_t> source = lit;
		const uint8_t *r = source.ptr();
		w = lit.ptrw();
		for (int i = 0; i < source.size(); i++) {
			const int at = (i / stride[axis]) % cells[axis];
			const int before = at > 0 ? i - stride[axis] : i;
			const int after = at < cells[axis] - 1 ? i + stride[axis] : i;
			w[i] = (r[before] + 2 * r[i] + r[after]) / 4;
		}
	}
	sun_map = _make_map(lit);
	material->set_shader_param("sun_map", sun_map);
	baked_sun_dir = p_to_sun;
}

void VolumetricFogRenderer::_update_sun(bool p_enabled) {
	DirectionalLight *sun = nullptr;
	for (int i = 0; p_enabled && i < suns.size() && !sun; i++) {
		DirectionalLight *light = Object::cast_to<DirectionalLight>(ObjectDB::get_instance(suns[i]));
		if (light && light->is_inside_tree() && light->is_visible_in_tree() && !light->is_negative()) {
			sun = light;
		}
	}
	const bool on = sun && !interior.empty();
	material->set_shader_param("sun_on", on);
	if (!on) {
		return;
	}
	const Vector3 to_sun = sun->get_global_transform().basis.get_axis(2).normalized();
	// A slowly turning sun is only traced again every couple of degrees.
	if (baked_sun_dir.dot(to_sun) < 0.9994) {
		_bake_sun(to_sun);
	}
	const Color color = sun->get_color().to_linear();
	material->set_shader_param("sun_dir", to_sun);
	material->set_shader_param("sun_color", Vector3(color.r, color.g, color.b) * sun->get_param(Light::PARAM_ENERGY));
}

bool VolumetricFogRenderer::is_interior(const Vector3 &p_global_position) const {
	if (interior.empty()) {
		return false;
	}
	Vector3 local = p_global_position - grid_min;
	int c[3];
	for (int i = 0; i < 3; i++) {
		c[i] = int(Math::floor(local[i] / grid_size[i] * cells[i]));
		if (c[i] < 0 || c[i] >= cells[i]) {
			return false;
		}
	}
	return interior[(c[2] * cells[1] + c[1]) * cells[0] + c[0]] != 0;
}

int VolumetricFogRenderer::get_interior_cell_count() const {
	int count = 0;
	for (int i = 0; i < interior.size(); i++) {
		count += interior[i] ? 1 : 0;
	}
	return count;
}

void VolumetricFogRenderer::_update_lights() {
	PoolVector<uint8_t> data;
	data.resize(3 * MAX_LIGHTS * 4 * sizeof(float));
	int count = 0;
	{
		PoolVector<uint8_t>::Write write = data.write();
		float *f = (float *)write.ptr();
		memset(f, 0, data.size());
		for (int i = 0; i < lights.size() && count < MAX_LIGHTS; i++) {
			Light *light = Object::cast_to<Light>(ObjectDB::get_instance(lights[i]));
			if (!light || !light->is_inside_tree() || !light->is_visible_in_tree()) {
				continue;
			}
			const Transform xform = light->get_global_transform();
			// Indoor lamps must not light the fog outside through walls.
			if (is_interior(xform.origin)) {
				continue;
			}
			float *row = f + count * 12;
			const Color color = light->get_color().to_linear();
			const float energy = light->get_param(Light::PARAM_ENERGY) * (light->is_negative() ? -1.0 : 1.0);
			row[0] = xform.origin.x;
			row[1] = xform.origin.y;
			row[2] = xform.origin.z;
			row[3] = light->get_param(Light::PARAM_RANGE);
			row[4] = color.r * energy;
			row[5] = color.g * energy;
			row[6] = color.b * energy;
			const Vector3 forward = -xform.basis.get_axis(2).normalized();
			row[8] = forward.x;
			row[9] = forward.y;
			row[10] = forward.z;
			row[11] = Object::cast_to<SpotLight>(light) ? Math::cos(Math::deg2rad(light->get_param(Light::PARAM_SPOT_ANGLE))) : -2.0;
			count++;
		}
	}
	_upload(light_data, "light_data", data, 3, MAX_LIGHTS);
	material->set_shader_param("light_count", count);
}

void VolumetricFogRenderer::_upload(Ref<ImageTexture> &r_texture, const StringName &p_uniform, const PoolVector<uint8_t> &p_data, int p_width, int p_height) {
	Ref<Image> image;
	image.instance();
	image->create(p_width, p_height, false, Image::FORMAT_RGBAF, p_data);
	if (r_texture.is_null()) {
		r_texture.instance();
		r_texture->create_from_image(image, 0);
		material->set_shader_param(p_uniform, r_texture);
	} else {
		r_texture->set_data(image);
	}
}

void VolumetricFogRenderer::_update() {
	Ref<World> world = get_viewport()->find_world();
	Ref<Environment> env = world->get_environment();
	const bool global = env.is_valid() && env->is_volumetric_fog_enabled();

	PoolVector<uint8_t> data;
	data.resize(6 * MAX_VOLUMES * 4 * sizeof(float));
	int count = 0;
	{
		List<Node *> nodes;
		get_tree()->get_nodes_in_group("_volumetric_fog_volumes", &nodes);
		PoolVector<uint8_t>::Write write = data.write();
		float *f = (float *)write.ptr();
		memset(f, 0, data.size());
		for (List<Node *>::Element *E = nodes.front(); E && count < MAX_VOLUMES; E = E->next()) {
			VolumetricFogVolume *volume = Object::cast_to<VolumetricFogVolume>(E->get());
			if (!volume || !volume->is_visible_in_tree() || volume->get_world() != world) {
				continue;
			}
			const Transform inv = volume->get_global_transform().affine_inverse();
			float *row = f + count * 24;
			for (int r = 0; r < 3; r++) {
				for (int c = 0; c < 3; c++) {
					row[r * 4 + c] = inv.basis[r][c];
				}
				row[r * 4 + 3] = inv.origin[r];
				row[12 + r] = volume->get_extents()[r];
			}
			row[15] = volume->get_density();
			const Color color = volume->get_color().to_linear();
			row[16] = color.r;
			row[17] = color.g;
			row[18] = color.b;
			row[20] = volume->get_edge_softness();
			row[21] = volume->get_fill_interiors() ? 1.0 : 0.0;
			count++;
		}
	}

	const bool active = global || count > 0;
	VisualServer *vs = VisualServer::get_singleton();
	vs->instance_set_scenario(instance, world->get_scenario());
	vs->instance_set_visible(instance, active);
	if (!active) {
		return;
	}
	// A new scene needs its own interiors and lights.
	Node *scene = get_tree()->get_current_scene();
	const ObjectID id = scene ? scene->get_instance_id() : 0;
	if (id != baked_scene) {
		baked_scene = id;
		frames_until_bake = 2;
	}
	if (frames_until_bake > 0) {
		frames_until_bake--;
	} else if (frames_until_bake == 0) {
		bake_interiors();
	}

	_upload(volume_data, "volume_data", data, 6, MAX_VOLUMES);
	material->set_shader_param("volume_count", count);

	// Without an Environment the defaults still apply to the volumes.
	Ref<Environment> settings = env;
	if (settings.is_null()) {
		settings.instance();
	}
	static const char *names[] = { "density", "color", "sky_color", "base_height", "height_falloff", "max_distance", "wisp_amount", "wisp_scale", "wisp_height", "wind", "light_scatter", "steps", "cover" };
	for (int i = 0; i < 13; i++) {
		const String name = names[i];
		const StringName uniform = name == "color" ? "fog_color" : name;
		material->set_shader_param(uniform, settings->get("volumetric_fog_" + name));
	}
	if (settings->is_volumetric_fog_using_sky_light()) {
		// RTGI's sky light. Scaled in linear space, then turned back to sRGB
		// for the color uniforms.
		Color sky = settings->get_rtgi_sky_color().to_linear() * settings->get_rtgi_sky_energy();
		sky.a = 1.0;
		material->set_shader_param("fog_color", sky.to_srgb());
		material->set_shader_param("sky_color", sky.to_srgb());
	}
	if (!global) {
		material->set_shader_param("density", 0.0);
	}
	_update_lights();
	_update_sun(settings->is_volumetric_fog_sun_scattering());
}

void VolumetricFogRenderer::_notification(int p_what) {
	VisualServer *vs = VisualServer::get_singleton();
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			instance = vs->instance_create2(quad->get_rid(), get_viewport()->find_world()->get_scenario());
			vs->instance_geometry_set_material_override(instance, material->get_rid());
			vs->instance_geometry_set_cast_shadows_setting(instance, VS::SHADOW_CASTING_SETTING_OFF);
			vs->instance_set_visible(instance, false);
			add_to_group("volumetric_fog");
			set_process_internal(true);
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			_update();
		} break;
		case NOTIFICATION_EXIT_TREE: {
			vs->free(instance);
			instance = RID();
		} break;
	}
}

// Tiling value noise for the wisps.
static Ref<Texture3D> make_noise() {
	const int size = 32;
	const int period = 8;
	float lattice[period * period * period];
	uint32_t seed = 12345;
	for (int i = 0; i < period * period * period; i++) {
		seed = seed * 1664525u + 1013904223u;
		lattice[i] = (seed >> 24) / 255.0f;
	}

	Ref<Texture3D> texture;
	texture.instance();
	texture->create(size, size, size, Image::FORMAT_R8, Texture3D::FLAG_FILTER | Texture3D::FLAG_REPEAT);
	for (int z = 0; z < size; z++) {
		PoolVector<uint8_t> data;
		data.resize(size * size);
		{
			PoolVector<uint8_t>::Write write = data.write();
			for (int y = 0; y < size; y++) {
				for (int x = 0; x < size; x++) {
					const float p[3] = { x * period / float(size), y * period / float(size), z * period / float(size) };
					float value = 0.0f;
					for (int c = 0; c < 8; c++) {
						float weight = 1.0f;
						int index = 0;
						for (int a = 2; a >= 0; a--) {
							const int base = int(p[a]);
							float t = p[a] - base;
							t = t * t * (3.0f - 2.0f * t);
							const int bit = (c >> a) & 1;
							weight *= bit ? t : 1.0f - t;
							index = index * period + (base + bit) % period;
						}
						value += weight * lattice[index];
					}
					write[y * size + x] = uint8_t(CLAMP(value * 255.0f, 0.0f, 255.0f));
				}
			}
		}
		Ref<Image> image;
		image.instance();
		image->create(size, size, false, Image::FORMAT_R8, data);
		texture->set_layer_data(image, z);
	}
	return texture;
}

void VolumetricFogRenderer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("bake_interiors"), &VolumetricFogRenderer::bake_interiors);
	ClassDB::bind_method(D_METHOD("is_interior", "global_position"), &VolumetricFogRenderer::is_interior);
	ClassDB::bind_method(D_METHOD("get_interior_cell_count"), &VolumetricFogRenderer::get_interior_cell_count);
}

VolumetricFogRenderer::VolumetricFogRenderer() {
	cells[0] = cells[1] = cells[2] = 0;

	Ref<Shader> shader;
	shader.instance();
	shader->set_code(VOLUMETRIC_FOG_SHADER);
	material.instance();
	material->set_shader(shader);
	material->set_render_priority(Material::RENDER_PRIORITY_MAX - 1); // Fog cards draw over it.

	Ref<QuadMesh> mesh;
	mesh.instance();
	mesh->set_size(Vector2(2, 2));
	mesh->set_custom_aabb(AABB(Vector3(-1e6, -1e6, -1e6), Vector3(2e6, 2e6, 2e6)));
	quad = mesh;

	material->set_shader_param("noise_map", make_noise());
}
