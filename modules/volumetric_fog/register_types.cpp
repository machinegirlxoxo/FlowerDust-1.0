#include "register_types.h"

#include "core/class_db.h"
#include "volumetric_fog.h"

void register_volumetric_fog_types() {
	ClassDB::register_class<VolumetricFogRenderer>();
	ClassDB::register_class<VolumetricFogVolume>();
}

void unregister_volumetric_fog_types() {
}
