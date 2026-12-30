/**************************************************************************/
/*  rtgi_compute.h                                                        */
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

#ifndef RTGI_COMPUTE_H
#define RTGI_COMPUTE_H

#include "core/math/basis.h"
#include "core/math/vector3.h"
#include "core/rid.h"

// Runs the probe updates (surface cache, ray trace, blend) as OpenGL 4.3 compute
// shaders. They write the textures of the viewports that otherwise draw these
// passes, so everything that reads the results works the same either way.
class RTGICompute {
public:
	enum {
		CASCADES = 4, // RTGIVolume::MAX_CASCADES.
	};

	struct Update {
		// VisualServer textures.
		RID scene, lights, cache, rays, prev_atlas, next_atlas;

		float spacing0;
		int nx, ny, nz;
		int cascade, cascade_count, ray_count;
		Basis ray_rotation;
		Vector3 origin_new, origin_prev, cam_pos;
		Vector3 origins[CASCADES];
		float range_max, max_distance, blend;

		int light_count;
		Vector3 sky;
		float bounce, normal_bias;
		bool probe_visibility;

		// The surface cache is off when cache_texels is 0.
		int cache_texels, cache_generation, cache_owner_start, cache_phase, cache_per_update;
	};

private:
	enum {
		PASS_CACHE,
		PASS_TRACE,
		PASS_BLEND_IRRADIANCE,
		PASS_BLEND_DISTANCE,
		PASS_MAX,
	};

	uint32_t programs[PASS_MAX];
	uint32_t formats[PASS_MAX]; // Image format each program was built for.
	uint32_t atlas_ids[2], cache_id;
	int cache_height;
	bool failed;

	uint32_t _get_program(int p_pass, uint32_t p_format);

public:
	// Returns false if compute cannot be used, so the caller has to draw the
	// passes instead.
	bool update(const Update &p_update);
	// Call when the textures or the settings they were made for are freed.
	void clear();

	RTGICompute();
	~RTGICompute();
};

#endif // RTGI_COMPUTE_H
