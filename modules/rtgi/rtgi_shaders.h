/**************************************************************************/
/*  rtgi_shaders.h                                                        */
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

#ifndef RTGI_SHADERS_H
#define RTGI_SHADERS_H

static const char *RTGI_COMMON = R"(
shader_type canvas_item;
render_mode blend_disabled, unshaded;

uniform float spacing0;
uniform float nx;
uniform float ny;
uniform float nz;
uniform float rays; // Rays per probe for the cascade being updated.
uniform mat4 ray_rotation;
uniform int cascade; // The cascade being updated.
uniform vec3 origin_new;
uniform vec3 cam_pos;
uniform float range_max;

vec3 ray_dir(int i) {
	float z = 1.0 - (2.0 * float(i) + 1.0) / rays;
	float r = sqrt(max(0.0, 1.0 - z * z));
	float phi = float(i) * 2.39996323;
	return (ray_rotation * vec4(r * cos(phi), r * sin(phi), z, 0.0)).xyz;
}

vec2 sign_nz(vec2 v) {
	return vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
}

// Grid index, in the whole world, of the probe stored in an atlas slot.
vec3 world_index(vec3 slot, vec3 origin) {
	return origin + floor(mod(slot - origin + vec3(0.5), vec3(nx, ny, nz)));
}

// Probes beyond the ray tracing range trace nothing.
bool probe_active(vec3 index, float spacing) {
	return distance((index + vec3(0.5)) * spacing, cam_pos) <= range_max + 2.0 * spacing;
}
)";

static const char *RTGI_SCENE = R"(
uniform sampler2D scene;
uniform sampler2D lights;
uniform sampler2D prev_atlas;
uniform int light_count;
uniform vec3 sky;
uniform float bounce;
uniform float normal_bias;
uniform float probe_visibility;
uniform int cascades;
uniform vec3 origin0;
uniform vec3 origin1;
uniform vec3 origin2;
uniform vec3 origin3;

vec4 fetch(sampler2D t, int i) {
	return texelFetch(t, ivec2(i % 1024, i / 1024), 0);
}

vec4 scene_data(int i) {
	return fetch(scene, i);
}

// Walks the top level tree in world space, then each mesh's tree in its own
// space. Returns true on a hit, with the texels of the triangle and instance.
bool scene_trace(vec3 ro, vec3 rd, float tmax, float tmin, bool any_hit, bool shadow_only, out float t_hit, out int tri_hit, out int inst_hit) {
	vec4 header = scene_data(0);
	int top_count = int(header.x);
	int inst_start = int(header.y);
	int node_start = int(header.z);
	int tri_start = int(header.w);
	vec3 inv = 1.0 / (rd + vec3(1e-9));
	t_hit = tmax;
	tri_hit = -1;
	inst_hit = -1;
	int n = 0;
	while (n < top_count) {
		vec4 a = scene_data(1 + n * 2);
		vec4 b = scene_data(2 + n * 2);
		vec3 t0 = (a.xyz - ro) * inv;
		vec3 t1 = (b.xyz - ro) * inv;
		vec3 lo = min(t0, t1);
		vec3 hi = max(t0, t1);
		if (max(max(lo.x, lo.y), max(lo.z, 0.0)) > min(min(hi.x, hi.y), min(hi.z, t_hit))) {
			n = int(a.w);
			continue;
		}
		int leaf = int(b.w);
		if (leaf == 0) {
			n++;
			continue;
		}
		for (int i = 0; i < leaf % 8; i++) {
			int inst = inst_start + (leaf / 8 + i) * 4;
			vec4 r0 = scene_data(inst);
			vec4 r1 = scene_data(inst + 1);
			vec4 r2 = scene_data(inst + 2);
			vec4 info = scene_data(inst + 3);
			vec3 o = vec3(dot(r0.xyz, ro) + r0.w, dot(r1.xyz, ro) + r1.w, dot(r2.xyz, ro) + r2.w);
			vec3 d = vec3(dot(r0.xyz, rd), dot(r1.xyz, rd), dot(r2.xyz, rd));
			vec3 d_inv = 1.0 / (d + vec3(1e-9));
			int base_node = node_start + int(info.x);
			int count = int(info.y);
			int base_tri = tri_start + int(info.z);
			int m = 0;
			while (m < count) {
				vec4 c = scene_data(base_node + m * 2);
				vec4 e = scene_data(base_node + m * 2 + 1);
				vec3 u0 = (c.xyz - o) * d_inv;
				vec3 u1 = (e.xyz - o) * d_inv;
				vec3 near = min(u0, u1);
				vec3 far = max(u0, u1);
				if (max(max(near.x, near.y), max(near.z, 0.0)) > min(min(far.x, far.y), min(far.z, t_hit))) {
					m = int(c.w);
					continue;
				}
				int tris = int(e.w);
				if (tris == 0) {
					m++;
					continue;
				}
				for (int k = 0; k < tris % 8; k++) {
					int base = base_tri + (tris / 8 + k) * 6;
					vec3 e1 = scene_data(base + 1).xyz;
					vec3 e2 = scene_data(base + 2).xyz;
					vec3 p = cross(d, e2);
					float det = dot(e1, p);
					if (abs(det) < 1e-12) {
						continue;
					}
					vec3 s = o - scene_data(base).xyz;
					float u = dot(s, p) / det;
					vec3 cr = cross(s, e1);
					float v = dot(d, cr) / det;
					// The small tolerance stops rays slipping between triangles.
					if (u < -0.0001 || v < -0.0001 || u + v > 1.0001) {
						continue;
					}
					float t = dot(e2, cr) / det;
					// w is zero for geometry that casts no shadow.
					if (t > tmin && t < t_hit && (!shadow_only || scene_data(base + 3).w > 0.5)) {
						t_hit = t;
						tri_hit = base;
						inst_hit = inst;
						if (any_hit) {
							return true;
						}
					}
				}
				m = int(c.w);
			}
		}
		n = int(a.w);
	}
	return tri_hit >= 0;
}

