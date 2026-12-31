#include "baked_light_mass.h"

#include "core/engine.h"
#include "scene/main/viewport.h"
#include "scene/resources/primitive_meshes.h"
#include "scene/resources/world.h"

// Darkens and tints the surfaces around one moving object. The object is
// treated as an ellipsoid, so no shadow map or ray tracing is needed.
static const char *MOVING_SHADOW_SHADER = R"(
shader_type spatial;
render_mode unshaded, blend_mul, depth_draw_never, depth_test_disable, cull_front;

uniform mat4 to_local;
uniform vec3 center;
uniform vec3 half_size;
uniform vec3 to_sun;
uniform float sun_strength;
uniform vec3 bounce_color;

void fragment() {
	float depth = textureLod(DEPTH_TEXTURE, SCREEN_UV, 0.0).r;
	vec4 view = INV_PROJECTION_MATRIX * vec4(vec3(SCREEN_UV, depth) * 2.0 - 1.0, 1.0);
	vec3 world = (CAMERA_MATRIX * vec4(view.xyz / view.w, 1.0)).xyz;
	vec3 q = ((to_local * vec4(world, 1.0)).xyz - center) / half_size;
	// The object does not shade itself. Its floor contact still counts.
	if (depth >= 0.99999 || (all(lessThan(abs(q), vec3(1.02))) && q.y > -0.96)) {
		discard;
	}
	vec3 s = normalize((to_local * vec4(to_sun, 0.0)).xyz / half_size);
	float along = dot(-q, s);
	float shadow = along > 0.0 ? 1.0 - smoothstep(0.8, 1.5, length(q + s * along)) : 0.0;
	shadow *= 1.0 - smoothstep(3.0, 6.0, along);
	float k = length(q);
	float near = clamp(1.6 / (k * k), 0.0, 1.0) * (1.0 - smoothstep(1.5, 2.5, k));
	ALBEDO = vec3((1.0 - sun_strength * shadow) * (1.0 - 0.45 * near)) + bounce_color * 0.35 * near;
}
)";

void BakedLightMass::_find_sun(Node *p_node) {
	DirectionalLight *sun = Object::cast_to<DirectionalLight>(p_node);
	if (sun && sun->is_visible_in_tree()) {
		to_sun = sun->get_global_transform().basis.get_axis(2).normalized();
		sun_strength = 0.6;
		// Everything static is baked, so the shadow map only costs time.
		sun->set_shadow(false);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_find_sun(p_node->get_child(i));
	}
}

void BakedLightMass::_update_moving() {
	List<Node *> nodes;
	get_tree()->get_nodes_in_group("baked_moving", &nodes);
	Set<ObjectID> present;

	for (List<Node *>::Element *E = nodes.front(); E; E = E->next()) {
		MeshInstance *mi = Object::cast_to<MeshInstance>(E->get());
		if (!mi || !mi->is_visible_in_tree() || mi->get_mesh().is_null()) {
			continue;
		}
		const ObjectID id = mi->get_instance_id();
		present.insert(id);

		if (!volumes.has(id)) {
			Ref<ShaderMaterial> material;
			material.instance();
			material->set_shader(volume_shader);
			material->set_render_priority(Material::RENDER_PRIORITY_MIN);
			Ref<CubeMesh> cube;
			cube.instance();
			MeshInstance *volume = memnew(MeshInstance);
			volume->set_mesh(cube);
			volume->set_material_override(material);
			volume->set_cast_shadows_setting(GeometryInstance::SHADOW_CASTING_SETTING_OFF);
			volume->set_as_toplevel(true);
			add_child(volume);
			volumes[id] = volume;
		}

		const Transform xform = mi->get_global_transform();
		const AABB aabb = mi->get_mesh()->get_aabb();
		const Vector3 half = aabb.size * 0.5;
		const Vector3 center = aabb.position + half;
		const float radius = xform.basis.xform(half).length();

		// Big enough for the object's surroundings and its shadow.
		const Vector3 from = xform.xform(center);
		AABB reach(from - Vector3(radius, radius, radius) * 3.0, Vector3(radius, radius, radius) * 6.0);
		if (sun_strength > 0) {
			reach.expand_to(from - to_sun * radius * 7.0);
		}
		MeshInstance *volume = volumes[id];
		// The cube is 2 units wide.
		volume->set_global_transform(Transform(Basis().scaled(reach.size * 0.5), reach.position + reach.size * 0.5));

		Color bounce(0.5, 0.5, 0.5);
		Ref<SpatialMaterial> surface = mi->get_mesh()->get_surface_count() ? mi->get_mesh()->surface_get_material(0) : Ref<Material>();
		if (mi->get_material_override().is_valid()) {
			surface = mi->get_material_override();
		}
		if (surface.is_valid()) {
			bounce = surface->get_albedo().to_linear();
		}

		Ref<ShaderMaterial> material = volume->get_material_override();
		material->set_shader_param("to_local", xform.affine_inverse());
		material->set_shader_param("center", center);
		material->set_shader_param("half_size", Vector3(MAX(half.x, 0.05), MAX(half.y, 0.05), MAX(half.z, 0.05)));
		material->set_shader_param("to_sun", to_sun);
		material->set_shader_param("sun_strength", sun_strength);
		material->set_shader_param("bounce_color", Vector3(bounce.r, bounce.g, bounce.b));
	}

	// Drop the volumes of objects that are gone or hidden.
	List<ObjectID> gone;
	for (Map<ObjectID, MeshInstance *>::Element *E = volumes.front(); E; E = E->next()) {
		if (!present.has(E->key())) {
			gone.push_back(E->key());
		}
	}
	for (List<ObjectID>::Element *E = gone.front(); E; E = E->next()) {
		volumes[E->get()]->queue_delete();
		volumes.erase(E->get());
	}
}

