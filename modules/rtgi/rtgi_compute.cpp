/**************************************************************************/
/*  rtgi_compute.cpp                                                      */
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

#include "rtgi_compute.h"

#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/print_string.h"
#include "core/project_settings.h"
#include "core/vector.h"
#include "servers/visual_server.h"

// Only the desktop GL platforms that load functions with glad can have 4.3.
#if defined(GLAD_ENABLED) && defined(OPENGL_ENABLED)
#define RTGI_COMPUTE_SUPPORTED
#include "rtgi_shaders.h"

#include <glad/glad.h>
#endif

RTGICompute::RTGICompute() {
	for (int i = 0; i < PASS_MAX; i++) {
		programs[i] = 0;
		formats[i] = 0;
	}
	atlas_ids[0] = atlas_ids[1] = cache_id = 0;
	cache_height = 0;
	failed = false;
}

#ifdef RTGI_COMPUTE_SUPPORTED

static bool _can_use() {
	OS *os = OS::get_singleton();
	return os->get_current_video_driver() == OS::VIDEO_DRIVER_GLES3 &&
			os->get_render_thread_mode() != OS::RENDER_SEPARATE_THREAD &&
			Thread::get_caller_id() == Thread::get_main_id() &&
			GLAD_GL_VERSION_4_3 &&
			bool(GLOBAL_GET("rendering/quality/driver/prefer_opengl_4_3")) &&
			bool(GLOBAL_GET("rendering/quality/rtgi/compute_shaders"));
}

// The pass shaders are written as canvas shaders. This turns one into GLSL, with
// fragment() as a function that main() calls once per texel.
static String _canvas_to_glsl(const String &p_code) {
	return p_code.replace("shader_type canvas_item;", "")
			.replace("render_mode blend_disabled, unshaded;", "")
			.replace("void fragment()", "void rtgi_fragment()");
}

// Probes stored in each row of the blend pass output are laid out as in RTGI_BLEND.
static const char *RTGI_BLEND_MAIN = R"(
layout(local_size_x = TILE, local_size_y = TILE) in;

shared vec4 ray_samples[256];
shared vec3 ray_dirs[256];

void main() {
	ivec2 tile = ivec2(gl_WorkGroupID.xy);
	ivec2 local = ivec2(gl_LocalInvocationID.xy);
	int cx = int(nx);
	int cz = int(nz);
	vec3 slot = vec3(float(tile.x % cx), float(tile.y), float(tile.x / cx));
	vec3 index = world_index(slot, origin_new);
	bool distance_part = TILE == 16;
	ivec2 px = tile * TILE + local + ivec2(0, cascade * int(ny) * 24 + (distance_part ? int(ny) * 8 : 0));
	if (!probe_active(index, spacing0 * pow(2.0, float(cascade)))) {
		imageStore(out_image, px, vec4(0.0));
		return;
	}
	// The whole group shares one probe, so its rays are read only once.
	int probe = tile.x + tile.y * cx * cz;
	for (int i = int(gl_LocalInvocationIndex); i < int(rays); i += TILE * TILE) {
		ray_samples[i] = texelFetch(ray_data, ivec2(i, probe), 0);
		ray_dirs[i] = ray_dir(i);
	}
	barrier();

	int inner = TILE - 2;
	ivec2 c = local - ivec2(1);
	// Border texels copy their octahedral neighbor so filtering wraps.
	bool bx = c.x < 0 || c.x >= inner;
	bool by = c.y < 0 || c.y >= inner;
	if (bx && by) {
		c = ivec2(c.x < 0 ? inner - 1 : 0, c.y < 0 ? inner - 1 : 0);
	} else if (bx) {
		c = ivec2(c.x < 0 ? 0 : inner - 1, inner - 1 - c.y);
	} else if (by) {
		c = ivec2(inner - 1 - c.x, c.y < 0 ? 0 : inner - 1);
	}
	vec3 n = oct_decode((vec2(c) + 0.5) / float(inner) * 2.0 - 1.0);
	vec3 sum = vec3(0.0);
	float total = 0.0;
	float sky_seen = 0.0;
	for (int i = 0; i < int(rays); i++) {
		float w = dot(n, ray_dirs[i]);
		// The distance lobe is narrow, so most rays can be skipped.
		if (w > (distance_part ? 0.8 : 0.0)) {
			vec4 s = ray_samples[i];
			if (distance_part) {
				w = pow(w, 50.0);
				float d = min(s.a, max_distance);
				sum += vec3(d, d * d, 0.0) * w;
			} else {
				sum += s.rgb * w;
				sky_seen += s.a > 5e4 ? w : 0.0; // A miss is stored as 6e4.
			}
			total += w;
		}
	}
	vec4 old = texelFetch(prev_atlas, px, 0);
	// History is only usable if this slot held the same probe before.
	bool keep = old.a > 0.5 && all(greaterThanEqual(index, origin_prev)) &&
			all(lessThan(index, origin_prev + vec3(nx, ny, nz)));
	vec3 fallback = distance_part ? vec3(max_distance, max_distance * max_distance, 0.0) : vec3(0.0);
	vec3 result = total > 1e-6 ? sum / total : (keep ? old.rgb : fallback);
	// Irradiance alpha is 1 + sky visibility. Above 0.5 also means valid.
	float open = total > 1e-6 ? sky_seen / total : (keep ? old.a - 1.0 : 0.0);
	float alpha = distance_part ? 1.0 : 1.0 + open;
	if (keep && blend < 1.0) {
		result = mix(old.rgb, result, blend);
		alpha = mix(old.a, alpha, blend);
	}
	imageStore(out_image, px, vec4(result, alpha));
}
)";

