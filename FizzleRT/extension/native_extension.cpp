#include "native_extension.h"

#include "../core/class_db.h"
#include "../core/engine.h"
#include "../core/string_utils.h"
#include "../io/io_manager.h"
#include "../project/fs.h"

#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#define FZ_VERSION_STRING "FizzleRT 1.1.0"

// ------------------------------------------------------------------ .fzext files

void NativeExtensionConfig::get_features(std::vector<String> &r_tags) {
	r_tags.push_back("windows");
	r_tags.push_back(sizeof(void *) == 8 ? "x86_64" : "x86_32");
#ifdef _DEBUG
	r_tags.push_back("debug");
#else
	r_tags.push_back("release");
#endif
}

// A value: "quoted text" or ["a", "b"]. Returns false if it is neither.
static bool _parse_ini_value(const String &p_value, std::vector<String> &r_items, bool &r_is_list) {
	String v = str_strip_edges(p_value);
	r_items.clear();
	r_is_list = false;
	if (!v.empty() && v[0] == '[') {
		if (v[v.size() - 1] != ']') {
			return false;
		}
		r_is_list = true;
		v = v.substr(1, v.size() - 2);
		std::vector<String> parts = str_split(v, ",", false);
		for (size_t i = 0; i < parts.size(); i++) {
			std::vector<String> one;
			bool list;
			if (str_strip_edges(parts[i]).empty()) {
				continue;
			}
			if (!_parse_ini_value(parts[i], one, list) || list) {
				return false;
			}
			r_items.push_back(one[0]);
		}
		return true;
	}
	if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v[v.size() - 1] == v[0]) {
		r_items.push_back(v.substr(1, v.size() - 2));
		return true;
	}
	if (v.empty()) {
		return false;
	}
	r_items.push_back(v); // Bare words (numbers, true/false) are taken as written.
	return true;
}

// How well a [libraries] key's tags fit this build: -1 if one does not apply, else how many do.
static int _match_tags(const String &p_key, const std::vector<String> &p_features) {
	std::vector<String> tags = str_split(p_key, ".", false);
	for (size_t i = 0; i < tags.size(); i++) {
		bool found = false;
		for (size_t j = 0; j < p_features.size(); j++) {
			if (p_features[j] == tags[i]) {
				found = true;
				break;
			}
		}
		if (!found) {
			return -1;
		}
	}
	return (int)tags.size();
}

Error NativeExtensionConfig::parse(const String &p_text, String &r_message) {
	std::vector<String> features;
	get_features(features);
	std::vector<String> lines = str_split(str_replace(p_text, "\r", ""), "\n");
	String section;
	int best_library = -1, best_dependencies = -1;
	for (size_t i = 0; i < lines.size(); i++) {
		String line = str_strip_edges(lines[i]);
		if (line.empty() || line[0] == ';' || line[0] == '#') {
			continue;
		}
		if (line[0] == '[') {
			if (line[line.size() - 1] != ']') {
				r_message = "line " + itos((int64_t)i + 1) + ": unclosed section name";
				return ERR_PARSE_ERROR;
			}
			section = str_strip_edges(line.substr(1, line.size() - 2));
			continue;
		}
		size_t eq = line.find('=');
		if (eq == String::npos) {
			r_message = "line " + itos((int64_t)i + 1) + ": expected key = value";
			return ERR_PARSE_ERROR;
		}
		String key = str_strip_edges(line.substr(0, eq));
		std::vector<String> items;
		bool is_list;
		if (!_parse_ini_value(line.substr(eq + 1), items, is_list)) {
			r_message = "line " + itos((int64_t)i + 1) + ": bad value for '" + key + "'";
			return ERR_PARSE_ERROR;
		}
		if (section == "configuration") {
			if (key == "entry_symbol" && !items.empty()) {
				entry_symbol = items[0];
			} else if (key == "compatibility_minimum" && !items.empty()) {
				compatibility_minimum = items[0];
			}
		} else if (section == "libraries" && !is_list && !items.empty()) {
			int score = _match_tags(key, features);
			if (score > best_library) {
				best_library = score;
				library = items[0];
			}
		} else if (section == "dependencies") {
			int score = _match_tags(key, features);
			if (score > best_dependencies) {
				best_dependencies = score;
				dependencies = items;
			}
		}
	}
	if (entry_symbol.empty()) {
		r_message = "[configuration] has no entry_symbol";
		return ERR_PARSE_ERROR;
	}
	return OK;
}

// Is "1.0" (major.minor[.patch]) at most this engine's interface version?
static bool _is_compatible(const String &p_minimum) {
	if (p_minimum.empty()) {
		return true;
	}
	std::vector<String> parts = str_split(p_minimum, ".", false);
	int64_t want[3] = { 0, 0, 0 };
	for (size_t i = 0; i < parts.size() && i < 3; i++) {
		want[i] = str_to_int(parts[i]);
	}
	int64_t have[3] = { FZ_EXTENSION_API_VERSION_MAJOR, FZ_EXTENSION_API_VERSION_MINOR, FZ_EXTENSION_API_VERSION_PATCH };
	for (int i = 0; i < 3; i++) {
		if (want[i] != have[i]) {
			return want[i] < have[i];
		}
	}
	return true;
}

// A library path from a .fzext, relative to the folder (or URL folder) the .fzext is in.
// "res://" also means that folder; a full URL or absolute path stays as it is.
static String _resolve_location(const String &p_base_dir, const String &p_path) {
	String path = p_path;
	if (str_begins_with(path, "res://")) {
		path = path.substr(6);
	}
	if (path.find("://") != String::npos || path.find(':') == 1 || str_begins_with(path, "/") || str_begins_with(path, "\\")) {
		return path;
	}
	size_t scheme = p_base_dir.find("://");
	if (scheme != String::npos) {
		String root = p_base_dir.substr(0, scheme + 3);
		String rest = p_base_dir.substr(scheme + 3);
		String joined = rest.empty() ? path : rest + "/" + path;
		return root + path_simplify(joined);
	}
	return path_simplify(path_join(p_base_dir, path));
}

