#include "register_types.h"

#include "core/class_db.h"
#include "rtgi_manager.h"

static RTGIManager *rtgi_manager = nullptr;

void register_rtgi_types() {
	ClassDB::register_virtual_class<RTGIManager>();
	rtgi_manager = memnew(RTGIManager);
	rtgi_manager->start();
}

void unregister_rtgi_types() {
	if (rtgi_manager) {
		rtgi_manager->stop();
		memdelete(rtgi_manager);
		rtgi_manager = nullptr;
	}
}
