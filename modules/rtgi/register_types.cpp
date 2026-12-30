/**************************************************************************/
/*  register_types.cpp                                                    */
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
	GLOBAL_DEF("rendering/quality/rtgi/compute_shaders", true);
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