static String _url_base_dir(const String &p_url) {
	size_t slash = p_url.rfind('/');
	size_t scheme = p_url.find("://");
	if (scheme != String::npos && (slash == String::npos || slash < scheme + 3)) {
		return p_url.substr(0, scheme + 3);
	}
	return slash == String::npos ? String() : p_url.substr(0, slash);
}

// ------------------------------------------------------------------ extension classes

class NativeExtension::ClassData : public ObjectExtension {
public:
	NativeExtension *library;
	FZClassCreationInfo info;

	virtual void *create_instance(Object *p_object) {
		return info.create_instance_func ? info.create_instance_func(info.class_userdata, p_object) : NULL;
	}
	virtual void free_instance(void *p_instance) {
		if (info.free_instance_func) {
			info.free_instance_func(info.class_userdata, p_instance);
		}
	}
	virtual void notification(void *p_instance, int p_what, bool p_reversed) {
		if (info.notification_func) {
			info.notification_func(p_instance, p_what, p_reversed ? 1 : 0);
		}
	}
	virtual bool to_string(void *p_instance, String &r_string) {
		if (!info.to_string_func) {
			return false;
		}
		Variant s;
		if (!info.to_string_func(p_instance, &s)) {
			return false;
		}
		r_string = s.as_string();
		return true;
	}
};

// A method of an extension class: calls the extension's function.
class ExtensionMethodBind : public MethodBind {
	FZClassMethodCall call_func;
	void *method_userdata;

public:
	ExtensionMethodBind(const FZClassMethodInfo *p_info) :
			call_func(p_info->call_func), method_userdata(p_info->method_userdata) {
		_static = (p_info->method_flags & FZ_METHOD_FLAG_STATIC) != 0;
		_const = (p_info->method_flags & FZ_METHOD_FLAG_CONST) != 0;
		_vararg = (p_info->method_flags & FZ_METHOD_FLAG_VARARG) != 0;
		_returns = p_info->has_return_value != 0;
		argument_count = _vararg ? 0 : p_info->argument_count;
		argument_types.push_back(_returns ? (Variant::Type)p_info->return_type : Variant::NIL);
		argument_classes.push_back(StringName());
		for (int i = 0; i < argument_count; i++) {
			argument_types.push_back(p_info->argument_types ? (Variant::Type)p_info->argument_types[i] : Variant::NIL);
			argument_classes.push_back(StringName());
		}
	}

	virtual Variant call(Object *p_object, const Variant **p_args, int p_argcount, CallError &r_error) {
		void *instance = NULL;
		if (!_static) {
			if (!p_object || !p_object->get_extension() ||
					!ClassDB::is_parent_class(p_object->get_class_name(), get_instance_class())) {
				r_error.error = CallError::CALL_ERROR_INSTANCE_IS_NULL;
				return Variant();
			}
			instance = p_object->get_extension_instance();
		}
		std::vector<const Variant *> args;
		if (_vararg) {
			args.assign(p_args, p_args + p_argcount);
		} else {
			args.resize(argument_count);
			if (!_prepare_args(p_args, p_argcount, args.empty() ? NULL : &args[0], r_error)) {
				return Variant();
			}
			for (int i = 0; i < argument_count; i++) {
				Variant::Type want = argument_types[i + 1];
				if (want != Variant::NIL && !Variant::can_convert_strict(args[i]->get_type(), want)) {
					_argument_error(r_error, i, want);
					return Variant();
				}
			}
		}
		Variant ret;
		FZCallError err;
		err.error = FZ_CALL_OK;
		err.argument = 0;
		err.expected = 0;
		call_func(method_userdata, instance, args.empty() ? NULL : (const FZConstVariantPtr *)&args[0], (FZInt)args.size(),
				&ret, &err);
		r_error.error = (CallError::Error)err.error;
		r_error.argument = err.argument;
		r_error.expected = err.expected;
		return ret;
	}
};

// ------------------------------------------------------------------ the interface functions

#define V(m_ptr) (reinterpret_cast<Variant *>(m_ptr))
#define CV(m_ptr) (reinterpret_cast<const Variant *>(m_ptr))
#define O(m_ptr) (reinterpret_cast<Object *>(m_ptr))
#define LIB(m_ptr) (reinterpret_cast<NativeExtension *>(m_ptr))

static FZInt _copy_out(const String &p_text, char *r_buffer, FZInt p_size) {
	if (r_buffer && p_size > 0) {
		size_t n = p_text.size() < (size_t)(p_size - 1) ? p_text.size() : (size_t)(p_size - 1);
		memcpy(r_buffer, p_text.data(), n);
		r_buffer[n] = 0;
	}
	return (FZInt)p_text.size();
}

static String _str(const char *p_text) {
	return p_text ? String(p_text) : String();
}

static void _orphan_object(Object *p_object, void *p_class) {
	if (p_object->get_extension() == p_class) {
		WARN_PRINT("An object of extension class '" + p_object->get_class_name().str() +
				"' outlived its extension; it is now a plain " + p_object->get_native_class_name().str() + ".");
		p_object->_clear_extension();
	}
}

