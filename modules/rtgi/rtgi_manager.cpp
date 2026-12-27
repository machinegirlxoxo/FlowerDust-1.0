#include "rtgi_manager.h"

#include "core/engine.h"
#include "core/os/os.h"
#include "core/sort_array.h"
#include "scene/gui/control.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/resources/world.h"
#include "servers/visual_server.h"

struct RTGIDistanceSort {
	float distance;
	int index;
	bool operator<(const RTGIDistanceSort &p_other) const { return distance < p_other.distance; }
};

static Ref<Environment> _camera_environment(Camera *p_camera) {
	Ref<Environment> env = p_camera->get_environment();
	Ref<World> world = p_camera->get_world();
	if (env.is_null() && world.is_valid()) {
		env = world->get_environment();
		if (env.is_null()) {
			env = world->get_fallback_environment();
		}
	}
	return env;
}

// Which camera the probe grid follows when a World is shown by several. 0 means
// the camera is not on screen.
static int _camera_priority(SceneTree *p_tree, Camera *p_camera) {
	Viewport *viewport = p_camera->get_viewport();
	if (!viewport || viewport->get_camera() != p_camera) {
		return 0;
	}
	Control *container = Object::cast_to<Control>(viewport->get_parent());
	if (container && !container->is_visible_in_tree()) {
		return 0;
	}
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		// Prefer the editor's own views to cameras in the scene being edited.
		Node *edited = p_tree->get_edited_scene_root();
		if (edited && (edited == p_camera || edited->is_a_parent_of(p_camera))) {
			return 1;
		}
		return container ? 3 : 2;
	}
#endif
	if (viewport == p_tree->get_root()) {
		return 4;
	}
	return container ? 3 : 2;
}

void RTGIManager::_gather(Node *p_node, Map<World *, Found> &r_worlds) {
	Spatial *spatial = Object::cast_to<Spatial>(p_node);
	if (spatial && spatial->is_inside_world()) {
		World *world = spatial->get_world().ptr();
		Camera *camera = Object::cast_to<Camera>(spatial);
		if (world && camera) {
			r_worlds[world].cameras.push_back(camera);
		} else if (world && spatial->is_visible_in_tree()) {
			MeshInstance *mi = Object::cast_to<MeshInstance>(spatial);
			if (mi && mi->get_mesh().is_valid()) {
				r_worlds[world].meshes.push_back(mi);
			}
			Light *light = Object::cast_to<Light>(spatial);
			if (light) {
				r_worlds[world].lights.push_back(light);
			}
		}
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_gather(p_node->get_child(i), r_worlds);
	}
}

