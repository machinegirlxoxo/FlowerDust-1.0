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
