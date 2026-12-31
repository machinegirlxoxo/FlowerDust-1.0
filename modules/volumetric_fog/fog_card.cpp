#include "fog_card.h"

#include "servers/visual_server.h"

static const char *FOG_CARD_SHADER = R"(
shader_type spatial;
render_mode blend_mix, depth_draw_never, cull_disabled, ambient_light_disabled, specular_disabled;

uniform vec4 color : hint_color;
uniform float density;
uniform float emissive;
uniform float light_response;
uniform float softness;
uniform float near_fade;
uniform float noise_scale;
uniform vec2 wind;
uniform float distortion;
uniform float normal_strength;
uniform bool face_camera;
uniform bool use_alpha_texture;
uniform bool use_normal_texture;
uniform sampler2D alpha_texture : hint_white;
uniform sampler2D normal_texture : hint_normal;

void vertex() {
	if (face_camera) {
		mat4 facing = mat4(CAMERA_MATRIX[0], CAMERA_MATRIX[1], CAMERA_MATRIX[2], WORLD_MATRIX[3]);
		facing[0] *= length(WORLD_MATRIX[0].xyz);
		facing[1] *= length(WORLD_MATRIX[1].xyz);
		facing[2] *= length(WORLD_MATRIX[2].xyz);
		MODELVIEW_MATRIX = INV_CAMERA_MATRIX * facing;
		NORMAL = vec3(0.0, 0.0, 1.0);
	}
}

float hash(vec2 p) {
	return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float value_noise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0)), f.x), f.y);
}

float fbm(vec2 p) {
	return value_noise(p) * 0.57 + value_noise(p * 2.03) * 0.29 + value_noise(p * 4.01) * 0.14;
}

float shape(vec2 uv) {
	if (use_alpha_texture) {
		return texture(alpha_texture, uv).r;
	}
	return smoothstep(0.25, 0.75, fbm(uv * noise_scale * 2.0));
}

void fragment() {
	// Two copies of the flow, half a cycle apart, hide each one's reset.
	vec2 flow = vec2(fbm(UV * noise_scale + TIME * 0.02), fbm(UV * noise_scale - TIME * 0.02 + 7.3)) - 0.5;
	float a = fract(TIME * 0.1);
	float b = fract(a + 0.5);
	float blend = abs(a * 2.0 - 1.0);
	vec2 moved = UV - wind * TIME;
	vec2 uv_a = moved + flow * distortion * a;
	vec2 uv_b = moved + flow * distortion * b;
	float n = mix(shape(uv_a), shape(uv_b), blend);

	vec3 normal;
	if (use_normal_texture) {
		normal = mix(texture(normal_texture, uv_a).xyz, texture(normal_texture, uv_b).xyz, blend) * 2.0 - 1.0;
	} else {
		float dx = shape(uv_a + vec2(0.03, 0.0)) - shape(uv_a);
		float dy = shape(uv_a + vec2(0.0, 0.03)) - shape(uv_a);
		normal = normalize(vec3(-dx * 3.0, -dy * 3.0, 1.0));
	}
	float shade = mix(1.0, 0.6 + 0.6 * max(dot(normalize(normal), normalize(vec3(-0.3, 0.7, 0.6))), 0.0), normal_strength);

	vec2 edge = smoothstep(vec2(0.0), vec2(0.3), UV) * smoothstep(vec2(0.0), vec2(0.3), 1.0 - UV);

	// Fade where the card meets geometry, near the camera and seen edge-on.
	float depth = textureLod(DEPTH_TEXTURE, SCREEN_UV, 0.0).r;
	vec4 behind = INV_PROJECTION_MATRIX * vec4(vec3(SCREEN_UV, depth) * 2.0 - 1.0, 1.0);
	behind.xyz /= behind.w;
	float soft = clamp((VERTEX.z - behind.z) / max(softness, 0.001), 0.0, 1.0);
	float near = clamp(-VERTEX.z / max(near_fade, 0.001), 0.0, 1.0);
	float facing = smoothstep(0.0, 0.3, abs(dot(normalize(NORMAL), normalize(VIEW))));

	// The base color does not depend on scene lights. Lamps add to it below.
	ALBEDO = color.rgb;
	EMISSION = color.rgb * (shade + emissive);
	ROUGHNESS = 1.0;
	SPECULAR = 0.0;
	ALPHA = clamp(n * edge.x * edge.y * soft * near * facing * density, 0.0, 1.0);
}