uint32_t RTGICompute::_get_program(int p_pass, uint32_t p_format) {
	if (programs[p_pass] && formats[p_pass] == p_format) {
		return programs[p_pass];
	}
	if (programs[p_pass]) {
		glDeleteProgram(programs[p_pass]);
		programs[p_pass] = 0;
	}

	String code = "#version 430\n";
	code += String("layout(binding = 0, ") + (p_format == GL_RGBA32F ? "rgba32f" : "rgba16f") + ") uniform restrict image2D out_image;\n";
	if (p_pass == PASS_CACHE || p_pass == PASS_TRACE) {
		code += "vec2 rtgi_fragcoord;\n"
				"vec4 rtgi_color;\n"
				"#define FRAGCOORD rtgi_fragcoord\n"
				"#define COLOR rtgi_color\n"
				// Keeps the value loaded in main().
				"#define discard return\n";
		code += _canvas_to_glsl(String(RTGI_COMMON) + RTGI_SCENE + (p_pass == PASS_CACHE ? RTGI_CACHE : RTGI_TRACE));
		code += "layout(local_size_x = 8, local_size_y = 8) in;\n"
				"uniform ivec2 area;\n" // Texels to process.
				"uniform int first_row;\n"
				"void main() {\n"
				"	ivec2 px = ivec2(gl_GlobalInvocationID.xy) + ivec2(0, first_row);\n"
				"	if (any(greaterThanEqual(ivec2(gl_GlobalInvocationID.xy), area))) {\n"
				"		return;\n"
				"	}\n"
				"	rtgi_fragcoord = vec2(px) + 0.5;\n";
		code += p_pass == PASS_CACHE ? "	rtgi_color = imageLoad(out_image, px);\n" : "";
		code += "	rtgi_fragment();\n"
				"	imageStore(out_image, px, rtgi_color);\n"
				"}\n";
	} else {
		code += p_pass == PASS_BLEND_IRRADIANCE ? "#define TILE 8\n" : "#define TILE 16\n";
		// RTGI_BLEND supplies the uniforms and oct_decode(); its fragment() is unused.
		code += "vec4 rtgi_color;\n#define FRAGCOORD gl_GlobalInvocationID\n#define COLOR rtgi_color\n";
		code += _canvas_to_glsl(String(RTGI_COMMON) + RTGI_BLEND);
		code += RTGI_BLEND_MAIN;
	}

	const CharString utf8 = code.utf8();
	const char *source = utf8.get_data();
	GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
	glShaderSource(shader, 1, &source, nullptr);
	glCompileShader(shader);
	GLuint program = glCreateProgram();
	glAttachShader(program, shader);
	glLinkProgram(program);
	GLint linked = GL_FALSE;
	glGetProgramiv(program, GL_LINK_STATUS, &linked);
	if (!linked) {
		char log[4096] = { 0 };
		glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
		if (!log[0]) {
			glGetProgramInfoLog(program, sizeof(log), nullptr, log);
		}
		WARN_PRINT(String("RTGI compute shader failed, drawing the passes instead: ") + log);
		glDeleteProgram(program);
		program = 0;
	}
	glDeleteShader(shader);
	programs[p_pass] = program;
	formats[p_pass] = p_format;
	return program;
}

static void _set_int(GLuint p_program, const char *p_name, int p_value) {
	glUniform1i(glGetUniformLocation(p_program, p_name), p_value);
}

static void _set_float(GLuint p_program, const char *p_name, float p_value) {
	glUniform1f(glGetUniformLocation(p_program, p_name), p_value);
}