// World space face normal (unnormalized length and winding kept).
vec3 scene_normal(int tri, int inst) {
	vec3 n = cross(scene_data(tri + 2).xyz, scene_data(tri + 1).xyz);
	return normalize(scene_data(inst).xyz * n.x + scene_data(inst + 1).xyz * n.y + scene_data(inst + 2).xyz * n.z);
}

// Albedo (slot 3) or emission (slot 4) of a triangle at a world position,
// read from its texture if it has one.
vec3 scene_material(int tri, int inst, vec3 pos, int slot) {
	vec4 a = scene_data(tri);
	vec4 b = scene_data(tri + 1);
	vec4 c = scene_data(tri + 2);
	vec4 value = scene_data(tri + slot);
	float tile = slot == 3 ? c.w : value.w;
	if (tile < 0.0) {
		return value.rgb;
	}
	vec4 p = vec4(pos, 1.0);
	vec3 local = vec3(dot(scene_data(inst), p), dot(scene_data(inst + 1), p), dot(scene_data(inst + 2), p)) - a.xyz;
	float d00 = dot(b.xyz, b.xyz);
	float d01 = dot(b.xyz, c.xyz);
	float d11 = dot(c.xyz, c.xyz);
	float d20 = dot(local, b.xyz);
	float d21 = dot(local, c.xyz);
	float denom = d00 * d11 - d01 * d01;
	float u = (d11 * d20 - d01 * d21) / denom;
	float v = (d00 * d21 - d01 * d20) / denom;
	vec4 uvs = scene_data(tri + 5);
	vec2 uv = uvs.xy * (1.0 - u - v) + uvs.zw * u + vec2(a.w, b.w) * v;
	// Bilinear filtering with repeat.
	vec2 t = fract(uv) * 64.0 - 0.5;
	ivec2 t0 = (ivec2(floor(t)) + 64) % 64;
	ivec2 t1 = (t0 + 1) % 64;
	vec2 f = fract(t);
	int first = int(tile);
	vec3 top = mix(scene_data(first + t0.y * 64 + t0.x).rgb, scene_data(first + t0.y * 64 + t1.x).rgb, f.x);
	vec3 bottom = mix(scene_data(first + t1.y * 64 + t0.x).rgb, scene_data(first + t1.y * 64 + t1.x).rgb, f.x);
	return mix(top, bottom, f.y);
}

