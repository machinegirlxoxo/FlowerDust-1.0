/**************************************************************************/
/*  gl_compute.h                                                          */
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
