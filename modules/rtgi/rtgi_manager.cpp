/**************************************************************************/
/*  rtgi_manager.cpp                                                      */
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

#include "rtgi_manager.h"

#include "core/engine.h"
#include "core/os/os.h"
#include "core/sort_array.h"
#include "modules/modules_enabled.gen.h"
#include "scene/gui/control.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/resources/world.h"
#include "servers/visual_server.h"

#ifdef MODULE_CSG_ENABLED
#include "modules/csg/csg_shape.h"
#endif
#ifdef MODULE_GRIDMAP_ENABLED
#include "modules/gridmap/grid_map.h"
#endif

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

static void _add_mesh(Vector<RTGIMesh> &r_meshes, Spatial *p_node, const Ref<Mesh> &p_mesh, const Transform &p_local = Transform(), int p_element = 0) {
	if (p_mesh.is_null()) {
		return;
	}
	RTGIMesh m;
	m.node = p_node;
	m.mesh = p_mesh;
	m.local = p_local;
	m.element = p_element;
	m.proxy = false;
	r_meshes.push_back(m);
}

// Everything under one node that rays can hit.
static void _add_geometry(Vector<RTGIMesh> &r_meshes, Spatial *p_node) {
	MeshInstance *mi = Object::cast_to<MeshInstance>(p_node);
	if (mi) {
		_add_mesh(r_meshes, mi, mi->get_mesh());
		return;
	}
	MultiMeshInstance *mmi = Object::cast_to<MultiMeshInstance>(p_node);
	if (mmi) {
		Ref<MultiMesh> mm = mmi->get_multimesh();
		if (mm.is_null() || mm->get_transform_format() != MultiMesh::TRANSFORM_3D) {
			return;
		}
		int count = mm->get_visible_instance_count();
		if (count < 0) {
			count = mm->get_instance_count();
		}
		Ref<Mesh> mesh = mm->get_mesh();
		for (int i = 0; i < count; i++) {
			_add_mesh(r_meshes, mmi, mesh, mm->get_instance_transform(i), i);
		}
		return;
	}
#ifdef MODULE_CSG_ENABLED
	CSGShape *csg = Object::cast_to<CSGShape>(p_node);
	if (csg) {
		// Child shapes are already part of their root's mesh.
		if (csg->is_root_shape()) {
			Array meshes = csg->get_meshes();
			if (meshes.size() == 2) {
				_add_mesh(r_meshes, csg, meshes[1]);
			}
		}
		return;
	}
#endif
#ifdef MODULE_GRIDMAP_ENABLED
	GridMap *grid = Object::cast_to<GridMap>(p_node);
	if (grid) {
		Array meshes = grid->get_meshes(); // Transform and mesh pairs.
		for (int i = 0; i + 1 < meshes.size(); i += 2) {
			_add_mesh(r_meshes, grid, meshes[i + 1], meshes[i], i / 2);
		}
	}
#endif
}

// Whether anything on the mesh glows. Small lamps light far more than their size
// suggests, so they are never skipped.
static bool _glows(const RTGIMesh &p_mesh) {
	GeometryInstance *gi = Object::cast_to<GeometryInstance>(p_mesh.node);
	MeshInstance *mi = Object::cast_to<MeshInstance>(p_mesh.node);
	for (int s = 0; s < p_mesh.mesh->get_surface_count(); s++) {
		Ref<SpatialMaterial> mat;
		if (gi) {
			mat = gi->get_material_override();
		}
		if (mat.is_null() && mi) {
			mat = mi->get_surface_material(s);
		}
		if (mat.is_null()) {
			mat = p_mesh.mesh->surface_get_material(s);
		}
		if (mat.is_valid() && mat->get_feature(SpatialMaterial::FEATURE_EMISSION)) {
			return true;
		}
	}
	return false;
}

void RTGIManager::_gather(Node *p_node, Map<World *, Found> &r_worlds) {
	Spatial *spatial = Object::cast_to<Spatial>(p_node);
	if (spatial && spatial->is_inside_world()) {
		World *world = spatial->get_world().ptr();
		Camera *camera = Object::cast_to<Camera>(spatial);
		if (world && camera) {
			r_worlds[world].cameras.push_back(camera);
		} else if (world && spatial->is_visible_in_tree()) {
			_add_geometry(r_worlds[world].meshes, spatial);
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
		float min_object_size = GLOBAL_GET("rendering/quality/rtgi/min_object_size");
		for (int i = 0; i < found.meshes.size(); i++) {
			const RTGIMesh &m = found.meshes[i];
			AABB box = m.get_global_transform().xform(m.mesh->get_aabb());
			Vector3 closest(CLAMP(anchor.x, box.position.x, box.position.x + box.size.x),
					CLAMP(anchor.y, box.position.y, box.position.y + box.size.y),
					CLAMP(anchor.z, box.position.z, box.position.z + box.size.z));
			float distance = anchor.distance_to(closest);
			// Far away small things barely change the light. GridMap cells are
			// kept, as walls are often built from small ones.
			float size = box.get_longest_axis_size();
			bool tiny = size < distance * min_object_size && !_glows(m);
#ifdef MODULE_GRIDMAP_ENABLED
			tiny = tiny && !Object::cast_to<GridMap>(m.node);
#endif
			if (distance <= range * 1.5 && !tiny) {
				RTGIDistanceSort s = { distance, i };
				near_meshes.push_back(s);
			}
		}
		near_meshes.sort();
		float proxy_size = RTGIQuality::get().proxy_object_size;
		Vector<RTGIMesh> meshes;
		for (int i = 0; i < near_meshes.size(); i++) {
			RTGIMesh mesh = found.meshes[near_meshes[i].index];
			// Things that look small from here only need their rough shape.
			// Lamps keep theirs, and so do GridMap walls.
			AABB box = mesh.get_global_transform().xform(mesh.mesh->get_aabb());
			mesh.proxy = box.get_longest_axis_size() < near_meshes[i].distance * proxy_size && !_glows(mesh);
#ifdef MODULE_GRIDMAP_ENABLED
			mesh.proxy = mesh.proxy && !Object::cast_to<GridMap>(mesh.node);
#endif
			meshes.push_back(mesh);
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