static void _set_vector(GLuint p_program, const char *p_name, const Vector3 &p_value) {
	glUniform3f(glGetUniformLocation(p_program, p_name), p_value.x, p_value.y, p_value.z);
}

static void _zero_texture(GLuint p_texture, int p_width, int p_height) {
	Vector<float> zeros;
	zeros.resize(p_width * p_height * 4);
	memset(zeros.ptrw(), 0, zeros.size() * sizeof(float));
	glBindTexture(GL_TEXTURE_2D, p_texture);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p_width, p_height, GL_RGBA, GL_FLOAT, zeros.ptr());
}

bool RTGICompute::update(const Update &p_update) {
	if (failed || !_can_use()) {
		return false;
	}
	VisualServer *vs = VisualServer::get_singleton();
	const bool use_cache = p_update.cache_texels > 0;

	enum { UNIT_SCENE,
		UNIT_LIGHTS,
		UNIT_PREV,
		UNIT_PASS, // The cache for tracing, the rays for blending.
		UNITS };
	GLint previous_program = 0, previous_active = 0, previous_textures[UNITS];
	glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &previous_active);
	for (int i = 0; i < UNITS; i++) {
		glActiveTexture(GL_TEXTURE0 + i);
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_textures[i]);
	}

	const GLuint cache = vs->texture_get_texid(p_update.cache);
	const GLuint rays = vs->texture_get_texid(p_update.rays);
	const GLuint prev = vs->texture_get_texid(p_update.prev_atlas);
	const GLuint next = vs->texture_get_texid(p_update.next_atlas);
	const int atlas_width = vs->texture_get_width(p_update.next_atlas);
	const int atlas_height = vs->texture_get_height(p_update.next_atlas);
	const int height = vs->texture_get_height(p_update.cache);
	const int width = vs->texture_get_width(p_update.cache);

	// All outputs must be in a float format that images can write.
	GLint format = 0, other = 0;
	glActiveTexture(GL_TEXTURE0 + UNIT_PASS);
	glBindTexture(GL_TEXTURE_2D, next);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
	bool ok = format == GL_RGBA32F || format == GL_RGBA16F;
	const GLuint other_outputs[2] = { rays, cache };
	for (int i = 0; i < 2; i++) {
		glBindTexture(GL_TEXTURE_2D, other_outputs[i]);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &other);
		ok = ok && other == format;
	}
	GLuint pass_programs[PASS_MAX];
	for (int i = 0; ok && i < PASS_MAX; i++) {
		pass_programs[i] = _get_program(i, format);
		ok = pass_programs[i] != 0;
	}

	if (ok) {
		// The viewports never draw here, so clear new textures ourselves.
		if (atlas_ids[0] != prev && atlas_ids[1] != prev) {
			print_verbose("RTGI: updating probes with compute shaders.");
			_zero_texture(prev, atlas_width, atlas_height);
			_zero_texture(next, atlas_width, atlas_height);
			atlas_ids[0] = prev;
			atlas_ids[1] = next;
		}
		if (cache_id != cache || cache_height != height) {
			_zero_texture(cache, width, height);
			cache_id = cache;
			cache_height = height;
		}

		const GLuint textures[UNIT_PASS] = { vs->texture_get_texid(p_update.scene), vs->texture_get_texid(p_update.lights), prev };
		for (int i = 0; i < UNIT_PASS; i++) {
			glActiveTexture(GL_TEXTURE0 + i);
			glBindTexture(GL_TEXTURE_2D, textures[i]);
		}
		glActiveTexture(GL_TEXTURE0 + UNIT_PASS);

		static const char *origin_names[CASCADES] = { "origin0", "origin1", "origin2", "origin3" };
		const Basis &r = p_update.ray_rotation;
		const float rotation[16] = {
			r.elements[0][0], r.elements[1][0], r.elements[2][0], 0,
			r.elements[0][1], r.elements[1][1], r.elements[2][1], 0,
			r.elements[0][2], r.elements[1][2], r.elements[2][2], 0,
			0, 0, 0, 1
		};

		for (int pass = use_cache ? PASS_CACHE : PASS_TRACE; pass < PASS_MAX; pass++) {
			const GLuint program = pass_programs[pass];
			glUseProgram(program);
			// Uniforms a pass does not have are ignored.
			_set_int(program, "scene", UNIT_SCENE);
			_set_int(program, "lights", UNIT_LIGHTS);
			_set_int(program, "prev_atlas", UNIT_PREV);
			_set_int(program, "cache", UNIT_PASS);
			_set_int(program, "ray_data", UNIT_PASS);
			_set_float(program, "spacing0", p_update.spacing0);
			_set_float(program, "nx", p_update.nx);
			_set_float(program, "ny", p_update.ny);
			_set_float(program, "nz", p_update.nz);
			_set_float(program, "rays", p_update.ray_count);
			glUniformMatrix4fv(glGetUniformLocation(program, "ray_rotation"), 1, GL_FALSE, rotation);
			_set_int(program, "cascade", p_update.cascade);
			_set_vector(program, "origin_new", p_update.origin_new);
			_set_vector(program, "origin_prev", p_update.origin_prev);
			_set_vector(program, "cam_pos", p_update.cam_pos);
			_set_float(program, "range_max", p_update.range_max);
			_set_float(program, "max_distance", p_update.max_distance);
			_set_float(program, "blend", p_update.blend);
			_set_int(program, "light_count", p_update.light_count);
			_set_vector(program, "sky", p_update.sky);
			_set_float(program, "bounce", p_update.bounce);
			_set_float(program, "normal_bias", p_update.normal_bias);
			_set_float(program, "probe_visibility", p_update.probe_visibility ? 1 : 0);
			_set_int(program, "cascades", p_update.cascade_count);
			for (int i = 0; i < CASCADES; i++) {
				_set_vector(program, origin_names[i], p_update.origins[i]);
			}
			// The canvas shader declares the generation as a float.
			_set_float(program, "cache_generation", use_cache ? p_update.cache_generation : 0);
			_set_int(program, "owner_start", p_update.cache_owner_start);
			_set_int(program, "texel_count", p_update.cache_texels);
			_set_int(program, "phase", p_update.cache_phase);

			if (pass == PASS_CACHE) {
				// Only the rows holding the texels lit this time.
				int first = 0, end = p_update.cache_texels;
				if (p_update.cache_phase >= 0) {
					first = p_update.cache_phase * p_update.cache_per_update;
					end = MIN(end, first + p_update.cache_per_update);
				}
				const int first_row = first / width;
				const int rows = (end + width - 1) / width - first_row;
				glUniform2i(glGetUniformLocation(program, "area"), width, rows);
				_set_int(program, "first_row", first_row);
				glBindImageTexture(0, cache, 0, GL_FALSE, 0, GL_READ_WRITE, format);
				glDispatchCompute((width + 7) / 8, (rows + 7) / 8, 1);
			} else if (pass == PASS_TRACE) {
				const int probes = p_update.nx * p_update.ny * p_update.nz;
				glBindTexture(GL_TEXTURE_2D, cache);
				glUniform2i(glGetUniformLocation(program, "area"), p_update.ray_count, probes);
				_set_int(program, "first_row", 0);
				glBindImageTexture(0, rays, 0, GL_FALSE, 0, GL_WRITE_ONLY, format);
				glDispatchCompute((p_update.ray_count + 7) / 8, (probes + 7) / 8, 1);
			} else {
				if (pass == PASS_BLEND_IRRADIANCE) {
					// Cascades not being updated are carried over unchanged.
					const int block = p_update.ny * 24;
					for (int i = 0; i < p_update.cascade_count; i++) {
						if (i != p_update.cascade) {
							glCopyImageSubData(prev, GL_TEXTURE_2D, 0, 0, i * block, 0, next, GL_TEXTURE_2D, 0, 0, i * block, 0, atlas_width, block, 1);
						}
					}
				}
				glBindTexture(GL_TEXTURE_2D, rays);
				glBindImageTexture(0, next, 0, GL_FALSE, 0, GL_WRITE_ONLY, format);
				glDispatchCompute(p_update.nx * p_update.nz, p_update.ny, 1);
			}
			// The next pass, and later the scene shader, sample what was written.
			glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
		}
		glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
	} else {
		failed = true;
	}

	for (int i = 0; i < UNITS; i++) {
		glActiveTexture(GL_TEXTURE0 + i);
		glBindTexture(GL_TEXTURE_2D, previous_textures[i]);
	}
	glActiveTexture(previous_active);
	glUseProgram(previous_program);
	return ok;
}

void RTGICompute::clear() {
	atlas_ids[0] = atlas_ids[1] = cache_id = 0;
	cache_height = 0;
}

RTGICompute::~RTGICompute() {
	for (int i = 0; i < PASS_MAX; i++) {
		if (programs[i]) {
			glDeleteProgram(programs[i]);
		}
	}
}

#else

uint32_t RTGICompute::_get_program(int p_pass, uint32_t p_format) {
	return 0;
}

bool RTGICompute::update(const Update &p_update) {
	return false;
}

void RTGICompute::clear() {
}

RTGICompute::~RTGICompute() {
}

#endif // RTGI_COMPUTE_SUPPORTED
