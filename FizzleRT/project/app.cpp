#include "app.h"

#include "../core/json.h"
#include "../core/message_queue.h"
#include "../core/string_utils.h"
#include "../io/io_zip.h"
#include "fizzle_host.h"
#include "fs.h"

static void set_arg_table(lua_State *L, const String &p_script, const std::vector<String> &p_args) {
	lua_newtable(L);
	lua_pushstring(L, p_script.c_str());
	lua_rawseti(L, -2, 0);
	for (size_t i = 0; i < p_args.size(); i++) {
		lua_pushstring(L, p_args[i].c_str());
		lua_rawseti(L, -2, (int)i + 1);
	}
	lua_setglobal(L, "arg");
}

// Libraries

String library_get_dir() {
	String env = fs_get_env("FIZZLERT_LIBRARIES");
	if (!env.empty()) {
		return str_replace(env, "\\", "/");
	}
	return path_join(fs_get_exe_dir(), "libraries");
}

void library_list_installed(std::vector<String> &r_paths) {
	String dir = library_get_dir();
	if (!fs_dir_exists(dir)) {
		return;
	}
	std::vector<String> files;
	fs_list_files(dir, files);
	for (size_t i = 0; i < files.size(); i++) {
		if (files[i].find('/') == String::npos && str_ends_with(str_to_lower(files[i]), ".fzl")) {
			r_paths.push_back(path_join(dir, files[i]));
		}
	}
}

String library_resolve(const String &p_entry, const String &p_base_dir) {
	String entry = str_replace(p_entry, "\\", "/");
	if (str_ends_with(str_to_lower(entry), ".fzl")) {
		bool absolute = str_begins_with(entry, "/") || (entry.size() > 1 && entry[1] == ':');
		String path = absolute ? entry : path_join(p_base_dir, entry);
		return fs_file_exists(path) ? path : String();
	}
	String path = path_join(library_get_dir(), entry + ".fzl");
	return fs_file_exists(path) ? path : String();
}

Error library_mount(const Ref<IoManager> &p_io, const String &p_path, PackageHeader &r_header, bool p_skip_mounted, bool *r_skipped) {
	if (r_skipped) {
		*r_skipped = false;
	}
	Ref<IoInterfaceZip> zip = Ref<IoInterfaceZip>(memnew(IoInterfaceZip));
	Error err = zip->load_from_path(p_path, "temp://");
	if (err != OK) {
		return err;
	}
	String text;
	ERR_FAIL_COND_V_MSG(!zip->load_text("temp://header.json", text), ERR_FILE_CORRUPT, "header.json not found in " + p_path);
	Variant h;
	String msg;
	ERR_FAIL_COND_V_MSG(JSON::parse(text, h, &msg) != OK || h.get_type() != Variant::DICTIONARY, ERR_FILE_CORRUPT,
			p_path + ": bad header.json: " + msg);
	r_header = PackageHeader::from_dict(h.as_dictionary());
	if (r_header.root_url.empty()) {
		r_header.root_url = "app://";
	}
	if (p_skip_mounted && p_io->get_io_interface(r_header.root_url).is_valid()) {
		if (r_skipped) {
			*r_skipped = true;
		}
		return OK;
	}
	zip->set_path_url(r_header.root_url);
	zip->load_file_system_json();
	p_io->register_interface(zip);
	return OK;
}

Error library_mount_all(const Ref<IoManager> &p_io, const std::vector<String> &p_libraries) {
	for (size_t i = 0; i < p_libraries.size(); i++) {
		PackageHeader lib;
		Error err = library_mount(p_io, p_libraries[i], lib, false);
		if (err != OK) {
			return err;
		}
	}
	std::vector<String> installed;
	library_list_installed(installed);
	for (size_t i = 0; i < installed.size(); i++) {
		PackageHeader lib;
		if (library_mount(p_io, installed[i], lib, true) != OK) {
			WARN_PRINT("Cannot mount the installed library " + installed[i]);
		}
	}
	return OK;
}

// AppHost

AppHost::PackageExtensions::~PackageExtensions() {
	for (size_t i = list.size(); i-- > 0;) {
		NativeExtensionManager::unload_extension(list[i]);
	}
}

bool AppHost::_reader(void *p_userdata, const String &p_path, String &r_data) {
	AppHost *host = static_cast<AppHost *>(p_userdata);
	String path = str_replace(p_path, "\\", "/");
	if (path.find("://") != String::npos) {
		return host->io->load_text(path, r_data);
	}
	// A relative path (require("lib.util"), loadfile("x.lua")) is inside the app.
	path = path_simplify(path);
	while (str_begins_with(path, "/")) {
		path = path.substr(1);
	}
	return host->io->load_text(host->header.root_url + path, r_data);
}

