// io_manager.h - IoManager: the registered IoInterfaces as one. Apps get it as the Lua
// global __ioManager, as in Sunaba.
#ifndef FZ_IO_MANAGER_H
#define FZ_IO_MANAGER_H

#include "io_interface.h"

#include <vector>

class IoManager : public IoInterface {
	FZCLASS(IoManager, IoInterface)
	std::vector<Ref<IoInterface> > interfaces;

protected:
	static void _bind_methods();

public:
	IoManager() { path_url = "ioInterfaceMulti://"; }

	// The running app's IoManager (set by AppHost), which native extensions read URLs through.
	static IoManager *get_current();
	static void set_current(IoManager *p_io);

	void register_interface(const Ref<IoInterface> &p_interface);
	void unregister_interface(const Ref<IoInterface> &p_interface);
	// Registers a FileSystemIo serving the folder p_path as p_path_url.
	void register_path(const String &p_path, const String &p_path_url);
	const std::vector<Ref<IoInterface> > &get_interfaces() const { return interfaces; }

	Array get_path_urls() const;
	bool is_virtual_path(const String &p_path) const;
	// The interface whose PathUrl is exactly p_path_url, or null.
	Ref<IoInterface> get_io_interface(const String &p_path_url) const;
	String get_file_url(const String &p_path, const String &p_path_url);
	// The path on disk of a file served from a folder, or "".
	String get_full_path(const String &p_path);

	virtual String get_file_path(const String &p_path);
	virtual bool load_bytes(const String &p_path, String &r_bytes);
	virtual bool load_text(const String &p_path, String &r_text);
	virtual Error save_bytes(const String &p_path, const String &p_bytes);
	virtual Error save_text(const String &p_path, const String &p_text);
	virtual bool file_exists(const String &p_path);
	virtual Array get_file_list_all(const String &p_extension, bool p_recursive = true);
	virtual Array get_file_list(const String &p_path, const String &p_extension = String(), bool p_recursive = true);
	virtual void delete_file(const String &p_path);
	virtual int create_directory(const String &p_path);
	virtual void delete_directory(const String &p_path);
	virtual bool directory_exists(const String &p_path);
	virtual void request(const String &p_path, int p_request_type, const Callable &p_func);
};

void register_io_types();

#endif