struct NativeExtensionInterface {
	static void get_version(FZVersion *r_version) {
		r_version->major = FZ_EXTENSION_API_VERSION_MAJOR;
		r_version->minor = FZ_EXTENSION_API_VERSION_MINOR;
		r_version->patch = FZ_EXTENSION_API_VERSION_PATCH;
		r_version->string = FZ_VERSION_STRING;
	}
	static void print(const char *p_message) { print_line(_str(p_message)); }
	static void print_error(const char *p_message, const char *p_function, const char *p_file, int p_line) {
		_err_print_error(p_function ? p_function : "", p_file ? p_file : "", p_line, _str(p_message));
	}
	static void print_warning(const char *p_message, const char *p_function, const char *p_file, int p_line) {
		_err_print_error(p_function ? p_function : "", p_file ? p_file : "", p_line, _str(p_message), ERR_HANDLER_WARNING);
	}
	static FZInt get_library_path(FZLibraryPtr p_library, char *r_buffer, FZInt p_size) {
		return _copy_out(LIB(p_library)->library_path, r_buffer, p_size);
	}

	// Variants
	static FZVariantPtr variant_new() { return new Variant; }
	static FZVariantPtr variant_new_copy(FZConstVariantPtr p_src) { return new Variant(*CV(p_src)); }
	static void variant_destroy(FZVariantPtr p_self) { delete V(p_self); }
	static void variant_copy(FZVariantPtr p_dst, FZConstVariantPtr p_src) { *V(p_dst) = *CV(p_src); }
	static int variant_get_type(FZConstVariantPtr p_self) { return (int)CV(p_self)->get_type(); }
	static void variant_set_nil(FZVariantPtr p_self) { V(p_self)->clear(); }
	static void variant_set_bool(FZVariantPtr p_self, FZBool p_value) { *V(p_self) = Variant(p_value != 0); }
	static void variant_set_int(FZVariantPtr p_self, FZInt p_value) { *V(p_self) = Variant((int64_t)p_value); }
	static void variant_set_float(FZVariantPtr p_self, FZFloat p_value) { *V(p_self) = Variant((double)p_value); }
	static void variant_set_string(FZVariantPtr p_self, const char *p_text, FZInt p_length) {
		if (!p_text) {
			*V(p_self) = Variant(String());
		} else {
			*V(p_self) = Variant(p_length < 0 ? String(p_text) : String(p_text, (size_t)p_length));
		}
	}
	static void variant_set_object(FZVariantPtr p_self, FZObjectPtr p_object) { *V(p_self) = Variant((const Object *)O(p_object)); }
	static void variant_set_callable(FZVariantPtr p_self, FZObjectPtr p_object, const char *p_method) {
		*V(p_self) = Variant(Callable(O(p_object), StringName(_str(p_method))));
	}
	static void variant_set_array(FZVariantPtr p_self) { *V(p_self) = Variant(Array()); }
	static void variant_set_dictionary(FZVariantPtr p_self) { *V(p_self) = Variant(Dictionary()); }
	static FZBool variant_as_bool(FZConstVariantPtr p_self) { return CV(p_self)->as_bool() ? 1 : 0; }
	static FZInt variant_as_int(FZConstVariantPtr p_self) { return CV(p_self)->as_int(); }
	static FZFloat variant_as_float(FZConstVariantPtr p_self) { return CV(p_self)->as_float(); }
	static FZInt variant_as_string(FZConstVariantPtr p_self, char *r_buffer, FZInt p_size) {
		return _copy_out(CV(p_self)->as_string(), r_buffer, p_size);
	}
	static FZInt variant_stringify(FZConstVariantPtr p_self, char *r_buffer, FZInt p_size) {
		return _copy_out(CV(p_self)->stringify(), r_buffer, p_size);
	}
	static FZObjectPtr variant_as_object(FZConstVariantPtr p_self) { return CV(p_self)->as_object(); }
	static void variant_set_vector2(FZVariantPtr p_self, FZFloat p_x, FZFloat p_y) {
		*V(p_self) = Variant(Vector2((real_t)p_x, (real_t)p_y));
	}
	static void variant_set_vector2i(FZVariantPtr p_self, FZInt p_x, FZInt p_y) {
		*V(p_self) = Variant(Vector2i((int32_t)p_x, (int32_t)p_y));
	}
	static void variant_set_rect2(FZVariantPtr p_self, FZFloat p_x, FZFloat p_y, FZFloat p_w, FZFloat p_h) {
		*V(p_self) = Variant(Rect2((real_t)p_x, (real_t)p_y, (real_t)p_w, (real_t)p_h));
	}
	static void variant_set_rect2i(FZVariantPtr p_self, FZInt p_x, FZInt p_y, FZInt p_w, FZInt p_h) {
		*V(p_self) = Variant(Rect2i((int32_t)p_x, (int32_t)p_y, (int32_t)p_w, (int32_t)p_h));
	}
	static void variant_set_color(FZVariantPtr p_self, FZFloat p_r, FZFloat p_g, FZFloat p_b, FZFloat p_a) {
		*V(p_self) = Variant(Color((float)p_r, (float)p_g, (float)p_b, (float)p_a));
	}
	static void variant_as_vector2(FZConstVariantPtr p_self, FZFloat *r_x, FZFloat *r_y) {
		Vector2 v = CV(p_self)->as_vector2();
		*r_x = v.x;
		*r_y = v.y;
	}
	static void variant_as_vector2i(FZConstVariantPtr p_self, FZInt *r_x, FZInt *r_y) {
		Vector2i v = CV(p_self)->as_vector2i();
		*r_x = v.x;
		*r_y = v.y;
	}
	static void variant_as_rect2(FZConstVariantPtr p_self, FZFloat *r_x, FZFloat *r_y, FZFloat *r_w, FZFloat *r_h) {
		Rect2 r = CV(p_self)->as_rect2();
		*r_x = r.position.x;
		*r_y = r.position.y;
		*r_w = r.size.x;
		*r_h = r.size.y;
	}
	static void variant_as_rect2i(FZConstVariantPtr p_self, FZInt *r_x, FZInt *r_y, FZInt *r_w, FZInt *r_h) {
		Rect2i r = CV(p_self)->as_rect2i();
		*r_x = r.position.x;
		*r_y = r.position.y;
		*r_w = r.size.x;
		*r_h = r.size.y;
	}
	static void variant_as_color(FZConstVariantPtr p_self, FZFloat *r_r, FZFloat *r_g, FZFloat *r_b, FZFloat *r_a) {
		Color c = CV(p_self)->as_color();
		*r_r = c.r;
		*r_g = c.g;
		*r_b = c.b;
		*r_a = c.a;
	}
	static FZBool variant_equals(FZConstVariantPtr p_a, FZConstVariantPtr p_b) { return *CV(p_a) == *CV(p_b) ? 1 : 0; }
	static void variant_call(FZVariantPtr p_self, const char *p_method, const FZConstVariantPtr *p_args, FZInt p_argcount,
			FZVariantPtr r_return, FZCallError *r_error) {
		CallError err;
		Variant ret = V(p_self)->callp(StringName(_str(p_method)), (const Variant **)p_args, (int)p_argcount, err);
		if (r_return) {
			*V(r_return) = ret;
		}
		if (r_error) {
			r_error->error = (FZCallErrorType)err.error;
			r_error->argument = err.argument;
			r_error->expected = err.expected;
		}
	}