vec3 direct_light(vec3 p, vec3 n) {
	vec3 sum = vec3(0.0);
	for (int i = 0; i < light_count; i++) {
		vec4 a = fetch(lights, i * 4);
		vec4 b = fetch(lights, i * 4 + 1);
		vec4 c = fetch(lights, i * 4 + 2);
		vec4 d = fetch(lights, i * 4 + 3);
		vec3 l;
		float dist = 1e6;
		float att = 1.0;
		if (a.w < 0.5) {
			l = b.xyz;
		} else {
			vec3 rel = a.xyz - p;
			dist = length(rel);
			if (dist >= b.w) {
				continue;
			}
			l = rel / max(dist, 1e-5);
			att = pow(max(1.0 - dist / b.w, 0.0), c.w);
			if (d.w > 0.5) {
				att *= att * (2.0 - att);
			}
			if (a.w > 1.5) {
				float scos = max(dot(-l, b.xyz), d.x);
				float rim = max(1e-4, (1.0 - scos) / (1.0 - d.x));
				float edge = 1.0 - pow(rim, d.y);
				att *= d.w > 0.5 ? edge * edge * (2.0 - edge) : edge;
			}
		}
		float ndl = dot(n, l);
		if (ndl <= 0.0 || att <= 0.0) {
			continue;
		}
		float t;
		int h, hi;
		if (d.z > 0.5 && scene_trace(p, l, dist - 0.01, 1e-4, true, false, t, h, hi)) {
			continue;
		}
		sum += c.rgb * ndl * att;
	}
	return sum;
}

vec2 oct_encode(vec3 n) {
	n /= abs(n.x) + abs(n.y) + abs(n.z);
	return n.z >= 0.0 ? n.xy : (vec2(1.0) - abs(n.yx)) * sign_nz(n.xy);
}

vec3 fetch_bilinear(sampler2D tex, ivec2 corner, vec2 uv) {
	vec2 f = fract(uv);
	ivec2 t = corner + ivec2(floor(uv));
	return mix(mix(texelFetch(tex, t, 0).rgb, texelFetch(tex, t + ivec2(1, 0), 0).rgb, f.x),
			mix(texelFetch(tex, t + ivec2(0, 1), 0).rgb, texelFetch(tex, t + ivec2(1, 1), 0).rgb, f.x), f.y);
}

// Indirect light from earlier frames, which gives multiple bounces. Only the
// finest cascade spends rays here; coarser ones rely on the stored distances.
vec3 previous_irradiance(vec3 p, vec3 n) {
	vec3 counts = vec3(nx, ny, nz);
	float spacing = spacing0;
	float scale = 1.0;
	for (int c = 0; c < cascades; c++) {
		vec3 origin = c == 0 ? origin0 : (c == 1 ? origin1 : (c == 2 ? origin2 : origin3));
		vec3 biased = p + n * normal_bias * scale;
		vec3 g = biased / spacing - vec3(0.5) - origin;
		if (all(greaterThan(g, vec3(-0.5))) && all(lessThan(g, counts - vec3(0.5)))) {
			vec3 cell = clamp(g, vec3(0.0), counts - vec3(1.0));
			vec3 base = min(floor(cell), counts - vec3(2.0));
			vec3 f = cell - base;
			int block_y = c * int(ny) * 24;
			vec2 uv = (oct_encode(n) * 0.5 + 0.5) * 6.0 + 0.5;
			vec3 sum = vec3(0.0);
			float total = 0.0;
			for (int i = 0; i < 8; i++) {
				vec3 o = vec3(float(i & 1), float((i >> 1) & 1), float((i >> 2) & 1));
				vec3 tri = mix(vec3(1.0) - f, f, o);
				float tri_weight = tri.x * tri.y * tri.z;
				if (tri_weight < 0.002) {
					continue;
				}
				vec3 index = origin + base + o;
				vec3 slot = floor(mod(index + vec3(0.5), counts));
				int tile_x = int(slot.x + slot.z * nx);
				ivec2 corner = ivec2(tile_x * 8, block_y + int(slot.y) * 8);
				if (texelFetch(prev_atlas, corner + ivec2(4), 0).a < 0.5) {
					continue;
				}
				vec3 probe = (index + vec3(0.5)) * spacing;
				vec3 d = probe - p;
				float len = length(d);
				float w = tri_weight * max(0.05, dot(d / max(len, 1e-4), n)) + 1e-5;
				if (c == 0 && probe_visibility > 0.5) {
					float hit_t;
					int hit, hit_inst;
					if (len > 0.02 && (dot(d / len, n) < -0.25 || scene_trace(p, d / len, len, 1e-4, true, false, hit_t, hit, hit_inst))) {
						continue;
					}
				} else {
					vec3 from_probe = biased - probe;
					float dist = max(length(from_probe), 1e-4);
					ivec2 moments_corner = ivec2(tile_x * 16, block_y + int(ny) * 8 + int(slot.y) * 16);
					vec2 m = fetch_bilinear(prev_atlas, moments_corner, (oct_encode(from_probe / dist) * 0.5 + 0.5) * 14.0 + 0.5).rg;
					if (dist > m.x) {
						float variance = abs(m.y - m.x * m.x);
						float over = dist - m.x;
						float cheb = variance / (variance + over * over);
						w *= max(cheb * cheb * cheb, 0.02);
					}
				}
				sum += fetch_bilinear(prev_atlas, corner, uv) * w;
				total += w;
			}
			if (total > 0.0) {
				return sum / total;
			}
		}
		spacing *= 2.0;
		scale *= 2.0;
	}
	return vec3(0.0);
}

