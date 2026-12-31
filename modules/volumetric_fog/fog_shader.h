#ifndef VOLUMETRIC_FOG_SHADER_H
#define VOLUMETRIC_FOG_SHADER_H

static const char *VOLUMETRIC_FOG_SHADER = R"(
shader_type spatial;
render_mode unshaded, blend_mix, depth_draw_never, depth_test_disable, cull_disabled;

uniform sampler3D interior_map;
uniform sampler3D noise_map;
uniform sampler2D light_data;
uniform int light_count;
uniform vec3 grid_min;
uniform vec3 grid_size;
uniform sampler2D volume_data;
uniform int volume_count;
uniform vec4 fog_color : hint_color;
uniform vec4 sky_color : hint_color;
uniform float density;
uniform float base_height;
uniform float height_falloff;
uniform float max_distance;
uniform float wisp_amount;
uniform float wisp_scale;
uniform float wisp_height;
uniform vec3 wind;
uniform float light_scatter;
uniform int steps;
uniform float cover;
uniform sampler3D sun_map;
uniform bool sun_on;
uniform vec3 sun_dir;
uniform vec3 sun_color;

void vertex() {
	POSITION = vec4(VERTEX.xy, 0.0, 1.0);
}

float interior_at(vec3 world) {
	vec3 uvw = (world - grid_min) / grid_size;
	if (any(lessThan(uvw, vec3(0.0))) || any(greaterThan(uvw, vec3(1.0)))) {
		return 0.0;
	}
	return smoothstep(0.2, 0.45, textureLod(interior_map, uvw, 0.0).r);
}

float density_at(vec3 p, float t) {
	float h = max(p.y - base_height, 0.0);
	float d = density * exp(-h * height_falloff);
	vec3 q = (p - wind * t) / wisp_scale;
	float n = textureLod(noise_map, q * 0.125, 0.0).r * 0.67 + textureLod(noise_map, q * 0.37 + vec3(0.0, t * 0.01, 0.0), 0.0).r * 0.33;
	// Averaged noise is flat, so stretch it to get distinct wisps.
	n = clamp((n - 0.5) * 2.5 + 0.5, 0.0, 1.0);
	float banks = smoothstep(0.42, 0.72, n) * exp(-h / max(wisp_height, 0.01));
	return d * mix(1.0, 0.45 + n * 1.1, clamp(wisp_amount, 0.0, 1.0)) + density * wisp_amount * 3.0 * banks;
}

// Adds the hand placed volumes at p. Returns their density, and accumulates
// their color weighted by density.
float volumes_at(vec3 p, float inside, inout vec3 color) {
	float total = 0.0;
	for (int i = 0; i < volume_count; i++) {
		vec4 r0 = texelFetch(volume_data, ivec2(0, i), 0);
		vec4 r1 = texelFetch(volume_data, ivec2(1, i), 0);
		vec4 r2 = texelFetch(volume_data, ivec2(2, i), 0);
		vec4 ext = texelFetch(volume_data, ivec2(3, i), 0);
		vec4 col = texelFetch(volume_data, ivec2(4, i), 0);
		vec4 opt = texelFetch(volume_data, ivec2(5, i), 0);
		vec3 q = vec3(dot(r0.xyz, p) + r0.w, dot(r1.xyz, p) + r1.w, dot(r2.xyz, p) + r2.w);
		vec3 edge = (vec3(1.0) - abs(q) / ext.xyz) / max(opt.x, 0.001);
		float fade = clamp(min(edge.x, min(edge.y, edge.z)), 0.0, 1.0);
		float d = ext.w * fade * (opt.y > 0.5 ? 1.0 : 1.0 - inside);
		total += d;
		color += col.rgb * d;
	}
	return total;
}

// 1.0 where the sun reaches. Everything outside the grid is in the open.
float sun_at(vec3 world) {
	vec3 uvw = (world - grid_min) / grid_size;
	if (any(lessThan(uvw, vec3(0.0))) || any(greaterThan(uvw, vec3(1.0)))) {
		return 1.0;
	}
	return textureLod(sun_map, uvw, 0.0).r;
}