	// Arrays and dictionaries
	static FZInt array_size(FZConstVariantPtr p_self) {
		return CV(p_self)->get_type() == Variant::ARRAY ? CV(p_self)->as_array().size() : 0;
	}
	static void array_get(FZConstVariantPtr p_self, FZInt p_index, FZVariantPtr r_value) {
		Array a = CV(p_self)->as_array();
		ERR_FAIL_INDEX(p_index, (FZInt)a.size());
		*V(r_value) = a.get((int)p_index);
	}
	static void array_set(FZVariantPtr p_self, FZInt p_index, FZConstVariantPtr p_value) {
		ERR_FAIL_COND_MSG(V(p_self)->get_type() != Variant::ARRAY, "array_set: not an array.");
		Array a = V(p_self)->as_array();
		ERR_FAIL_INDEX(p_index, (FZInt)a.size());
		a.set((int)p_index, *CV(p_value));
	}
	static void array_append(FZVariantPtr p_self, FZConstVariantPtr p_value) {
		ERR_FAIL_COND_MSG(V(p_self)->get_type() != Variant::ARRAY, "array_append: not an array.");
		Array a = V(p_self)->as_array();
		a.push_back(*CV(p_value));
	}
	static FZInt dictionary_size(FZConstVariantPtr p_self) {
		return CV(p_self)->get_type() == Variant::DICTIONARY ? CV(p_self)->as_dictionary().size() : 0;
	}
	static FZBool dictionary_get(FZConstVariantPtr p_self, FZConstVariantPtr p_key, FZVariantPtr r_value) {
		Dictionary d = CV(p_self)->as_dictionary();
		const Variant *v = d.getptr(*CV(p_key));
		if (!v) {
			return 0;
		}
		*V(r_value) = *v;
		return 1;
	}
	static void dictionary_set(FZVariantPtr p_self, FZConstVariantPtr p_key, FZConstVariantPtr p_value) {
		ERR_FAIL_COND_MSG(V(p_self)->get_type() != Variant::DICTIONARY, "dictionary_set: not a dictionary.");
		Dictionary d = V(p_self)->as_dictionary();
		d.set(*CV(p_key), *CV(p_value));
	}
	static void dictionary_keys(FZConstVariantPtr p_self, FZVariantPtr r_array) {
		*V(r_array) = Variant(CV(p_self)->as_dictionary().keys());
	}

	// Objects
	static FZInt object_get_class_name(FZObjectPtr p_self, char *r_buffer, FZInt p_size) {
		return _copy_out(O(p_self)->get_class_name().str(), r_buffer, p_size);
	}
	static FZBool object_is_class(FZObjectPtr p_self, const char *p_class) { return O(p_self)->is_class(_str(p_class)) ? 1 : 0; }
	static void object_call(FZObjectPtr p_self, const char *p_method, const FZConstVariantPtr *p_args, FZInt p_argcount,
			FZVariantPtr r_return, FZCallError *r_error) {
		CallError err;
		Variant ret = O(p_self)->callp(StringName(_str(p_method)), (const Variant **)p_args, (int)p_argcount, err);
		if (r_return) {
			*V(r_return) = ret;
		}
		if (r_error) {
			r_error->error = (FZCallErrorType)err.error;
			r_error->argument = err.argument;
			r_error->expected = err.expected;
		}
	}
	static void object_get(FZObjectPtr p_self, const char *p_property, FZVariantPtr r_value) {
		*V(r_value) = O(p_self)->get(StringName(_str(p_property)));
	}
	static void object_set(FZObjectPtr p_self, const char *p_property, FZConstVariantPtr p_value) {
		O(p_self)->set(StringName(_str(p_property)), *CV(p_value));
	}
	static int object_emit_signal(FZObjectPtr p_self, const char *p_signal, const FZConstVariantPtr *p_args, FZInt p_argcount) {
		return (int)O(p_self)->emit_signalp(StringName(_str(p_signal)), (const Variant **)p_args, (int)p_argcount);
	}
	static FZUInt object_get_instance_id(FZObjectPtr p_self) { return O(p_self)->get_instance_id().get(); }
	static FZObjectPtr object_get_instance_from_id(FZUInt p_id) { return ObjectDB::get_instance(ObjectID((uint64_t)p_id)); }
	static FZClassInstancePtr object_get_extension_instance(FZObjectPtr p_self) { return O(p_self)->get_extension_instance(); }
	static void object_destroy(FZObjectPtr p_self) {
		ERR_FAIL_COND_MSG(O(p_self)->is_ref_counted(), "object_destroy: a RefCounted object is freed by its references.");
		memdelete(O(p_self));
	}
	static void ref_reference(FZObjectPtr p_self) {
		RefCounted *rc = Object::cast_to<RefCounted>(O(p_self));
		ERR_FAIL_NULL(rc);
		rc->init_ref(); // The first reference of a new object, or one more.
	}
	static FZBool ref_unreference(FZObjectPtr p_self) {
		RefCounted *rc = Object::cast_to<RefCounted>(O(p_self));
		ERR_FAIL_NULL_V(rc, 0);
		if (rc->unreference()) {
			memdelete(rc);
			return 1;
		}
		return 0;
	}