void light() {
	// Fog scatters light, so it is lit from both sides.
	float wrap = 0.35 + 0.65 * abs(dot(NORMAL, LIGHT));
	DIFFUSE_LIGHT += ALBEDO * LIGHT_COLOR * ATTENUATION * wrap * light_response / 3.14159;
}
)";

void FogCard::set_size(const Vector2 &p_size) {
	size = Vector2(MAX(p_size.x, 0.01), MAX(p_size.y, 0.01));
	quad->set_size(size);
	// The card may turn to any side, so cull it as a cube.
	const float half = size.length() * 0.5;
	quad->set_custom_aabb(AABB(Vector3(-half, -half, -half), Vector3(half, half, half) * 2.0));
	update_gizmo();
}

AABB FogCard::get_aabb() const {
	return quad->get_custom_aabb();
}

void FogCard::set_alpha_texture(const Ref<Texture> &p_texture) {
	alpha_texture = p_texture;
	_set_param("alpha_texture", p_texture);
	_set_param("use_alpha_texture", p_texture.is_valid());
}

void FogCard::set_normal_texture(const Ref<Texture> &p_texture) {
	normal_texture = p_texture;
	_set_param("normal_texture", p_texture);
	_set_param("use_normal_texture", p_texture.is_valid());
}

#define BIND_CARD_PROPERTY(m_type, m_name, m_hint, m_hint_string)                      \
	ClassDB::bind_method(D_METHOD("set_" #m_name, "value"), &FogCard::set_##m_name); \
	ClassDB::bind_method(D_METHOD("get_" #m_name), &FogCard::get_##m_name);          \
	ADD_PROPERTY(PropertyInfo(m_type, #m_name, m_hint, m_hint_string), "set_" #m_name, "get_" #m_name);

void FogCard::_bind_methods() {
	BIND_CARD_PROPERTY(Variant::VECTOR2, size, PROPERTY_HINT_NONE, "");
	BIND_CARD_PROPERTY(Variant::COLOR, color, PROPERTY_HINT_NONE, "");
	BIND_CARD_PROPERTY(Variant::REAL, density, PROPERTY_HINT_RANGE, "0,2,0.01");
	BIND_CARD_PROPERTY(Variant::REAL, emissive, PROPERTY_HINT_RANGE, "0,4,0.01,or_greater");
	BIND_CARD_PROPERTY(Variant::REAL, light_response, PROPERTY_HINT_RANGE, "0,4,0.01,or_greater");
	BIND_CARD_PROPERTY(Variant::REAL, softness, PROPERTY_HINT_RANGE, "0.01,8,0.01,or_greater");
	BIND_CARD_PROPERTY(Variant::REAL, near_fade, PROPERTY_HINT_RANGE, "0.01,10,0.01,or_greater");
	BIND_CARD_PROPERTY(Variant::REAL, noise_scale, PROPERTY_HINT_RANGE, "0.1,8,0.1");
	BIND_CARD_PROPERTY(Variant::VECTOR2, wind, PROPERTY_HINT_NONE, "");
	BIND_CARD_PROPERTY(Variant::REAL, distortion, PROPERTY_HINT_RANGE, "0,1,0.01");
	BIND_CARD_PROPERTY(Variant::REAL, normal_strength, PROPERTY_HINT_RANGE, "0,1,0.01");
	BIND_CARD_PROPERTY(Variant::BOOL, face_camera, PROPERTY_HINT_NONE, "");
	BIND_CARD_PROPERTY(Variant::OBJECT, alpha_texture, PROPERTY_HINT_RESOURCE_TYPE, "Texture");
	BIND_CARD_PROPERTY(Variant::OBJECT, normal_texture, PROPERTY_HINT_RESOURCE_TYPE, "Texture");
}

FogCard::FogCard() {
	Ref<Shader> shader;
	shader.instance();
	shader->set_code(FOG_CARD_SHADER);
	material.instance();
	material->set_shader(shader);
	// Above the volumetric fog, which would otherwise fog a card by the depth
	// of whatever is behind it.
	material->set_render_priority(Material::RENDER_PRIORITY_MAX);

	quad.instance();
	set_base(quad->get_rid());
	VisualServer::get_singleton()->instance_geometry_set_material_override(get_instance(), material->get_rid());
	set_cast_shadows_setting(SHADOW_CASTING_SETTING_OFF);

	set_size(size);
	set_color(color);
	set_density(density);
	set_emissive(emissive);
	set_light_response(light_response);
	set_softness(softness);
	set_near_fade(near_fade);
	set_noise_scale(noise_scale);
	set_wind(wind);
	set_distortion(distortion);
	set_normal_strength(normal_strength);
	set_face_camera(face_camera);
}
