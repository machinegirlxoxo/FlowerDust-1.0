/**************************************************************************/
/*  rtgi_manager.h                                                        */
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

#ifndef RTGI_MANAGER_H
#define RTGI_MANAGER_H

#include "core/object.h"
#include "rtgi_volume.h"

class SceneTree;
class World;

// Runs ray traced GI for every World whose Environment enables it. There is
// nothing to add to a scene: this finds the camera, lights and geometry (MeshInstance, CSG,
// GridMap, MultiMeshInstance) itself.
class RTGIManager : public Object {
	GDCLASS(RTGIManager, Object);

	enum {
		SCAN_INTERVAL = 4,
	};

	struct Found {
		Vector<Camera *> cameras;
		Vector<RTGIMesh> meshes;
		Vector<Light *> lights;
	};

	Map<ObjectID, RTGIVolume *> volumes; // By World.
	uint64_t frame;
	bool tree_connected;

	void _gather(Node *p_node, Map<World *, Found> &r_worlds);
	void _scan(SceneTree *p_tree);
	void _clear();

	void _pre_draw();
	void _idle_frame();

protected:
	static void _bind_methods();

public:
	void start();
	void stop();

	RTGIManager();
};

#endif