Error AppHost::load(const String &p_app_path, const std::vector<String> &p_libraries) {
	ERR_FAIL_COND_V_MSG(io.is_valid(), ERR_ALREADY_IN_USE, "An app is already loaded.");
	io = Ref<IoManager>(memnew(IoManager));

	Error err = library_mount(io, p_app_path, header, false);
	if (err != OK) {
		return err;
	}
	if (!header.is_app()) {
		print_error(p_app_path + " is a " + header.type + ", not an app (type must be executable or minigame).");
		return ERR_INVALID_DATA;
	}
	err = library_mount_all(io, p_libraries);
	if (err != OK) {
		return err;
	}

	// Native extensions inside the packages (not in user://, which is mounted below).
	Array urls = io->get_path_urls();
	for (int i = 0; i < urls.size(); i++) {
		Ref<IoInterface> package = io->get_io_interface(urls.get(i).as_string());
		if (package.is_null() || !Object::cast_to<IoInterfaceZip>(package.ptr())) {
			continue;
		}
		Array files = package->get_file_list_all(String());
		for (int j = 0; j < files.size(); j++) {
			String url = files.get(j).as_string();
			if (!str_ends_with(str_to_lower(url), ".fzext") || NativeExtensionManager::is_extension_loaded(url)) {
				continue;
			}
			Ref<NativeExtension> ext = NativeExtensionManager::load_extension_from_io(package, url);
			if (ext.is_null()) {
				print_error("Cannot load the native extension " + url + ".");
				return ERR_CANT_OPEN;
			}
			extensions.list.push_back(ext);
		}
	}

	// user:// is the app's own data folder.
	String base = fs_get_env("FIZZLERT_USER_DIR");
	if (base.empty()) {
		String appdata = fs_get_env("APPDATA");
		base = appdata.empty() ? fs_get_exe_dir() + "/user" : str_replace(appdata, "\\", "/") + "/FizzleRT";
	}
	user_dir = str_replace(base, "\\", "/") + "/appdata/" + (header.name.empty() ? String("app") : header.name) + "/";
	if (fs_make_dir(user_dir)) {
		io->register_path(user_dir, "user://");
	} else {
		WARN_PRINT("Cannot create the app data folder " + user_dir + "; user:// is unavailable.");
	}

	if (!runtime.init()) {
		return ERR_CANT_CREATE;
	}
	runtime.set_file_reader(_reader, this);
	runtime.bind_object("__ioManager", io.ptr());
	IoManager::set_current(io.ptr());
	runtime.set_global("__appName", header.name);
	runtime.set_global("__appType", header.type);
	return OK;
}

AppHost::~AppHost() {
	if (io.is_valid() && IoManager::get_current() == io.ptr()) {
		IoManager::set_current(NULL);
	}
}

Error AppHost::run(const std::vector<String> &p_args) {
	ERR_FAIL_COND_V(!runtime.is_open(), ERR_UNCONFIGURED);
	String main = header.root_url + header.luabin;
	set_arg_table(runtime.get_state(), main, p_args);
	Error err;
	if (header.runtime == "fizzle") {
		runtime.set_global("_FZPATH", main);
		if (!fizzle_load(runtime, fizzle_find_compiler()) || !fizzle_setup_for_package(runtime)) {
			return ERR_CANT_OPEN;
		}
		err = fizzle_run(runtime, main);
	} else if (header.runtime == "sunaba-lua" || header.runtime == "lua") {
		runtime.set_global("_LUAPATH", main);
		err = runtime.do_file(main);
	} else {
		print_error("Unsupported runtime '" + header.runtime + "'.");
		return ERR_UNAVAILABLE;
	}
	MessageQueue::flush();
	return err;
}

int app_run_package(const String &p_path, const std::vector<String> &p_libraries, const std::vector<String> &p_args) {
	AppHost host;
	if (host.load(p_path, p_libraries) != OK) {
		return 1;
	}
	return host.run(p_args) == OK ? 0 : 1;
}

int app_run_file(const String &p_path, const std::vector<String> &p_args) {
	LuaRuntime rt;
	if (!rt.init()) {
		return 1;
	}
	set_arg_table(rt.get_state(), p_path, p_args);
	Error err;
	if (str_ends_with(p_path, ".fz")) {
		if (!fizzle_load(rt, fizzle_find_compiler())) {
			return 1;
		}
		err = fizzle_run(rt, p_path);
	} else {
		err = rt.do_file(p_path);
	}
	MessageQueue::flush();
	rt.close();
	return err == OK ? 0 : 1;
}

int app_print_info(const String &p_path) {
	Package pkg;
	if (pkg.open(p_path) != OK) {
		return 1;
	}
	print_line(JSON::stringify(pkg.get_header().to_dict(), "  "));
	const std::vector<String> &files = pkg.get_files();
	for (size_t i = 0; i < files.size(); i++) {
		print_line("  " + files[i]);
	}
	return 0;
}