void RTGIManager::_scan(SceneTree *p_tree) {
	Map<World *, Found> worlds;
	_gather(p_tree->get_root(), worlds);

	for (Map<ObjectID, RTGIVolume *>::Element *E = volumes.front(); E; E = E->next()) {
		E->get()->seen = false;
	}

	for (Map<World *, Found>::Element *E = worlds.front(); E; E = E->next()) {
		Found &found = E->get();
		Camera *camera = nullptr;
		int best = 0;
		for (int i = 0; i < found.cameras.size(); i++) {
			int priority = _camera_priority(p_tree, found.cameras[i]);
			if (priority > best) {
				best = priority;
				camera = found.cameras[i];
			}
		}
		ObjectID world_id = E->key()->get_instance_id();
		if (!camera) {
			// Hidden for now (an editor tab change, say): keep what we have.
			if (volumes.has(world_id)) {
				volumes[world_id]->camera_id = 0;
				volumes[world_id]->seen = true;
			}
			continue;
		}
		Ref<Environment> env = _camera_environment(camera);
		if (env.is_null() || !env->is_rtgi_enabled()) {
			continue;
		}
		if (!volumes.has(world_id)) {
			volumes[world_id] = memnew(RTGIVolume);
		}
		RTGIVolume *volume = volumes[world_id];
		volume->seen = true;
		volume->camera_id = camera->get_instance_id();
		volume->set_environment(env);

		volume->prepare();

		Vector3 camera_pos = camera->get_camera_transform().origin;
		float range = env->get_rtgi_max_distance();

		// Only geometry within reach of the rays, nearest first in case the
		// triangle limit is hit.
		Vector3 anchor = volume->update_anchor(camera_pos);
		Vector<RTGIDistanceSort> near_meshes;
		for (int i = 0; i < found.meshes.size(); i++) {
			MeshInstance *mi = found.meshes[i];
			AABB box = mi->get_global_transform().xform(mi->get_aabb());
			Vector3 closest(CLAMP(anchor.x, box.position.x, box.position.x + box.size.x),
					CLAMP(anchor.y, box.position.y, box.position.y + box.size.y),
					CLAMP(anchor.z, box.position.z, box.position.z + box.size.z));
			float distance = anchor.distance_to(closest);
			if (distance <= range * 1.5) {
				RTGIDistanceSort s = { distance, i };
				near_meshes.push_back(s);
			}
		}
		near_meshes.sort();
		Vector<MeshInstance *> meshes;
		for (int i = 0; i < near_meshes.size(); i++) {
			meshes.push_back(found.meshes[near_meshes[i].index]);
		}
		volume->set_meshes(meshes, camera_pos);

		// Directional lights first, then whichever reach closest to the camera.
		Vector<RTGIDistanceSort> near_lights;
		for (int i = 0; i < found.lights.size(); i++) {
			Light *light = found.lights[i];
			float distance = -1e20;
			if (!Object::cast_to<DirectionalLight>(light)) {
				distance = camera_pos.distance_to(light->get_global_transform().origin) - light->get_param(Light::PARAM_RANGE);
				if (distance > range) {
					continue;
				}
			}
			RTGIDistanceSort s = { distance, i };
			near_lights.push_back(s);
		}
		near_lights.sort();
		volume->light_ids.clear();
		for (int i = 0; i < near_lights.size() && i < RTGIVolume::MAX_LIGHTS; i++) {
			volume->light_ids.push_back(found.lights[near_lights[i].index]->get_instance_id());
		}
		volume->update(camera, p_tree->get_root()->get_viewport_rid());
	}

	Vector<ObjectID> dead;
	for (Map<ObjectID, RTGIVolume *>::Element *E = volumes.front(); E; E = E->next()) {
		if (!E->get()->seen) {
			dead.push_back(E->key());
		}
	}
	for (int i = 0; i < dead.size(); i++) {
		memdelete(volumes[dead[i]]);
		volumes.erase(dead[i]);
	}
}

void RTGIManager::_idle_frame() {
	// Cost nothing in projects that do not use the feature.
	if (Environment::get_rtgi_enabled_count() == 0) {
		_clear();
		return;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (!tree || !tree->get_root() || !OS::get_singleton()->can_draw() ||
			OS::get_singleton()->get_current_video_driver() != OS::VIDEO_DRIVER_GLES3) {
		return;
	}
	bool scan = frame % SCAN_INTERVAL == 0;
	frame++;
	if (scan) {
		_scan(tree); // Also updates each volume it finds.
		return;
	}
	for (Map<ObjectID, RTGIVolume *>::Element *E = volumes.front(); E; E = E->next()) {
		RTGIVolume *volume = E->get();
		Camera *camera = Object::cast_to<Camera>(ObjectDB::get_instance(volume->camera_id));
		if (camera && camera->is_inside_tree() && volume->get_environment()->is_rtgi_enabled()) {
			volume->update(camera, tree->get_root()->get_viewport_rid());
		}
	}
}

void RTGIManager::_pre_draw() {
	// The SceneTree does not exist yet when modules load, so hook it up late.
	// Updating from the idle signal lets the editor redraw until converged.
	SceneTree *tree = SceneTree::get_singleton();
	if (!tree_connected && tree) {
		tree->connect("idle_frame", this, "_idle_frame");
		tree_connected = true;
		VisualServer::get_singleton()->disconnect("frame_pre_draw", this, "_pre_draw");
	}
}

void RTGIManager::_clear() {
	for (Map<ObjectID, RTGIVolume *>::Element *E = volumes.front(); E; E = E->next()) {
		memdelete(E->get());
	}
	volumes.clear();
	frame = 0;
}

void RTGIManager::start() {
	VisualServer::get_singleton()->connect("frame_pre_draw", this, "_pre_draw");
}

void RTGIManager::stop() {
	_clear();
}

void RTGIManager::_bind_methods() {
	ClassDB::bind_method(D_METHOD("_pre_draw"), &RTGIManager::_pre_draw);
	ClassDB::bind_method(D_METHOD("_idle_frame"), &RTGIManager::_idle_frame);
}

RTGIManager::RTGIManager() {
	frame = 0;
	tree_connected = false;
}
