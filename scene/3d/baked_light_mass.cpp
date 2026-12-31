#include "baked_light_mass.h"

#include "core/engine.h"
#include "scene/main/viewport.h"
#include "scene/resources/world.h"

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
}

void BakedLightMass::_bind_methods() {
	ClassDB::bind_method("_setup_runtime", &BakedLightMass::_setup_runtime);
	ClassDB::bind_method(D_METHOD("set_bake_reflections", "enable"), &BakedLightMass::set_bake_reflections);
	ClassDB::bind_method(D_METHOD("get_bake_reflections"), &BakedLightMass::get_bake_reflections);
	ClassDB::bind_method(D_METHOD("set_disable_rtgi", "disable"), &BakedLightMass::set_disable_rtgi);
	ClassDB::bind_method(D_METHOD("get_disable_rtgi"), &BakedLightMass::get_disable_rtgi);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "bake_reflections"), "set_bake_reflections", "get_bake_reflections");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "disable_rtgi"), "set_disable_rtgi", "get_disable_rtgi");
}

BakedLightMass::BakedLightMass() {
	set_bounces(4);
	set_use_denoiser(true);
}
