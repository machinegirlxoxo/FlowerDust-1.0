#ifndef RTGI_EDITOR_PLUGIN_H
#define RTGI_EDITOR_PLUGIN_H

#ifdef TOOLS_ENABLED

#include "editor/editor_plugin.h"

// Adds Project > Tools > Create RTGI Test Scene: a room with a red and a green
// wall and two boxes, saved in the project and opened.
class RTGIEditorPlugin : public EditorPlugin {
	GDCLASS(RTGIEditorPlugin, EditorPlugin);

	void _create_test_scene(const Variant &p_userdata);

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	virtual String get_name() const { return "RTGITestScene"; }

	RTGIEditorPlugin(EditorNode *p_node) {}
};

#endif // TOOLS_ENABLED

#endif
