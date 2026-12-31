#ifndef BAKED_LIGHT_MASS_H
#define BAKED_LIGHT_MASS_H

#include "scene/3d/baked_lightmap.h"
#include "scene/3d/reflection_probe.h"

// A BakedLightmap set up so lighting costs next to nothing in game: sun light,
// sun shadows and ray traced bounce light go into the lightmap, reflections are
// captured once when the scene starts, and RTGI is switched off.
class BakedLightMass : public BakedLightmap {
	GDCLASS(BakedLightMass, BakedLightmap);

	bool bake_reflections = true;
	bool disable_rtgi = true;

	void _prepare_lights(Node *p_node);
	void _setup_runtime();

protected:
	void _notification(int p_what);
	static void _bind_methods();
	virtual void _prepare_bake(Node *p_from_node) { _prepare_lights(p_from_node); }

public:
	void set_bake_reflections(bool p_enable) { bake_reflections = p_enable; }
	bool get_bake_reflections() const { return bake_reflections; }
	void set_disable_rtgi(bool p_disable) { disable_rtgi = p_disable; }
	bool get_disable_rtgi() const { return disable_rtgi; }

	BakedLightMass();
};

#endif // BAKED_LIGHT_MASS_H