	// ClassDB
	static FZObjectPtr classdb_instantiate(const char *p_class) { return ClassDB::instantiate(StringName(_str(p_class))); }

	static NativeExtension::ClassData *own_class(FZLibraryPtr p_library, const char *p_class, const char *p_what) {
		NativeExtension::ClassData *cd = LIB(p_library)->_find_class(StringName(_str(p_class)));
		if (!cd) {
			ERR_PRINT(String(p_what) + ": '" + _str(p_class) + "' is not a class of extension " + LIB(p_library)->config_path + ".");
		}
		return cd;
	}

	static FZBool classdb_register_class(FZLibraryPtr p_library, const char *p_class, const char *p_parent,
			const FZClassCreationInfo *p_info) {
		ERR_FAIL_NULL_V(p_info, 0);
		ERR_FAIL_COND_V_MSG(!p_info->is_abstract && !p_info->create_instance_func, 0,
				"Extension class '" + _str(p_class) + "' needs a create_instance_func.");
		NativeExtension::ClassData *cd = new NativeExtension::ClassData;
		cd->library = LIB(p_library);
		cd->info = *p_info;
		if (ClassDB::register_extension_class(StringName(_str(p_class)), StringName(_str(p_parent)), cd, p_info->is_abstract != 0) != OK) {
			delete cd;
			return 0;
		}
		LIB(p_library)->classes.push_back(cd);
		return 1;
	}

	static FZBool classdb_register_method(FZLibraryPtr p_library, const char *p_class, const FZClassMethodInfo *p_info) {
		ERR_FAIL_NULL_V(p_info, 0);
		ERR_FAIL_COND_V_MSG(!p_info->name || !p_info->call_func, 0, "classdb_register_method: a method needs a name and a call_func.");
		NativeExtension::ClassData *cd = own_class(p_library, p_class, "classdb_register_method");
		if (!cd) {
			return 0;
		}
		ExtensionMethodBind *bind = new ExtensionMethodBind(p_info);
		bind->set_instance_class(cd->class_name);
		MethodDefinition def(p_info->name);
		bool vararg = (p_info->method_flags & FZ_METHOD_FLAG_VARARG) != 0;
		if (!vararg && p_info->argument_names) {
			for (int i = 0; i < p_info->argument_count; i++) {
				def.args.push_back(StringName(_str(p_info->argument_names[i])));
			}
		}
		std::vector<Variant> defaults;
		if (!vararg && p_info->default_arguments) {
			for (int i = 0; i < p_info->default_argument_count; i++) {
				defaults.push_back(*CV(p_info->default_arguments[i]));
			}
		}
		return ClassDB::bind_method_custom(bind, def, defaults) ? 1 : 0;
	}

	static FZBool classdb_register_property(FZLibraryPtr p_library, const char *p_class, int p_type, const char *p_name,
			const char *p_setter, const char *p_getter) {
		NativeExtension::ClassData *cd = own_class(p_library, p_class, "classdb_register_property");
		if (!cd) {
			return 0;
		}
		StringName name(_str(p_name));
		ClassDB::add_property(cd->class_name, PropertyInfo((Variant::Type)p_type, name), StringName(_str(p_setter)),
				StringName(_str(p_getter)));
		return ClassDB::has_property(cd->class_name, name, true) ? 1 : 0;
	}

	static FZBool classdb_register_signal(FZLibraryPtr p_library, const char *p_class, const char *p_name, int p_argcount,
			const char *const *p_names, const int *p_types) {
		NativeExtension::ClassData *cd = own_class(p_library, p_class, "classdb_register_signal");
		if (!cd) {
			return 0;
		}
		MethodInfo mi((StringName(_str(p_name))));
		for (int i = 0; i < p_argcount; i++) {
			String arg = p_names ? _str(p_names[i]) : "arg" + itos(i);
			mi.arguments.push_back(PropertyInfo(p_types ? (Variant::Type)p_types[i] : Variant::NIL, StringName(arg)));
		}
		if (ClassDB::has_signal(cd->class_name, mi.name)) {
			ERR_PRINT("Class '" + cd->class_name.str() + "' already has a signal named '" + mi.name.str() + "'.");
			return 0;
		}
		ClassDB::add_signal(cd->class_name, mi);
		return 1;
	}

	static FZBool classdb_register_constant(FZLibraryPtr p_library, const char *p_class, const char *p_enum, const char *p_name,
			FZInt p_value) {
		NativeExtension::ClassData *cd = own_class(p_library, p_class, "classdb_register_constant");
		if (!cd) {
			return 0;
		}
		ClassDB::bind_integer_constant(cd->class_name, StringName(_str(p_enum)), StringName(_str(p_name)), (int64_t)p_value);
		return 1;
	}

