#ifndef GL_COMPUTE_H
#define GL_COMPUTE_H

#include "core/error_list.h"
#include "core/map.h"
#include "core/reference.h"
#include "scene/resources/texture.h"

class GLCompute : public Reference {
	GDCLASS(GLCompute, Reference);

	uint32_t program = 0;
	Map<int, uint32_t> buffers;
	Map<int, int> buffer_sizes;
	Map<int, Ref<Texture>> images;
	String error_log;

	bool _has_gl_context() const;
	bool _can_use() const;
	void _free_program();

protected:
	static void _bind_methods();

public:
	bool is_supported() const;
	Error compile(const String &p_source);
	String get_error_log() const;

	Error set_buffer(int p_binding, const PoolByteArray &p_data);
	PoolByteArray get_buffer(int p_binding) const;
	Error set_image(int p_binding, const Ref<Texture> &p_texture);
	Error set_uniform(const String &p_name, const Variant &p_value);
	Error dispatch(int p_x, int p_y, int p_z);

	~GLCompute();
};

#endif // GL_COMPUTE_H
