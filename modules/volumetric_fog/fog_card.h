#ifndef VOLUMETRIC_FOG_CARD_H
#define VOLUMETRIC_FOG_CARD_H

#include "scene/3d/visual_instance.h"
#include "scene/resources/material.h"
#include "scene/resources/primitive_meshes.h"
#include "scene/resources/texture.h"

// A soft, animated sheet of fog placed by hand. It derives from
// GeometryInstance rather than MeshInstance, so the interior bake and RTGI do
// not treat it as a solid surface.
class FogCard : public GeometryInstance {
	GDCLASS(FogCard, GeometryInstance);

	Ref<QuadMesh> quad;
	Ref<ShaderMaterial> material;

	Vector2 size = Vector2(6, 3);
	Color color = Color(0.45, 0.5, 0.55);
	float density = 0.5;
	float emissive = 0.0;
	float light_response = 1.0;
	float softness = 1.0;
	float near_fade = 2.0;
	float noise_scale = 2.0;
	Vector2 wind = Vector2(0.03, 0.0);
	float distortion = 0.15;
	float normal_strength = 0.4;
	bool face_camera = true;
	Ref<Texture> alpha_texture;
	Ref<Texture> normal_texture;

	void _set_param(const StringName &p_name, const Variant &p_value) { material->set_shader_param(p_name, p_value); }

protected:
	static void _bind_methods();

public:
	void set_size(const Vector2 &p_size);
	Vector2 get_size() const { return size; }
	void set_color(const Color &p_value) { color = p_value; _set_param("color", p_value); }
	Color get_color() const { return color; }
	void set_density(float p_value) { density = p_value; _set_param("density", p_value); }
	float get_density() const { return density; }
	void set_emissive(float p_value) { emissive = p_value; _set_param("emissive", p_value); }
	float get_emissive() const { return emissive; }
	void set_light_response(float p_value) { light_response = p_value; _set_param("light_response", p_value); }
	float get_light_response() const { return light_response; }
	void set_softness(float p_value) { softness = p_value; _set_param("softness", p_value); }
	float get_softness() const { return softness; }
	void set_near_fade(float p_value) { near_fade = p_value; _set_param("near_fade", p_value); }
	float get_near_fade() const { return near_fade; }
	void set_noise_scale(float p_value) { noise_scale = p_value; _set_param("noise_scale", p_value); }
	float get_noise_scale() const { return noise_scale; }
	void set_wind(const Vector2 &p_value) { wind = p_value; _set_param("wind", p_value); }
	Vector2 get_wind() const { return wind; }
	void set_distortion(float p_value) { distortion = p_value; _set_param("distortion", p_value); }
	float get_distortion() const { return distortion; }
	void set_normal_strength(float p_value) { normal_strength = p_value; _set_param("normal_strength", p_value); }
	float get_normal_strength() const { return normal_strength; }
	void set_face_camera(bool p_value) { face_camera = p_value; _set_param("face_camera", p_value); }
	bool get_face_camera() const { return face_camera; }
	void set_alpha_texture(const Ref<Texture> &p_texture);
	Ref<Texture> get_alpha_texture() const { return alpha_texture; }
	void set_normal_texture(const Ref<Texture> &p_texture);
	Ref<Texture> get_normal_texture() const { return normal_texture; }

	virtual AABB get_aabb() const;
	virtual PoolVector<Face3> get_faces(uint32_t p_usage_flags) const { return PoolVector<Face3>(); }

	FogCard();
};

#endif // VOLUMETRIC_FOG_CARD_H