// Light leaving a surface point.
vec3 surface_radiance(int tri, int inst, vec3 p, vec3 n) {
	vec3 albedo = scene_material(tri, inst, p, 3);
	vec3 emission = scene_material(tri, inst, p, 4);
	return emission + albedo * (direct_light(p, n) + previous_irradiance(p, n) * bounce);
}
)";

static const char *RTGI_TRACE = R"(
uniform sampler2D cache;
uniform float cache_generation; // 0 when the cache is off.

// Stored lighting at a hit. Alpha is 0 if there is none.
vec4 cached_radiance(int tri, int inst, vec3 pos) {
	vec4 info = scene_data(inst + 3);
	if (cache_generation < 0.5 || info.w < 0.0) {
		return vec4(0.0);
	}
	int first_tri = int(scene_data(0).w) + int(info.z);
	vec4 entry = scene_data(int(info.w) + (tri - first_tri) / 6);
	int res = int(entry.y);
	if (res == 0) {
		return vec4(0.0);
	}
	vec4 p = vec4(pos, 1.0);
	vec3 local = vec3(dot(scene_data(inst), p), dot(scene_data(inst + 1), p), dot(scene_data(inst + 2), p)) - scene_data(tri).xyz;
	vec3 e1 = scene_data(tri + 1).xyz;
	vec3 e2 = scene_data(tri + 2).xyz;
	float d00 = dot(e1, e1);
	float d01 = dot(e1, e2);
	float d11 = dot(e2, e2);
	float d20 = dot(local, e1);
	float d21 = dot(local, e2);
	float denom = d00 * d11 - d01 * d01;
	vec2 bary = vec2(d11 * d20 - d01 * d21, d00 * d21 - d01 * d20) / denom;
	vec2 t = clamp(bary * float(res) - 0.5, vec2(0.0), vec2(float(res - 1)));
	ivec2 t0 = ivec2(t);
	ivec2 t1 = min(t0 + 1, ivec2(res - 1));
	vec2 f = fract(t);
	ivec4 at = ivec4(t0.y * res + t0.x, t0.y * res + t1.x, t1.y * res + t0.x, t1.y * res + t1.x) + int(entry.x);
	vec4 a = texelFetch(cache, ivec2(at.x % 512, at.x / 512), 0);
	vec4 b = texelFetch(cache, ivec2(at.y % 512, at.y / 512), 0);
	vec4 c = texelFetch(cache, ivec2(at.z % 512, at.z / 512), 0);
	vec4 d = texelFetch(cache, ivec2(at.w % 512, at.w / 512), 0);
	// Alpha holds the layout the texel was lit for.
	if (any(notEqual(vec4(a.a, b.a, c.a, d.a), vec4(cache_generation)))) {
		return vec4(0.0);
	}
	return vec4(mix(mix(a.rgb, b.rgb, f.x), mix(c.rgb, d.rgb, f.x), f.y), 1.0);
}