	static FZBool classdb_unregister_class(FZLibraryPtr p_library, const char *p_class) {
		NativeExtension::ClassData *cd = own_class(p_library, p_class, "classdb_unregister_class");
		if (!cd) {
			return 0;
		}
		LIB(p_library)->_remove_class(cd);
		return 1;
	}

	static void engine_register_singleton(const char *p_name, FZObjectPtr p_object) {
		Engine::register_singleton(StringName(_str(p_name)), O(p_object));
	}
	static void engine_unregister_singleton(const char *p_name) { Engine::unregister_singleton(StringName(_str(p_name))); }

	static FZObjectPtr engine_get_singleton(const char *p_name) {
		return Engine::get_singleton_object(StringName(_str(p_name)));
	}

	static bool _is_url(const String &p_path) { return p_path.find("://") != String::npos; }
	static FZBool io_load_bytes(const char *p_url, FZVariantPtr r_bytes) {
		String url = _str(p_url), data;
		IoManager *io = IoManager::get_current();
		bool ok = _is_url(url) ? (io && io->load_bytes(url, data)) : fs_read_file(url, data);
		if (r_bytes) {
			*V(r_bytes) = ok ? Variant(data) : Variant();
		}
		return ok;
	}
	static FZBool io_save_bytes(const char *p_url, const char *p_data, FZInt p_length) {
		String url = _str(p_url);
		String data = p_data && p_length > 0 ? String(p_data, (size_t)p_length) : String();
		if (_is_url(url)) {
			IoManager *io = IoManager::get_current();
			return io && io->save_bytes(url, data) == OK;
		}
		return fs_write_file(url, data);
	}

	static FZInterfaceFunctionPtr get_proc_address(const char *p_name);
};

#define FN(m_name) { #m_name, (FZInterfaceFunctionPtr)&NativeExtensionInterface::m_name }

struct InterfaceEntry {
	const char *name;
	FZInterfaceFunctionPtr func;
};

static const InterfaceEntry interface_functions[] = {
	FN(get_version), FN(print), FN(print_error), FN(print_warning), FN(get_library_path),
	FN(variant_new), FN(variant_new_copy), FN(variant_destroy), FN(variant_copy), FN(variant_get_type),
	FN(variant_set_nil), FN(variant_set_bool), FN(variant_set_int), FN(variant_set_float), FN(variant_set_string),
	FN(variant_set_object), FN(variant_set_callable), FN(variant_set_array), FN(variant_set_dictionary),
	FN(variant_as_bool), FN(variant_as_int), FN(variant_as_float), FN(variant_as_string), FN(variant_stringify),
	FN(variant_as_object), FN(variant_equals), FN(variant_call),
	FN(variant_set_vector2), FN(variant_set_vector2i), FN(variant_set_rect2), FN(variant_set_rect2i), FN(variant_set_color),
	FN(variant_as_vector2), FN(variant_as_vector2i), FN(variant_as_rect2), FN(variant_as_rect2i), FN(variant_as_color),
	FN(array_size), FN(array_get), FN(array_set), FN(array_append),
	FN(dictionary_size), FN(dictionary_get), FN(dictionary_set), FN(dictionary_keys),
	FN(object_get_class_name), FN(object_is_class), FN(object_call), FN(object_get), FN(object_set), FN(object_emit_signal),
	FN(object_get_instance_id), FN(object_get_instance_from_id), FN(object_get_extension_instance), FN(object_destroy),
	FN(ref_reference), FN(ref_unreference),
	FN(classdb_instantiate), FN(classdb_register_class), FN(classdb_register_method), FN(classdb_register_property),
	FN(classdb_register_signal), FN(classdb_register_constant), FN(classdb_unregister_class),
	FN(engine_register_singleton), FN(engine_unregister_singleton), FN(engine_get_singleton),
	FN(io_load_bytes), FN(io_save_bytes),
	{ NULL, NULL }
};

FZInterfaceFunctionPtr NativeExtensionInterface::get_proc_address(const char *p_name) {
	if (!p_name) {
		return NULL;
	}
	for (int i = 0; interface_functions[i].name; i++) {
		if (strcmp(interface_functions[i].name, p_name) == 0) {
			return interface_functions[i].func;
		}
	}
	return NULL;
}

// ------------------------------------------------------------------ NativeExtension

NativeExtension::NativeExtension() :
		module(NULL), level(-1) {
	memset(&initialization, 0, sizeof(initialization));
}

NativeExtension::~NativeExtension() {
	close();
}

NativeExtension::ClassData *NativeExtension::_find_class(const StringName &p_class) const {
	for (size_t i = 0; i < classes.size(); i++) {
		if (classes[i]->class_name == p_class) {
			return classes[i];
		}
	}
	return NULL;
}

void NativeExtension::_remove_class(ClassData *p_class) {
	ObjectDB::debug_objects(_orphan_object, p_class);
	ClassDB::unregister_extension_class(p_class->class_name);
	for (size_t i = 0; i < classes.size(); i++) {
		if (classes[i] == p_class) {
			classes.erase(classes.begin() + i);
			break;
		}
	}
	delete p_class;
}