vec3 lights_at(vec3 p) {
	vec3 sum = vec3(0.0);
	for (int i = 0; i < light_count; i++) {
		vec4 pos_range = texelFetch(light_data, ivec2(0, i), 0);
		vec3 to_p = p - pos_range.xyz;
		float dist = length(to_p);
		if (dist >= pos_range.w) {
			continue;
		}
		vec4 color = texelFetch(light_data, ivec2(1, i), 0);
		vec4 dir_cos = texelFetch(light_data, ivec2(2, i), 0);
		float fade = 1.0 - dist / pos_range.w;
		float att = fade * fade / (1.0 + dist * dist * 0.25);
		if (dir_cos.w > -1.0) {
			float c = dot(to_p / max(dist, 0.001), dir_cos.xyz);
			att *= smoothstep(dir_cos.w, mix(dir_cos.w, 1.0, 0.4), c);
		}
		sum += color.rgb * att;
	}
	return sum;
}

void fragment() {
	float depth = textureLod(DEPTH_TEXTURE, SCREEN_UV, 0.0).r;
	vec4 view = INV_PROJECTION_MATRIX * vec4(vec3(SCREEN_UV, depth) * 2.0 - 1.0, 1.0);
	view.xyz /= view.w;
	vec3 origin = CAMERA_MATRIX[3].xyz;
	vec3 target = (CAMERA_MATRIX * vec4(view.xyz, 1.0)).xyz;
	float len = length(target - origin);
	vec3 dir = (target - origin) / max(len, 0.0001);
	len = depth >= 0.99999 ? max_distance : min(len, max_distance);

	float jitter = fract(52.9829189 * fract(dot(FRAGCOORD.xy, vec2(0.06711056, 0.00583715))));
	vec3 base_color = mix(fog_color.rgb, sky_color.rgb, smoothstep(0.0, 0.5, dir.y));
	vec3 scattered = vec3(0.0);
	float transmittance = 1.0;
	// Brightest when looking toward the sun.
	float g = 0.6;
	float phase = (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * dot(dir, sun_dir), 1.5);
	vec3 sun_light = sun_color * (0.05 + 0.15 * phase);
	float previous = 0.0;
	for (int i = 0; i < steps; i++) {
		// Shorter steps near the camera, where detail shows.
		float edge = float(i + 1) / float(steps);
		float next = len * edge * edge;
		float step_len = next - previous;
		vec3 p = origin + dir * (previous + step_len * jitter);
		previous = next;
		float inside = interior_at(p);
		float global_d = density > 0.0 ? density_at(p, TIME) * (1.0 - inside) : 0.0;
		vec3 color = base_color * global_d;
		float d = global_d + volumes_at(p, inside, color);
		float sun = sun_on ? sun_at(p) : 0.0;
		// Indoors there is no fog, but sunlit air still shows as a shaft.
		float shaft = sun_on && density > 0.0 ? density_at(p, TIME) * inside * sun : 0.0;
		d += shaft;
		if (d <= 0.00001) {
			continue;
		}
		float absorbed = 1.0 - exp(-d * step_len);
		scattered += transmittance * absorbed * (color / d + lights_at(p) * light_scatter + sun_light * sun);
		transmittance *= 1.0 - absorbed;
		if (transmittance < 0.005) {
			break;
		}
	}
	float alpha = 1.0 - transmittance;
	if (alpha <= 0.0001) {
		discard;
	}
	vec3 fog = scattered / alpha;
	// Where there is fog, nothing behind it may look darker than the fog, so
	// dark shapes do not cut through it even when it is thin. This adds light
	// to the dark pixels and keeps the normal blend for the rest.
	vec3 behind = textureLod(SCREEN_TEXTURE, SCREEN_UV, 0.0).rgb;
	vec3 lift = max(fog - behind, vec3(0.0)) * clamp(alpha * cover, 0.0, 1.0);
	alpha = max(alpha, 0.001);
	ALBEDO = fog + lift * (1.0 - alpha) / alpha;
	ALPHA = alpha;
}
)";

#endif // VOLUMETRIC_FOG_SHADER_H
