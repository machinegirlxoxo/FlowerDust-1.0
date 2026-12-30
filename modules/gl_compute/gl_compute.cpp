/**************************************************************************/
/*  gl_compute.cpp                                                        */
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

#include "gl_compute.h"

#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/project_settings.h"
#include "servers/visual_server.h"

#include <glad/glad.h>

#include <vector>

bool GLCompute::_has_gl_context() const {
	return OS::get_singleton()->get_current_video_driver() == OS::VIDEO_DRIVER_GLES3 &&
			OS::get_singleton()->get_render_thread_mode() != OS::RENDER_SEPARATE_THREAD &&
			Thread::get_caller_id() == Thread::get_main_id() &&
			GLAD_GL_VERSION_4_3;
}

bool GLCompute::_can_use() const {
	return _has_gl_context() && bool(GLOBAL_GET("rendering/quality/driver/prefer_opengl_4_3"));
}

bool GLCompute::is_supported() const {
	return _can_use();
}

// Discards errors left over from earlier GL calls, so they aren't blamed on ours.
static void _clear_gl_errors() {
	for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {
	}
}

void GLCompute::_free_program() {
	if (program) {
		glDeleteProgram(program);
		program = 0;
	}
}

Error GLCompute::compile(const String &p_source) {
	ERR_FAIL_COND_V_MSG(!_can_use(), ERR_UNAVAILABLE, "Compute shaders require the GLES3 driver with an OpenGL 4.3 context, the main thread, and no separate render thread.");
	_free_program();
	error_log = String();

	CharString utf8 = p_source.utf8();
	const char *src = utf8.get_data();
	GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
	ERR_FAIL_COND_V(!shader, ERR_CANT_CREATE);
	glShaderSource(shader, 1, &src, nullptr);
	glCompileShader(shader);

	GLint ok = GL_FALSE;
	char log[4096] = { 0 };
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
		glDeleteShader(shader);
		error_log = String::utf8(log);
		return ERR_PARSE_ERROR;
	}

	program = glCreateProgram();
	if (!program) {
		glDeleteShader(shader);
		return ERR_CANT_CREATE;
	}
	glAttachShader(program, shader);
	glLinkProgram(program);
	glDeleteShader(shader);
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok) {
		glGetProgramInfoLog(program, sizeof(log), nullptr, log);
		_free_program();
		error_log = String::utf8(log);
		return ERR_CANT_CREATE;
	}
	return OK;
}

String GLCompute::get_error_log() const {
	return error_log;
}

Error GLCompute::set_buffer(int p_binding, const PoolByteArray &p_data) {
	ERR_FAIL_COND_V(!_can_use(), ERR_UNAVAILABLE);
	GLint max_bindings = 0;
	glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &max_bindings);
	ERR_FAIL_INDEX_V(p_binding, max_bindings, ERR_INVALID_PARAMETER);
	ERR_FAIL_COND_V(p_data.size() == 0, ERR_INVALID_PARAMETER);

	if (!buffers.has(p_binding)) {
		GLuint id = 0;
		glGenBuffers(1, &id);
		ERR_FAIL_COND_V(!id, ERR_CANT_CREATE);
		buffers[p_binding] = id;
	}

	GLint previous_buffer = 0;
	glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previous_buffer);
	PoolByteArray::Read r = p_data.read();
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[p_binding]);
	glBufferData(GL_SHADER_STORAGE_BUFFER, p_data.size(), r.ptr(), GL_DYNAMIC_COPY);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, previous_buffer);
	buffer_sizes[p_binding] = p_data.size();
	return OK;
}

PoolByteArray GLCompute::get_buffer(int p_binding) const {
	PoolByteArray out;
	ERR_FAIL_COND_V(!_can_use(), out);
	ERR_FAIL_COND_V(!buffers.has(p_binding) || !buffer_sizes.has(p_binding), out);
	out.resize(buffer_sizes[p_binding]);
	PoolByteArray::Write w = out.write();

	GLint previous_buffer = 0;
	glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previous_buffer);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[p_binding]);
	glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, out.size(), w.ptr());
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, previous_buffer);
	return out;
}

