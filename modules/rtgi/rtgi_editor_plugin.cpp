/**************************************************************************/
/*  rtgi_editor_plugin.cpp                                                */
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

#include "rtgi_editor_plugin.h"

#ifdef TOOLS_ENABLED

#include "core/io/resource_saver.h"
#include "core/os/file_access.h"
#include "core/project_settings.h"
#include "editor/editor_file_system.h"
#include "scene/3d/camera.h"
#include "scene/3d/light.h"
#include "scene/3d/mesh_instance.h"
#include "scene/3d/world_environment.h"
#include "scene/resources/packed_scene.h"
#include "scene/resources/primitive_meshes.h"

static const char *MENU_ITEM = "Create RTGI Test Scene";
static const char *SCENE_PATH = "res://rtgi_test_scene.tscn";

static void _add_child(Node *p_root, Spatial *p_node, const String &p_name, const Transform &p_transform) {
	p_node->set_name(p_name);
	p_node->set_transform(p_transform);
	p_root->add_child(p_node);
	p_node->set_owner(p_root); // Only owned nodes are saved.
}

static void _add_box(Node *p_root, const String &p_name, const Vector3 &p_size, const Color &p_color, const Transform &p_transform) {
	Ref<SpatialMaterial> material;
	material.instance();
	material->set_albedo(p_color);
	Ref<CubeMesh> cube;
	cube.instance();
	cube->set_size(p_size);
	cube->set_material(material);
	MeshInstance *mi = memnew(MeshInstance);
	mi->set_mesh(cube);
	_add_child(p_root, mi, p_name, p_transform);
}

static Spatial *_build_test_scene() {
	Spatial *root = memnew(Spatial);
	root->set_name("RTGITestScene");

	const Color white(0.73, 0.73, 0.73);
	_add_box(root, "Floor", Vector3(6.6, 0.3, 6.6), white, Transform(Basis(), Vector3(0, -0.15, 0)));
	_add_box(root, "Ceiling", Vector3(6.6, 0.3, 4.8), white, Transform(Basis(), Vector3(0, 4.15, -0.9)));
	_add_box(root, "Back", Vector3(6.6, 4.6, 0.3), white, Transform(Basis(), Vector3(0, 2, -3.15)));
	_add_box(root, "RedWall", Vector3(0.3, 4.6, 6.6), Color(0.9, 0.08, 0.05), Transform(Basis(), Vector3(-3.15, 2, 0)));
	_add_box(root, "GreenWall", Vector3(0.3, 4.6, 6.6), Color(0.08, 0.8, 0.1), Transform(Basis(), Vector3(3.15, 2, 0)));
	_add_box(root, "TallBox", Vector3(1.3, 2.2, 1.3), white, Transform(Basis(Vector3(0, 1, 0), Math::deg2rad(20.0)), Vector3(-1.2, 1.1, -1)));
	_add_box(root, "ShortBox", Vector3(1.2, 1.2, 1.2), white, Transform(Basis(Vector3(0, 1, 0), Math::deg2rad(-18.0)), Vector3(1.2, 0.6, 0.2)));

	DirectionalLight *sun = memnew(DirectionalLight);
	sun->set_shadow(true);
	sun->set_param(Light::PARAM_SHADOW_MAX_DISTANCE, 60);
	_add_child(root, sun, "Sun", Transform(Basis(0.951057, -0.243509, 0.19025, 0, 0.615661, 0.788011, -0.309017, -0.749443, 0.585529), Vector3()));

	Ref<Environment> env;
	env.instance();
	env->set_background(Environment::BG_COLOR);
	env->set_bg_color(Color(0.5, 0.65, 0.9));
	env->set_tonemapper(Environment::TONE_MAPPER_ACES_FITTED);
	env->set_tonemap_exposure(0.9);
	env->set_tonemap_white(1.5);
	env->set("rtgi_enabled", true);
	env->set("rtgi_full_distance", 14.0);
	env->set("rtgi_max_distance", 40.0);
	env->set("rtgi_probe_spacing", 1.5);
	WorldEnvironment *world_environment = memnew(WorldEnvironment);
	world_environment->set_environment(env);
	world_environment->set_name("WorldEnvironment");
	root->add_child(world_environment);
	world_environment->set_owner(root);

	Camera *camera = memnew(Camera);
	camera->set_perspective(50, camera->get_znear(), camera->get_zfar());
	_add_child(root, camera, "Camera", Transform(Basis(), Vector3(0, 2.1, 8.2)));
	camera->set("current", true);

	return root;
}

void RTGIEditorPlugin::_create_test_scene(const Variant &p_userdata) {
	// An existing file is only opened, so edits to it are never overwritten.
	if (!FileAccess::exists(SCENE_PATH)) {
		Spatial *root = _build_test_scene();
		Ref<PackedScene> scene;
		scene.instance();
		Error err = scene->pack(root);
		if (err == OK) {
			err = ResourceSaver::save(SCENE_PATH, scene);
		}
		memdelete(root);
		ERR_FAIL_COND_MSG(err != OK, "Could not save the RTGI test scene.");
		EditorFileSystem::get_singleton()->update_file(SCENE_PATH);
	}
	if (String(GLOBAL_GET("rendering/quality/driver/driver_name")) == "GLES2") {
		WARN_PRINT("Ray traced GI needs the GLES3 renderer (Project Settings > Rendering > Quality > Driver).");
	}
	get_editor_interface()->open_scene_from_path(SCENE_PATH);
}

void RTGIEditorPlugin::_notification(int p_what) {
	if (p_what == NOTIFICATION_ENTER_TREE) {
		add_tool_menu_item(MENU_ITEM, this, "_create_test_scene");
	} else if (p_what == NOTIFICATION_EXIT_TREE) {
		remove_tool_menu_item(MENU_ITEM);
	}
}

void RTGIEditorPlugin::_bind_methods() {
	ClassDB::bind_method(D_METHOD("_create_test_scene", "userdata"), &RTGIEditorPlugin::_create_test_scene);
}

#endif // TOOLS_ENABLED
