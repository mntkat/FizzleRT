#include "io_manager.h"

#include "../core/class_db.h"
#include "../core/string_utils.h"
#include "io_zip.h"

#include <algorithm>

void IoManager::_bind_methods() {
	ClassDB::bind_method(D_METHOD("Register", "ioInterface"), &IoManager::register_interface);
	ClassDB::bind_method(D_METHOD("Unregister", "ioInterface"), &IoManager::unregister_interface);
	ClassDB::bind_method(D_METHOD("RegisterPath", "path", "pathUrl"), &IoManager::register_path);
	ClassDB::bind_method(D_METHOD("GetPathUrls"), &IoManager::get_path_urls);
	ClassDB::bind_method(D_METHOD("IsVirtualPath", "path"), &IoManager::is_virtual_path);
	ClassDB::bind_method(D_METHOD("GetIoInterface", "pathUrl"), &IoManager::get_io_interface);
	ClassDB::bind_method(D_METHOD("GetFileUrl", "path", "pathUrl"), &IoManager::get_file_url);
	ClassDB::bind_method(D_METHOD("GetFullPath", "path"), &IoManager::get_full_path);
}

static IoManager *current_io = NULL;

IoManager *IoManager::get_current() {
	return current_io;
}

void IoManager::set_current(IoManager *p_io) {
	current_io = p_io;
}

void IoManager::register_interface(const Ref<IoInterface> &p_interface) {
	ERR_FAIL_COND_MSG(p_interface.is_null(), "Register: not an IoInterface.");
	ERR_FAIL_COND_MSG(Object::cast_to<IoManager>(p_interface.ptr()) != NULL, "Cannot register IoManager");
	interfaces.push_back(p_interface);
}

void IoManager::unregister_interface(const Ref<IoInterface> &p_interface) {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (interfaces[i] == p_interface) {
			interfaces.erase(interfaces.begin() + i);
			return;
		}
	}
}

void IoManager::register_path(const String &p_path, const String &p_path_url) {
	Ref<FileSystemIo> io = Ref<FileSystemIo>(memnew(FileSystemIo));
	io->open(p_path, p_path_url);
	register_interface(io);
}

Array IoManager::get_path_urls() const {
	std::vector<String> urls;
	for (size_t i = 0; i < interfaces.size(); i++) {
		String url = interfaces[i]->get_path_url();
		if (std::find(urls.begin(), urls.end(), url) == urls.end()) {
			urls.push_back(url);
		}
	}
	std::sort(urls.begin(), urls.end());
	Array out;
	for (size_t i = 0; i < urls.size(); i++) {
		out.push_back(urls[i]);
	}
	return out;
}

bool IoManager::is_virtual_path(const String &p_path) const {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (str_begins_with(p_path, interfaces[i]->get_path_url()) && Object::cast_to<VirtualIo>(interfaces[i].ptr())) {
			return true;
		}
	}
	return false;
}

Ref<IoInterface> IoManager::get_io_interface(const String &p_path_url) const {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (interfaces[i]->get_path_url() == p_path_url) {
			return interfaces[i];
		}
	}
	return Ref<IoInterface>();
}

String IoManager::get_file_url(const String &p_path, const String &p_path_url) {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (interfaces[i]->get_path_url() == p_path_url && Object::cast_to<SystemIoBase>(interfaces[i].ptr())) {
			return interfaces[i]->get_file_path(p_path);
		}
	}
	return p_path_url + p_path;
}

String IoManager::get_full_path(const String &p_path) {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (str_begins_with(p_path, interfaces[i]->get_path_url()) && Object::cast_to<SystemIoBase>(interfaces[i].ptr())) {
			return interfaces[i]->get_file_path(p_path);
		}
	}
	return String();
}

String IoManager::get_file_path(const String &p_path) {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (!str_begins_with(p_path, interfaces[i]->get_path_url())) {
			continue;
		}
		String file = interfaces[i]->get_file_path(p_path);
		if (!file.empty()) {
			return file;
		}
	}
	return String();
}

// Reads try every interface in the order they were registered, as Sunaba's IoManager does.
bool IoManager::load_bytes(const String &p_path, String &r_bytes) {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (interfaces[i]->load_bytes(p_path, r_bytes)) {
			return true;
		}
	}
	return false;
}

bool IoManager::load_text(const String &p_path, String &r_text) {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (interfaces[i]->load_text(p_path, r_text)) {
			return true;
		}
	}
	return false;
}

bool IoManager::file_exists(const String &p_path) {
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (str_begins_with(p_path, interfaces[i]->get_path_url()) && interfaces[i]->file_exists(p_path)) {
			return true;
		}
	}
	return false;
}

// Writes go to the first interface whose PathUrl the path starts with.
#define FOR_OWNER(m_path, m_body)                                         \
	for (size_t i = 0; i < interfaces.size(); i++) {                      \
		if (str_begins_with(m_path, interfaces[i]->get_path_url())) {     \
			m_body;                                                       \
		}                                                                 \
	}

Error IoManager::save_bytes(const String &p_path, const String &p_bytes) {
	FOR_OWNER(p_path, return interfaces[i]->save_bytes(p_path, p_bytes))
	return ERR_FILE_BAD_PATH;
}

Error IoManager::save_text(const String &p_path, const String &p_text) {
	FOR_OWNER(p_path, return interfaces[i]->save_text(p_path, p_text))
	return ERR_FILE_BAD_PATH;
}

void IoManager::delete_file(const String &p_path) {
	FOR_OWNER(p_path, interfaces[i]->delete_file(p_path); return)
}

int IoManager::create_directory(const String &p_path) {
	FOR_OWNER(p_path, return interfaces[i]->create_directory(p_path))
	return 1;
}

void IoManager::delete_directory(const String &p_path) {
	FOR_OWNER(p_path, interfaces[i]->delete_directory(p_path); return)
}

bool IoManager::directory_exists(const String &p_path) {
	FOR_OWNER(p_path, return interfaces[i]->directory_exists(p_path))
	return false;
}

void IoManager::request(const String &p_path, int p_request_type, const Callable &p_func) {
	FOR_OWNER(p_path, interfaces[i]->request(p_path, p_request_type, p_func); return)
}

#undef FOR_OWNER

Array IoManager::get_file_list_all(const String &p_extension, bool p_recursive) {
	Array list;
	for (size_t i = 0; i < interfaces.size(); i++) {
		list.append_array(interfaces[i]->get_file_list_all(p_extension, p_recursive));
	}
	return list;
}

Array IoManager::get_file_list(const String &p_path, const String &p_extension, bool p_recursive) {
	Array list;
	for (size_t i = 0; i < interfaces.size(); i++) {
		if (!str_begins_with(p_path, interfaces[i]->get_path_url())) {
			continue;
		}
		Array sub = interfaces[i]->get_file_list(p_path, p_extension, p_recursive);
		for (int j = 0; j < sub.size(); j++) {
			if (p_path == path_url || str_begins_with(sub[j].as_string(), p_path)) {
				list.push_back(sub[j]);
			}
		}
	}
	list.sort();
	return list;
}

void register_io_types() {
	ClassDB::register_class<IoInterface>();
	ClassDB::register_class<SystemIoBase>();
	ClassDB::register_class<FileSystemIo>();
	ClassDB::register_abstract_class<VirtualIo>();
	ClassDB::register_class<IoInterfaceZip>();
	ClassDB::register_class<IoManager>();
}
