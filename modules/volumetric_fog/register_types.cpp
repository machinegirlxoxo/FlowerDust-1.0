#include "register_types.h"

#include "core/class_db.h"
#include "fog_card.h"
#include "volumetric_fog.h"

void register_volumetric_fog_types() {
	ClassDB::register_class<VolumetricFogRenderer>();
	ClassDB::register_class<VolumetricFogVolume>();
	ClassDB::register_class<FogCard>();
}

void unregister_volumetric_fog_types() {
}
