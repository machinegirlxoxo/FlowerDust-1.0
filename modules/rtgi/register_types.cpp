#include "register_types.h"

#include "core/class_db.h"
#include "core/project_settings.h"
#include "rtgi_manager.h"

#ifdef TOOLS_ENABLED
#include "rtgi_editor_plugin.h"
#endif

static RTGIManager *rtgi_manager = nullptr;

void register_rtgi_types() {
	ClassDB::register_virtual_class<RTGIManager>();
	GLOBAL_DEF("rendering/quality/rtgi/max_rays_per_probe", 256);
	GLOBAL_DEF("rendering/quality/rtgi/min_object_size", 0.02);
	GLOBAL_DEF("rendering/quality/rtgi/build_triangles_per_update", 20000);
	GLOBAL_DEF("rendering/quality/rtgi/cache_full_detail_distance", 16.0);
	GLOBAL_DEF("rendering/quality/rtgi/surface_cache_texels", 1 << 18);
	GLOBAL_DEF("rendering/quality/rtgi/proxy_object_size", 0.1);
	rtgi_manager = memnew(RTGIManager);
	rtgi_manager->start();
#ifdef TOOLS_ENABLED
	EditorPlugins::add_by_type<RTGIEditorPlugin>();
#endif
}

void unregister_rtgi_types() {
	if (rtgi_manager) {
		rtgi_manager->stop();
		memdelete(rtgi_manager);
		rtgi_manager = nullptr;
	}
}