// The suns must bake their direct light and shadows too, or the game would
// still compute them for every pixel. Saved with the scene.
void BakedLightMass::_prepare_lights(Node *p_node) {
	DirectionalLight *sun = Object::cast_to<DirectionalLight>(p_node);
	if (sun && sun->is_visible_in_tree()) {
		sun->set_bake_mode(Light::BAKE_ALL);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_prepare_lights(p_node->get_child(i));
	}
}

void BakedLightMass::_setup_runtime() {
	// Without baked data, leave the scene as it is.
	if (!is_inside_tree() || get_light_data().is_null()) {
		return;
	}

	if (disable_rtgi) {
		Ref<World> world = get_viewport()->find_world();
		Ref<Environment> env = world->get_environment();
		if (env.is_valid()) {
			env->set_rtgi_enabled(false);
		}
	}

	if (moving_shadows) {
		volume_shader.instance();
		volume_shader->set_code(MOVING_SHADOW_SHADER);
		sun_strength = 0.0;
		_find_sun(get_tree()->get_root());
		set_process_internal(true);
	}

	if (bake_reflections) {
		ReflectionProbe *probe = memnew(ReflectionProbe);
		probe->set_update_mode(ReflectionProbe::UPDATE_ONCE);
		probe->set_extents(get_extents());
		probe->set_max_distance(get_extents().length() * 2.0);
		probe->set_enable_box_projection(true);
		add_child(probe);
	}
}

void BakedLightMass::_notification(int p_what) {
	if (p_what == NOTIFICATION_READY && !Engine::get_singleton()->is_editor_hint()) {
		// Once the rest of the scene, its environment included, is in.
		call_deferred("_setup_runtime");
	}
	if (p_what == NOTIFICATION_INTERNAL_PROCESS) {
		_update_moving();
	}
}

void BakedLightMass::_bind_methods() {
	ClassDB::bind_method("_setup_runtime", &BakedLightMass::_setup_runtime);
	ClassDB::bind_method(D_METHOD("set_bake_reflections", "enable"), &BakedLightMass::set_bake_reflections);
	ClassDB::bind_method(D_METHOD("get_bake_reflections"), &BakedLightMass::get_bake_reflections);
	ClassDB::bind_method(D_METHOD("set_disable_rtgi", "disable"), &BakedLightMass::set_disable_rtgi);
	ClassDB::bind_method(D_METHOD("get_disable_rtgi"), &BakedLightMass::get_disable_rtgi);
	ClassDB::bind_method(D_METHOD("set_moving_shadows", "enable"), &BakedLightMass::set_moving_shadows);
	ClassDB::bind_method(D_METHOD("get_moving_shadows"), &BakedLightMass::get_moving_shadows);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "moving_shadows"), "set_moving_shadows", "get_moving_shadows");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "bake_reflections"), "set_bake_reflections", "get_bake_reflections");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "disable_rtgi"), "set_disable_rtgi", "get_disable_rtgi");
}

BakedLightMass::BakedLightMass() {
	set_bounces(4);
	set_use_denoiser(true);
}
