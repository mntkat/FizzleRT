// app.h - running .fzx packages and loose .fz/.lua files.
#ifndef FZ_APP_H
#define FZ_APP_H

#include "../extension/native_extension.h"
#include "../io/io_manager.h"
#include "../script/lua_runtime.h"
#include "package.h"

#include <vector>

// Where installed libraries are: $FIZZLERT_LIBRARIES, else the "libraries" folder next to
// the executable. Every .fzl there is mounted for every app and every build's type check.
String library_get_dir();
// The .fzl files in library_get_dir(), as full paths.
void library_list_installed(std::vector<String> &r_paths);
// A project's "libraries" entry as a file: a .fzl path (relative to p_base_dir unless
// absolute), or a library name, found as library_get_dir()/<name>.fzl. Empty if not found.
String library_resolve(const String &p_entry, const String &p_base_dir);
// Mounts a package (.fzx or .fzl) on p_io as Sunaba does: opened as "temp://", then moved to
// its header's rootUrl. With p_skip_mounted, a package whose rootUrl is already mounted is
// left out (r_skipped is then true).
Error library_mount(const Ref<IoManager> &p_io, const String &p_path, PackageHeader &r_header, bool p_skip_mounted, bool *r_skipped = NULL);
// Mounts the --lib libraries, then the installed ones whose rootUrls are not taken yet.
Error library_mount_all(const Ref<IoManager> &p_io, const std::vector<String> &p_libraries);

// Sets up an app the way Sunaba's App does: an IoManager with the app package mounted at its
// rootUrl, each library at its own, and a FileSystemIo for the app's data as "user://". The
// IoManager is the Lua global __ioManager, and every script file is read through it.
class AppHost {
	// The native extensions the app's packages brought (.fzext files inside them). Declared
	// before the runtime, so they are unloaded after the Lua state is closed.
	struct PackageExtensions {
		std::vector<Ref<NativeExtension> > list;
		~PackageExtensions();
	};

	Ref<IoManager> io; // Declared before the runtime, so it outlives the Lua state.
	PackageExtensions extensions;
	PackageHeader header;
	String user_dir;
	LuaRuntime runtime;
	FZ_DISALLOW_COPY(AppHost)

	static bool _reader(void *p_userdata, const String &p_path, String &r_data);

public:
	AppHost() {}
	~AppHost();

	// Mounts the app, the given libraries and the installed ones, and opens the Lua runtime.
	Error load(const String &p_app_path, const std::vector<String> &p_libraries);
	// Runs the app's main file; p_args become the script's `arg` table.
	Error run(const std::vector<String> &p_args);

	const PackageHeader &get_header() const { return header; }
	Ref<IoManager> get_io() const { return io; }
	LuaRuntime &get_runtime() { return runtime; }
	// The extensions loaded from the app's and its libraries' packages.
	const std::vector<Ref<NativeExtension> > &get_extensions() const { return extensions.list; }
	// Where "user://" is on disk: $FIZZLERT_USER_DIR, else %APPDATA%\FizzleRT, plus
	// appdata/<app name>/.
	const String &get_user_dir() const { return user_dir; }
};

// Runs an app package with its libraries (.fzl). Returns the process exit code.
int app_run_package(const String &p_path, const std::vector<String> &p_libraries, const std::vector<String> &p_args);

// Runs a .fz (compiled with fizzle.lua) or .lua file from disk.
int app_run_file(const String &p_path, const std::vector<String> &p_args);

// Prints a package's header and files.
int app_print_info(const String &p_path);

#endif