Error GLCompute::set_image(int p_binding, const Ref<Texture> &p_texture) {
	ERR_FAIL_COND_V(!_can_use(), ERR_UNAVAILABLE);
	GLint max_units = 0;
	glGetIntegerv(GL_MAX_IMAGE_UNITS, &max_units);
	ERR_FAIL_INDEX_V(p_binding, max_units, ERR_INVALID_PARAMETER);
	ERR_FAIL_COND_V(p_texture.is_null() || !p_texture->get_rid().is_valid(), ERR_INVALID_PARAMETER);
	ERR_FAIL_COND_V_MSG(VisualServer::get_singleton()->texture_get_type(p_texture->get_rid()) != VisualServer::TEXTURE_TYPE_2D, ERR_INVALID_PARAMETER, "Compute image bindings support only 2D textures.");
	images[p_binding] = p_texture;
	return OK;
}

Error GLCompute::set_uniform(const String &p_name, const Variant &p_value) {
	ERR_FAIL_COND_V(!_can_use(), ERR_UNAVAILABLE);
	ERR_FAIL_COND_V(!program, ERR_UNCONFIGURED);
	CharString name = p_name.utf8();
	GLint loc = glGetUniformLocation(program, name.get_data());
	ERR_FAIL_COND_V_MSG(loc < 0, ERR_DOES_NOT_EXIST, "No active uniform named '" + p_name + "'.");

	_clear_gl_errors();
	switch (p_value.get_type()) {
		case Variant::BOOL:
		case Variant::INT: {
			glProgramUniform1i(program, loc, int(p_value));
		} break;
		case Variant::REAL: {
			glProgramUniform1f(program, loc, float(p_value));
		} break;
		case Variant::VECTOR2: {
			Vector2 v = p_value;
			glProgramUniform2f(program, loc, v.x, v.y);
		} break;
		case Variant::VECTOR3: {
			Vector3 v = p_value;
			glProgramUniform3f(program, loc, v.x, v.y, v.z);
		} break;
		case Variant::COLOR: {
			Color c = p_value;
			glProgramUniform4f(program, loc, c.r, c.g, c.b, c.a);
		} break;
		default: {
			ERR_FAIL_V_MSG(ERR_INVALID_PARAMETER, "Uniform type not supported.");
		}
	}
	// GL ignores a value whose type doesn't match the uniform's declaration.
	ERR_FAIL_COND_V_MSG(glGetError() != GL_NO_ERROR, ERR_INVALID_PARAMETER, "Value type does not match uniform '" + p_name + "'.");
	return OK;
}

