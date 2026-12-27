/* clang-format off */
[vertex]

layout(location = 0) in highp vec4 vertex_attrib;
/* clang-format on */

void main() {
	gl_Position = vertex_attrib;
	gl_Position.z = 1.0;
}

/* clang-format off */
[fragment]

#define TWO_PI 6.283185307179586476925286766559

// Ground-truth ambient occlusion (GTAO): horizon search in several screen-space slices.
#ifdef SSAO_QUALITY_HIGH
#define SLICES 4
#define STEPS 8
#endif

#ifdef SSAO_QUALITY_LOW
#define SLICES 2
#define STEPS 4
#endif

#if !defined(SSAO_QUALITY_LOW) && !defined(SSAO_QUALITY_HIGH)
#define SLICES 3
#define STEPS 6
#endif

#define PI 3.14159265359
#define HALF_PI 1.57079632679
#define MAX_SCREEN_RADIUS 256.0

// If using depth mip levels, the log of the maximum pixel offset before we need to switch to a lower
// miplevel to maintain reasonable spatial locality in the cache
// If this number is too small (< 3), too many taps will land in the same pixel, and we'll get bad variance that manifests as flashing.
// If it is too high (> 5), we'll get bad performance because we're not using the MIP levels effectively
#define LOG_MAX_OFFSET (3)

// This must be less than or equal to the MAX_MIP_LEVEL defined in SSAO.cpp
#define MAX_MIP_LEVEL (4)

// This is the number of turns around the circle that the spiral pattern makes.  This should be prime to prevent
// taps from lining up.  This particular choice was tuned for NUM_SAMPLES == 9

/* clang-format on */

uniform sampler2D source_depth; //texunit:0
uniform highp usampler2D source_depth_mipmaps; //texunit:1
uniform sampler2D source_normal; //texunit:2

uniform ivec2 screen_size;
uniform float camera_z_far;
uniform float camera_z_near;

uniform float intensity;
uniform float radius;

#ifdef ENABLE_RADIUS2
uniform float intensity2;
uniform float radius2;
#endif

uniform float bias;
uniform float proj_scale;

layout(location = 0) out float visibility;

uniform vec4 proj_info;

vec3 reconstructCSPosition(vec2 S, float z) {
#ifdef USE_ORTHOGONAL_PROJECTION
	return vec3((S.xy * proj_info.xy + proj_info.zw), z);
#else
	return vec3((S.xy * proj_info.xy + proj_info.zw) * z, z);

#endif
}

vec3 getPosition(ivec2 ssP) {
	vec3 P;
	P.z = texelFetch(source_depth, ssP, 0).r;

	P.z = P.z * 2.0 - 1.0;
#ifdef USE_ORTHOGONAL_PROJECTION
	P.z = ((P.z + (camera_z_far + camera_z_near) / (camera_z_far - camera_z_near)) * (camera_z_far - camera_z_near)) / 2.0;
#else
	P.z = 2.0 * camera_z_near * camera_z_far / (camera_z_far + camera_z_near - P.z * (camera_z_far - camera_z_near));
#endif
	P.z = -P.z;

	// Offset to pixel center
	P = reconstructCSPosition(vec2(ssP) + vec2(0.5), P.z);
	return P;
}

/** Reconstructs screen-space unit normal from screen-space position */
vec3 reconstructCSFaceNormal(vec3 C) {
	return normalize(cross(dFdy(C), dFdx(C)));
}

/** Read the camera-space position of the point at screen-space pixel ssP + unitOffset * ssR.  Assumes length(unitOffset) == 1 */
vec3 getOffsetPosition(ivec2 ssC, vec2 unitOffset, float ssR) {
	// Derivation:
	//  mipLevel = floor(log(ssR / MAX_OFFSET));
	int mipLevel = clamp(int(floor(log2(ssR))) - LOG_MAX_OFFSET, 0, MAX_MIP_LEVEL);

	ivec2 ssP = ivec2(ssR * unitOffset) + ssC;

	vec3 P;

	// We need to divide by 2^mipLevel to read the appropriately scaled coordinate from a MIP-map.
	// Manually clamp to the texture size because texelFetch bypasses the texture unit
	ivec2 mipP = clamp(ssP >> mipLevel, ivec2(0), (screen_size >> mipLevel) - ivec2(1));

	if (mipLevel < 1) {
		//read from depth buffer
		P.z = texelFetch(source_depth, mipP, 0).r;
		P.z = P.z * 2.0 - 1.0;
#ifdef USE_ORTHOGONAL_PROJECTION
		P.z = ((P.z + (camera_z_far + camera_z_near) / (camera_z_far - camera_z_near)) * (camera_z_far - camera_z_near)) / 2.0;
#else
		P.z = 2.0 * camera_z_near * camera_z_far / (camera_z_far + camera_z_near - P.z * (camera_z_far - camera_z_near));
#endif
		P.z = -P.z;

	} else {
		//read from mipmaps
		uint d = texelFetch(source_depth_mipmaps, mipP, mipLevel - 1).r;
		P.z = -(float(d) / 65535.0) * camera_z_far;
	}

	// Offset to pixel center
	P = reconstructCSPosition(vec2(ssP) + vec2(0.5), P.z);

	return P;
}