Error NativeExtension::open_library(const String &p_library_path, const String &p_entry_symbol) {
	ERR_FAIL_COND_V_MSG(module, ERR_ALREADY_IN_USE, "Extension " + config_path + " is already loaded.");
#ifdef _WIN32
	String path = str_replace(fs_absolute(p_library_path), "/", "\\");
	// With the altered search path, the DLLs it needs are looked for in its own folder first.
	HMODULE h = LoadLibraryExA(path.c_str(), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	ERR_FAIL_COND_V_MSG(!h, ERR_CANT_OPEN,
			"Can't load extension library '" + path + "' (Windows error " + itos((int64_t)GetLastError()) + ").");
	FARPROC entry = GetProcAddress(h, p_entry_symbol.c_str());
	if (!entry) {
		FreeLibrary(h);
		ERR_FAIL_V_MSG(ERR_CANT_RESOLVE, "Extension library '" + path + "' has no entry symbol '" + p_entry_symbol + "'.");
	}
	module = h;
	library_path = str_replace(path, "\\", "/");
	memset(&initialization, 0, sizeof(initialization));
	FZBool ok = ((FZInitializationFunction)entry)(&NativeExtensionInterface::get_proc_address, (FZLibraryPtr)this, &initialization);
	if (!ok || !initialization.initialize) {
		module = NULL;
		FreeLibrary(h);
		ERR_FAIL_V_MSG(ERR_CANT_CREATE, "Extension " + config_path + " refused to load (its entry symbol failed).");
	}
	return OK;
#else
	ERR_FAIL_V_MSG(ERR_UNAVAILABLE, "Native extensions are only supported on Windows.");
#endif
}

void NativeExtension::initialize_level(int p_level) {
	if (!module) {
		return;
	}
	while (level < p_level && level < FZ_MAX_INITIALIZATION_LEVEL - 1) {
		level++;
		if (level >= (int)initialization.minimum_initialization_level) {
			initialization.initialize(initialization.userdata, (FZInitializationLevel)level);
		}
	}
}

void NativeExtension::deinitialize_level(int p_level) {
	if (!module) {
		return;
	}
	while (level >= p_level && level >= 0) {
		if (level >= (int)initialization.minimum_initialization_level && initialization.deinitialize) {
			initialization.deinitialize(initialization.userdata, (FZInitializationLevel)level);
		}
		level--;
	}
}

void NativeExtension::close() {
	if (module) {
		deinitialize_level(0);
		while (!classes.empty()) {
			_remove_class(classes.back());
		}
#ifdef _WIN32
		FreeLibrary((HMODULE)module);
#endif
		module = NULL;
	}
	if (!temp_dir.empty()) {
		fs_remove_dir(temp_dir);
		temp_dir.clear();
	}
}

Array NativeExtension::get_class_list() const {
	Array a;
	for (size_t i = 0; i < classes.size(); i++) {
		a.push_back(classes[i]->class_name);
	}
	return a;
}

void NativeExtension::_bind_methods() {
	ClassDB::bind_method(D_METHOD("is_loaded"), &NativeExtension::is_loaded);
	ClassDB::bind_method(D_METHOD("get_config_path"), &NativeExtension::get_config_path);
	ClassDB::bind_method(D_METHOD("get_library_path"), &NativeExtension::get_library_path);
	ClassDB::bind_method(D_METHOD("get_class_list"), &NativeExtension::get_class_list);
	ClassDB::bind_method(D_METHOD("get_initialization_level"), &NativeExtension::get_initialization_level);
}

// ------------------------------------------------------------------ NativeExtensionManager

static std::vector<Ref<NativeExtension> > &_loaded() {
	static std::vector<Ref<NativeExtension> > loaded;
	return loaded;
}

static int current_level = -1;
static int temp_counter = 0;

static Error _read_config(const String &p_text, const String &p_where, NativeExtensionConfig &r_config) {
	String message;
	Error err = r_config.parse(p_text, message);
	ERR_FAIL_COND_V_MSG(err != OK, err, "Bad extension file " + p_where + ": " + message);
	ERR_FAIL_COND_V_MSG(!_is_compatible(r_config.compatibility_minimum), ERR_UNAVAILABLE,
			"Extension " + p_where + " needs interface version " + r_config.compatibility_minimum + ", newer than this " +
					FZ_VERSION_STRING + ".");
	if (r_config.library.empty()) {
		std::vector<String> tags;
		NativeExtensionConfig::get_features(tags);
		ERR_FAIL_V_MSG(ERR_FILE_NOT_FOUND, "Extension " + p_where + " has no library for this platform (" + str_join(tags, ".") + ").");
	}
	return OK;
}

static Ref<NativeExtension> _open(const String &p_config_path, const String &p_library, const String &p_entry, const String &p_temp) {
	Ref<NativeExtension> ext;
	ext.instantiate();
	ext->_set_config_path(p_config_path);
	ext->_set_temp_dir(p_temp);
	if (ext->open_library(p_library, p_entry) != OK) {
		return Ref<NativeExtension>(); // Closing it removes the temporary folder.
	}
	_loaded().push_back(ext);
	ext->initialize_level(current_level);
	return ext;
}

Ref<NativeExtension> NativeExtensionManager::load_extension(const String &p_fzext_path) {
	String path = path_simplify(str_replace(fs_absolute(p_fzext_path), "\\", "/"));
	Ref<NativeExtension> existing = get_extension(path);
	if (existing.is_valid()) {
		return existing;
	}
	String text;
	ERR_FAIL_COND_V_MSG(!fs_read_file(path, text), Ref<NativeExtension>(), "Can't read extension file " + path + ".");
	NativeExtensionConfig config;
	if (_read_config(text, path, config) != OK) {
		return Ref<NativeExtension>();
	}
	String library = _resolve_location(path_get_base_dir(path), config.library);
	return _open(path, library, config.entry_symbol, String());
}

Ref<NativeExtension> NativeExtensionManager::load_extension_from_io(const Ref<IoInterface> &p_io, const String &p_url) {
	ERR_FAIL_COND_V(p_io.is_null(), Ref<NativeExtension>());
	Ref<NativeExtension> existing = get_extension(p_url);
	if (existing.is_valid()) {
		return existing;
	}
	String text;
	ERR_FAIL_COND_V_MSG(!p_io->load_text(p_url, text), Ref<NativeExtension>(), "Can't read extension file " + p_url + ".");
	NativeExtensionConfig config;
	if (_read_config(text, p_url, config) != OK) {
		return Ref<NativeExtension>();
	}
	// DLLs can only be loaded from disk: copy the library and its dependencies to a folder of
	// their own, where the library finds them.
	String base = _url_base_dir(p_url);
	String temp = fs_get_temp_dir() + "fizzlert_ext_" + itos((int64_t)GetCurrentProcessId()) + "_" + itos(++temp_counter) + "/";
	ERR_FAIL_COND_V_MSG(!fs_make_dir(temp), Ref<NativeExtension>(), "Can't create the folder " + temp + ".");
	std::vector<String> files = config.dependencies;
	files.insert(files.begin(), config.library);
	for (size_t i = 0; i < files.size(); i++) {
		String url = _resolve_location(base, files[i]);
		String data;
		if (!p_io->load_bytes(url, data) || !fs_write_file(temp + path_get_file(url), data)) {
			fs_remove_dir(temp);
			ERR_FAIL_V_MSG(Ref<NativeExtension>(), "Can't copy " + url + " out of the package for extension " + p_url + ".");
		}
	}
	return _open(p_url, temp + path_get_file(_resolve_location(base, config.library)), config.entry_symbol, temp);
}

void NativeExtensionManager::unload_extension(const Ref<NativeExtension> &p_extension) {
	ERR_FAIL_COND(p_extension.is_null());
	std::vector<Ref<NativeExtension> > &loaded = _loaded();
	for (size_t i = 0; i < loaded.size(); i++) {
		if (loaded[i] == p_extension) {
			loaded.erase(loaded.begin() + i);
			break;
		}
	}
	p_extension->close();
}

String NativeExtensionManager::get_installed_dir() {
	String dir = fs_get_env("FIZZLERT_EXTENSIONS");
	if (!dir.empty()) {
		return str_replace(dir, "\\", "/");
	}
	return path_join(fs_get_exe_dir(), "extensions");
}

void NativeExtensionManager::load_installed() {
	String dir = get_installed_dir();
	if (!fs_dir_exists(dir)) {
		return;
	}
	std::vector<String> files;
	fs_list_files(dir, files);
	for (size_t i = 0; i < files.size(); i++) {
		if (str_ends_with(str_to_lower(files[i]), ".fzext")) {
			load_extension(path_join(dir, files[i]));
		}
	}
}

void NativeExtensionManager::initialize_extensions(int p_level) {
	if (p_level > current_level) {
		current_level = p_level;
	}
	std::vector<Ref<NativeExtension> > loaded = _loaded();
	for (size_t i = 0; i < loaded.size(); i++) {
		loaded[i]->initialize_level(p_level);
	}
}

void NativeExtensionManager::deinitialize_extensions(int p_level) {
	std::vector<Ref<NativeExtension> > loaded = _loaded();
	for (size_t i = loaded.size(); i-- > 0;) {
		loaded[i]->deinitialize_level(p_level);
	}
	if (current_level >= p_level) {
		current_level = p_level - 1;
	}
}

int NativeExtensionManager::get_current_level() {
	return current_level;
}

void NativeExtensionManager::unload_all() {
	std::vector<Ref<NativeExtension> > &loaded = _loaded();
	while (!loaded.empty()) {
		Ref<NativeExtension> ext = loaded.back();
		loaded.pop_back();
		ext->close();
	}
	current_level = -1;
}

Array NativeExtensionManager::get_loaded_extensions() {
	Array a;
	std::vector<Ref<NativeExtension> > &loaded = _loaded();
	for (size_t i = 0; i < loaded.size(); i++) {
		a.push_back(loaded[i]->get_config_path());
	}
	return a;
}

Ref<NativeExtension> NativeExtensionManager::get_extension(const String &p_config_path) {
	std::vector<Ref<NativeExtension> > &loaded = _loaded();
	for (size_t i = 0; i < loaded.size(); i++) {
		if (loaded[i]->get_config_path() == p_config_path) {
			return loaded[i];
		}
	}
	return Ref<NativeExtension>();
}

bool NativeExtensionManager::is_extension_loaded(const String &p_config_path) {
	return get_extension(p_config_path).is_valid();
}

void NativeExtensionManager::_bind_methods() {
	// Scripts can see which extensions are loaded, but not load native code themselves.
	ClassDB::bind_static_method("NativeExtensionManager", D_METHOD("get_loaded_extensions"), &NativeExtensionManager::get_loaded_extensions);
	ClassDB::bind_static_method("NativeExtensionManager", D_METHOD("get_extension", "path"), &NativeExtensionManager::get_extension);
	ClassDB::bind_static_method("NativeExtensionManager", D_METHOD("is_extension_loaded", "path"),
			&NativeExtensionManager::is_extension_loaded);
	ClassDB::bind_static_method("NativeExtensionManager", D_METHOD("get_installed_dir"), &NativeExtensionManager::get_installed_dir);
	ClassDB::bind_integer_constant(get_class_static(), "InitializationLevel", "INITIALIZATION_CORE", FZ_INITIALIZATION_CORE);
	ClassDB::bind_integer_constant(get_class_static(), "InitializationLevel", "INITIALIZATION_SCRIPT", FZ_INITIALIZATION_SCRIPT);
}

void register_extension_types() {
	ClassDB::register_class<NativeExtension>();
	ClassDB::register_abstract_class<NativeExtensionManager>();
}