Error GLCompute::dispatch(int p_x, int p_y, int p_z) {
	ERR_FAIL_COND_V(!_can_use(), ERR_UNAVAILABLE);
	ERR_FAIL_COND_V(!program, ERR_UNCONFIGURED);
	const int groups[3] = { p_x, p_y, p_z };
	for (int i = 0; i < 3; i++) {
		GLint max_groups = 0;
		glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &max_groups);
		ERR_FAIL_COND_V(groups[i] < 1 || groups[i] > max_groups, ERR_INVALID_PARAMETER);
	}

	struct ImageDispatch {
		int binding;
		GLuint texture;
		GLint format;
	};
	std::vector<ImageDispatch> dispatch_images;
	GLint previous_texture = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
	for (Map<int, Ref<Texture>>::Element *E = images.front(); E; E = E->next()) {
		GLuint texture = VisualServer::get_singleton()->texture_get_texid(E->get()->get_rid());
		ERR_FAIL_COND_V(!texture, ERR_INVALID_DATA);
		GLint format = 0;
		glBindTexture(GL_TEXTURE_2D, texture);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
		glBindTexture(GL_TEXTURE_2D, previous_texture);
		const bool valid = format == GL_RGBA8 || format == GL_RGBA16F || format == GL_RGBA32F ||
				format == GL_R32F || format == GL_R8 || format == GL_RG8 || format == GL_RGB10_A2;
		ERR_FAIL_COND_V_MSG(!valid, ERR_INVALID_DATA, "Image textures must use a supported, uncompressed color format.");
		dispatch_images.push_back({ E->key(), texture, format });
	}

	struct SavedImageBinding {
		GLuint binding;
		GLint name;
		GLint level;
		GLint layered;
		GLint layer;
		GLint access;
		GLint format;
	};
	std::vector<SavedImageBinding> saved_images;
	for (const ImageDispatch &image : dispatch_images) {
		SavedImageBinding saved;
		saved.binding = image.binding;
		glGetIntegeri_v(GL_IMAGE_BINDING_NAME, image.binding, &saved.name);
		glGetIntegeri_v(GL_IMAGE_BINDING_LEVEL, image.binding, &saved.level);
		glGetIntegeri_v(GL_IMAGE_BINDING_LAYERED, image.binding, &saved.layered);
		glGetIntegeri_v(GL_IMAGE_BINDING_LAYER, image.binding, &saved.layer);
		glGetIntegeri_v(GL_IMAGE_BINDING_ACCESS, image.binding, &saved.access);
		glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT, image.binding, &saved.format);
		saved_images.push_back(saved);
	}

	struct SavedBufferBinding {
		GLuint binding;
		GLint buffer;
		GLint64 start;
		GLint64 size;
	};
	std::vector<SavedBufferBinding> saved_buffers;
	for (Map<int, uint32_t>::Element *E = buffers.front(); E; E = E->next()) {
		SavedBufferBinding saved;
		saved.binding = E->key();
		glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, E->key(), &saved.buffer);
		glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, E->key(), &saved.start);
		glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, E->key(), &saved.size);
		saved_buffers.push_back(saved);
	}

	GLint previous_program = 0;
	GLint previous_storage_buffer = 0;
	glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program);
	glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &previous_storage_buffer);

	_clear_gl_errors();
	for (const ImageDispatch &image : dispatch_images) {
		glBindImageTexture(image.binding, image.texture, 0, GL_FALSE, 0, GL_READ_WRITE, image.format);
	}
	for (Map<int, uint32_t>::Element *E = buffers.front(); E; E = E->next()) {
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, E->key(), E->get());
	}

	glUseProgram(program);
	glDispatchCompute(p_x, p_y, p_z);
	const GLenum gl_error = glGetError();
	glMemoryBarrier(GL_ALL_BARRIER_BITS);

	for (const SavedImageBinding &saved : saved_images) {
		if (saved.name) {
			glBindImageTexture(saved.binding, saved.name, saved.level, saved.layered, saved.layer, saved.access, saved.format);
		} else {
			glBindImageTexture(saved.binding, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R8);
		}
	}
	for (const SavedBufferBinding &saved : saved_buffers) {
		if (saved.buffer && saved.size > 0) {
			glBindBufferRange(GL_SHADER_STORAGE_BUFFER, saved.binding, saved.buffer, saved.start, saved.size);
		} else {
			glBindBufferBase(GL_SHADER_STORAGE_BUFFER, saved.binding, saved.buffer);
		}
	}
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, previous_storage_buffer);
	glBindTexture(GL_TEXTURE_2D, previous_texture);
	glUseProgram(previous_program);

	ERR_FAIL_COND_V_MSG(gl_error != GL_NO_ERROR, FAILED, "OpenGL rejected the compute dispatch.");
	return OK;
}

GLCompute::~GLCompute() {
	if (!_has_gl_context()) {
		return;
	}
	_free_program();
	for (Map<int, uint32_t>::Element *E = buffers.front(); E; E = E->next()) {
		GLuint id = E->get();
		glDeleteBuffers(1, &id);
	}
}

void GLCompute::_bind_methods() {
	ClassDB::bind_method(D_METHOD("is_supported"), &GLCompute::is_supported);
	ClassDB::bind_method(D_METHOD("compile", "source"), &GLCompute::compile);
	ClassDB::bind_method(D_METHOD("get_error_log"), &GLCompute::get_error_log);
	ClassDB::bind_method(D_METHOD("set_buffer", "binding", "data"), &GLCompute::set_buffer);
	ClassDB::bind_method(D_METHOD("get_buffer", "binding"), &GLCompute::get_buffer);
	ClassDB::bind_method(D_METHOD("set_image", "binding", "texture"), &GLCompute::set_image);
	ClassDB::bind_method(D_METHOD("set_uniform", "name", "value"), &GLCompute::set_uniform);
	ClassDB::bind_method(D_METHOD("dispatch", "x", "y", "z"), &GLCompute::dispatch);
}