// Face normal from whichever neighbor on each axis is closest in depth, so edges stay sharp.
vec3 reconstructNormal(ivec2 ssC, vec3 C) {
	ivec2 hi = screen_size - ivec2(1);
	vec3 r = getPosition(min(ssC + ivec2(1, 0), hi)) - C;
	vec3 l = C - getPosition(max(ssC - ivec2(1, 0), ivec2(0)));
	vec3 u = getPosition(min(ssC + ivec2(0, 1), hi)) - C;
	vec3 d = C - getPosition(max(ssC - ivec2(0, 1), ivec2(0)));
	vec3 dx = (ssC.x == 0 || (ssC.x < hi.x && abs(r.z) < abs(l.z))) ? r : l;
	vec3 dy = (ssC.y == 0 || (ssC.y < hi.y && abs(u.z) < abs(d.z))) ? u : d;
	return normalize(cross(dx, dy));
}

float computeAO(ivec2 ssC, vec3 C, vec3 N, vec3 V, float ssRadius, float p_radius, float strength) {
	ssRadius = min(ssRadius, MAX_SCREEN_RADIUS);
	if (ssRadius < 1.5) {
		return 1.0;
	}

	// 4x4 repeating pattern, which the blur removes
	float noiseAngle = float(((ssC.x + ssC.y) & 3) * 4 + (ssC.x & 3)) / 16.0;
	float noiseStep = float((ssC.y - ssC.x) & 3) / 4.0;

	float visible = 0.0;
	for (int i = 0; i < SLICES; i++) {
		float phi = (float(i) + noiseAngle) * PI / float(SLICES);
		vec2 omega = vec2(cos(phi), sin(phi));

		vec3 dir = reconstructCSPosition(vec2(ssC) + vec2(0.5) + omega, C.z) - reconstructCSPosition(vec2(ssC) + vec2(0.5), C.z);
		vec3 ortho = normalize(dir - V * dot(dir, V));
		vec3 axis = normalize(cross(ortho, V));
		vec3 projN = N - axis * dot(N, axis);
		float projLen = length(projN);
		float gamma = sign(dot(ortho, projN)) * acos(clamp(dot(projN, V) / max(projLen, 0.0001), -1.0, 1.0));

		// horizon cosines, starting at the surface tangent
		float low0 = cos(gamma + HALF_PI);
		float low1 = cos(gamma - HALF_PI);
		float h0 = low0;
		float h1 = low1;

		for (int j = 0; j < STEPS; j++) {
			float t = (float(j) + noiseStep) / float(STEPS);
			float ssR = max(t * t * ssRadius, float(j) + 1.0);

			for (int side = 0; side < 2; side++) {
				vec2 o = side == 0 ? omega : -omega;
				vec3 v = getOffsetPosition(ssC, o, ssR) - C;
				float len = length(v);
				if (len < 0.0001 || dot(v, N) < bias) {
					continue;
				}
				// fade out distant occluders to avoid halos
				float w = clamp((1.0 - len / p_radius) * 3.0, 0.0, 1.0);
				float c = dot(v / len, V);
				if (side == 0) {
					h0 = max(h0, mix(low0, c, w));
				} else {
					h1 = max(h1, mix(low1, c, w));
				}
			}
		}

		float a0 = gamma + min(acos(clamp(h0, -1.0, 1.0)) - gamma, HALF_PI);
		float a1 = gamma + max(-acos(clamp(h1, -1.0, 1.0)) - gamma, -HALF_PI);
		float arc0 = -cos(2.0 * a0 - gamma) + cos(gamma) + 2.0 * a0 * sin(gamma);
		float arc1 = -cos(2.0 * a1 - gamma) + cos(gamma) + 2.0 * a1 * sin(gamma);
		visible += projLen * 0.25 * (arc0 + arc1);
	}

	visible = clamp(visible / float(SLICES), 0.0, 1.0);
	return pow(visible, 2.2 * strength);
}

void main() {
	ivec2 ssC = ivec2(gl_FragCoord.xy);

	if (texelFetch(source_depth, ssC, 0).r >= 1.0) {
		visibility = 1.0; // sky
		return;
	}

	vec3 C = getPosition(ssC);
	vec3 N = reconstructNormal(ssC, C);

#ifdef USE_ORTHOGONAL_PROJECTION
	vec3 V = vec3(0.0, 0.0, 1.0);
	float scale = proj_scale;
#else
	vec3 V = normalize(-C);
	float scale = proj_scale / -C.z;
#endif
	scale = abs(scale);

	float A = computeAO(ssC, C, N, V, scale * radius, radius, intensity);

#ifdef ENABLE_RADIUS2
	A = min(A, computeAO(ssC, C, N, V, scale * radius2, radius2, intensity2));
#endif

	visibility = A;
}