void fragment() {
	int ray = int(FRAGCOORD.x);
	int probe = int(FRAGCOORD.y);
	int cx = int(nx);
	int cz = int(nz);
	float spacing = spacing0 * pow(2.0, float(cascade));
	vec3 slot = vec3(float(probe % cx), float(probe / (cx * cz)), float((probe / cx) % cz));
	vec3 index = world_index(slot, origin_new);
	COLOR = vec4(0.0);
	if (ray < int(rays) && probe_active(index, spacing)) {
		vec3 ro = (index + vec3(0.5)) * spacing;
		vec3 rd = ray_dir(ray);
		float t;
		int h, inst;
		if (!scene_trace(ro, rd, 1e5, 1e-4, false, false, t, h, inst)) {
			COLOR = vec4(sky, 6e4);
		} else {
			vec3 n = scene_normal(h, inst);
			if (dot(n, rd) > 0.0) {
				// Back face: the probe is probably inside geometry.
				COLOR = vec4(0.0, 0.0, 0.0, t * 0.2);
			} else {
				vec3 p = ro + rd * t + n * 0.01;
				vec4 stored = cached_radiance(h, inst, p);
				COLOR = vec4(stored.a > 0.5 ? stored.rgb : surface_radiance(h, inst, p, n), t);
			}
		}
	}
}
)";

static const char *RTGI_CACHE = R"(
uniform float cache_generation;
uniform int owner_start;
uniform int texel_count;
uniform int slices;
uniform int phase; // -1 lights everything.

void fragment() {
	ivec2 px = ivec2(FRAGCOORD.xy);
	int texel = px.y * 512 + px.x;
	// Texels not lit this time keep their value.
	if (texel >= texel_count || (phase >= 0 && texel / 16384 != phase)) {
		discard;
	}
	vec4 owner = scene_data(owner_start + texel);
	int capacity_end = 2 * int(scene_data(0).y) - 1;
	int remap = capacity_end + int(owner.y) * 4;
	int inst = int(scene_data(remap).x);
	if (inst < 0) {
		COLOR = vec4(0.0);
	} else {
		int tri = int(scene_data(0).w) + int(scene_data(inst + 3).z) + int(owner.x) * 6;
		vec4 local = vec4(scene_data(tri).xyz + scene_data(tri + 1).xyz * owner.z + scene_data(tri + 2).xyz * owner.w, 1.0);
		vec3 n = scene_normal(tri, inst);
		vec3 p = vec3(dot(scene_data(remap + 1), local), dot(scene_data(remap + 2), local), dot(scene_data(remap + 3), local)) + n * 0.01;
		COLOR = vec4(surface_radiance(tri, inst, p, n), cache_generation);
	}
}
)";

static const char *RTGI_BLEND = R"(
uniform sampler2D ray_data;
uniform sampler2D prev_atlas;
uniform float blend;
uniform float max_distance;
uniform vec3 origin_prev;

vec3 oct_decode(vec2 e) {
	vec3 v = vec3(e, 1.0 - abs(e.x) - abs(e.y));
	if (v.z < 0.0) {
		v.xy = (vec2(1.0) - abs(v.yx)) * sign_nz(v.xy);
	}
	return normalize(v);
}

void fragment() {
	ivec2 px = ivec2(FRAGCOORD.xy);
	int block = int(ny) * 24;
	if (px.y / block != cascade) {
		// Cascades not being updated are carried over unchanged.
		COLOR = texelFetch(prev_atlas, px, 0);
	} else {
		int y = px.y - cascade * block;
		int irr_h = int(ny) * 8;
		bool distance_part = y >= irr_h;
		int size = distance_part ? 16 : 8;
		ivec2 q = ivec2(px.x, distance_part ? y - irr_h : y);
		ivec2 tile = q / size;
		ivec2 local = q - tile * size;
		int cx = int(nx);
		int cz = int(nz);
		COLOR = vec4(0.0);
		if (tile.x < cx * cz && tile.y < int(ny)) {
			vec3 slot = vec3(float(tile.x % cx), float(tile.y), float(tile.x / cx));
			vec3 index = world_index(slot, origin_new);
			if (probe_active(index, spacing0 * pow(2.0, float(cascade)))) {
				int inner = size - 2;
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
				int probe = tile.x + tile.y * cx * cz;
				vec3 sum = vec3(0.0);
				float total = 0.0;
				float sky_seen = 0.0;
				for (int i = 0; i < int(rays); i++) {
					float w = dot(n, ray_dir(i));
					// The distance lobe is narrow, so most rays can be skipped.
					if (w > (distance_part ? 0.8 : 0.0)) {
						vec4 s = texelFetch(ray_data, ivec2(i, probe), 0);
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
				COLOR = vec4(result, alpha);
			}
		}
	}
}
)";

#endif
