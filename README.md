# FizzleRT

A runtime for [fizzle](../fizzle) apps on Windows (x64). It is written in C++20, built with
CMake, uses Lua 5.1 for scripts and SDL3 for windows, drawing, input and audio (as a native
extension, see below).

It has six parts:

- **`FizzleRT/core`**: a Godot-style Variant and Object system: Variant (Godot 4 type numbers),
  Array, Dictionary, StringName, Vector2/Vector2i/Rect2/Rect2i/Color, Object, RefCounted
  and `Ref<T>`, ClassDB with method binds, properties, signals and constants, Callable and
  Signal, ObjectDB, MessageQueue (deferred calls), Engine singletons and JSON.
- **`FizzleRT/script`**: Lua 5.1 bindings in libsunaba's style: the globals `Variant`,
  `ArrayList`, `Dictionary`, `NativeObject`, `NativeReference`, `Callable`, `Signal`,
  `Vector2`, `Vector2i`, `Rect2`, `Rect2i` and `Color`, with camelCase methods, so Sunaba's
  Haxe externs and fizzle foreign classes line up. `LuaRuntime` owns a state.
- **`FizzleRT/io`**: Sunaba's IoInterface system (see below). Apps reach their files
  through URL roots such as `app://` and `user://`.
- **`FizzleRT/extension`**: native extensions in the manner of Godot's GDExtension: DLLs,
  written in C against `fizzlert_extension.h`, that add classes to the engine (see below).
- **`FizzleRT/project`**: a gamepak-style build system. A `.fzproj` file is packed into an
  `.fzx` (app) or `.fzl` (library), and those packages are run.
- **`FizzleRT/main.cpp`**: the `FizzleRT` command line.

Alongside them, `extensions/sdl` is the SDL extension and `thirdparty/SDL3` is SDL 3.4 (see
`thirdparty/README.md`).

## Building

You need Visual Studio 2022 or later (any edition, with "Desktop development with C++"), which
brings CMake and Ninja. From an "x64 Native Tools" prompt:

```powershell
cmake --preset release
```

```powershell
cmake --build --preset release
```

```powershell
ctest --preset release
```

Use the `debug` preset for a debug build. Visual Studio, VS Code and CLion can also open the
folder directly and use `CMakePresets.json`. Everything a run needs is put in one folder,
`build\<preset>\bin\<config>`:

- `FizzleRT.exe` and `fizzlert_tests.exe`.
- `fizzle.lua`, the fizzle compiler, copied from `..\fizzle\bin` (or set `FIZZLE_COMPILER`).
- `libraries\fizzlert.fzl`, the core library (`lib\fizzlert`), built with FizzleRT itself.
- `extensions\sdl`: the SDL extension and `SDL3.dll`, which FizzleRT.exe loads at startup.
- `test_extensions`: the sample extension (`tests\extensions\sample`) for the tests.

`cmake --install build\release --prefix <dir>` copies the runtime (without the tests) to `<dir>`.
CMake options: `FIZZLERT_SDL` (build the SDL extension, on by default) and `FIZZLERT_TESTS`. Lua is
compiled as C++, so a Lua error unwinds C++ destructors. The C runtime is linked statically, so
nothing needs a redistributable.

`tools\gen_method_bind.py` generates `core\method_bind.gen.h`, the method binds for 0 to 6
arguments. Run it again if you change how many arguments are supported.

## Projects and packages

A `.fzproj` has the same fields as gamepak's `.sproj`:

```json
{
	"name": "hello",
	"version": "1.0.0",
	"rootUrl": "app://",
	"type": "executable",
	"language": "fizzle",
	"assetsdir": "assets",
	"luabin": "Main.fz"
}
```

- `type`: `executable` or `minigame` build an `.fzx`; `library` or `plugin` build an `.fzl`.
- `language`: `fizzle` (the default) or `lua`. Haxe projects are not supported.
- `luabin`: the main file, relative to the assets folder.
- `compilerFlags`: `"--no-check"` skips the fizzle type check.

```powershell
FizzleRT build hello.fzproj            # writes bin\hello.fzx
FizzleRT build hello.fzproj -o out.fzx
FizzleRT info bin\hello.fzx
FizzleRT bin\hello.fzx [args...]
FizzleRT run bin\hello.fzx --lib mylib.fzl -- args...
FizzleRT script.fz | script.lua        # run a loose file
```

A build type checks fizzle projects with `fizzle.lua`, starting from the main file and
following its imports, with `rootUrl` mapped to the assets folder; type errors stop the
build. Imports from other URL roots are read from libraries: the installed ones (below) and
the project's `"libraries"` entries, each a `.fzl` path relative to the project or a library
name looked up as `<libraries folder>\<name>.fzl`. It then writes an uncompressed zip with the assets (paths relative to the assets
folder). Sunaba's JSON resource formats (`.vscn`, `.vpfb`, ...) are converted to MessagePack
with `.dat` added to the name, as gamepak does. The zip also gets `header.json` (`name`,
`version`, `rootUrl`, `luabin`, `runtime`, `type`) and `filesystem.json`. As in gamepak, a
`lua` project's runtime is written as `sunaba-lua`.

When an app runs, FizzleRT sets it up the way Sunaba's App does:

- The package is mounted with an `IoInterfaceZip` at its `rootUrl` (for example `app://`).
  Each `--lib` package is mounted at its own `rootUrl`, then every installed library
  (`*.fzl` in the `libraries` folder next to `FizzleRT.exe`, or in `%FIZZLERT_LIBRARIES%`)
  whose `rootUrl` is not taken yet.
- A `FileSystemIo` serves `user://`, the app's data folder:
  `%APPDATA%\FizzleRT\appdata\<name>\`, or `%FIZZLERT_USER_DIR%\appdata\<name>\`.
- These are registered with an `IoManager`, which scripts get as the global `__ioManager`.
  The globals `__appName`, `__appType` and `_LUAPATH` or `_FZPATH` are set too.
- `require`, `loadfile`, `dofile`, `fizzlert.readfile` and the fizzle compiler all read
  through the IoManager. Relative paths are inside the app.
- The main file runs as `rootUrl + luabin`, for example `app://Main.fz`. Fizzle `#import`s
  of URLs such as `mylib://Util.fz` are read through the IoManager too.

The fizzle compiler is looked for in `%FIZZLERT_FIZZLE%`, then as `fizzle.lua` or
`lib\fizzle.lua` next to `FizzleRT.exe`.

## IoInterface

The `FizzleRT/io` classes port Sunaba's `IoInterface`, `SystemIoBase`, `FileSystemIo`,
`VirtualIo`, `IoInterfaceZip` and `IoManager`. They are registered in ClassDB under
Sunaba's names, with Sunaba's PascalCase methods:

- `PathUrl`, `GetFilePath`
- `LoadText`, `SaveText`, `LoadBytes`, `SaveBytes`
- `GetFileList(path, extension, recursive)`, `GetFileListAll`
- `FileExists`, `DeleteFile`, `MoveFile`
- `CreateDirectory`, `DeleteDirectory`, `DirectoryExists`
- `GetTempFilename`, `Request`
- IoManager also has `Register`, `Unregister`, `RegisterPath`, `GetPathUrls`,
  `IsVirtualPath`, `GetIoInterface`, `GetFileUrl` and `GetFullPath`.

They behave as Sunaba's do:

- Reads try each registered interface in turn.
- Writes go to the interface whose `PathUrl` starts the path.
- Packages are read-only.
- A missing file reads as nil.

```lua
local function call(method, ...) return __ioManager:call(method, ArrayList.new({ ... })) end
call("SaveText", "user://save.txt", "hello")
print(call("LoadText", "user://save.txt"):asString())
for i, f in ipairs(call("GetFileList", "app://", ".png", true):asArrayList():toTable()) do print(f) end

local io = NativeReference.new("FileSystemIo")      -- serve another folder
io:call("Open", ArrayList.new({ "C:/saves/", "saves://" }))
__ioManager:call("Register", ArrayList.new({ io }))
```

Some things differ from Sunaba:

- Bytes are binary strings (Lua strings), because FizzleRT has no `ByteArray`/
  `PackedByteArray` Variant yet.
- `RemoteIo` and `IoInterfaceExtension` are not ported.
- libsunaba's Haxe `sunaba.io` classes are not supported. They create their native objects
  through GDScript factories and call them through the C# `TryCallResult`, and FizzleRT has
  neither. Lua and fizzle code calls `__ioManager` directly.

## Engine classes from Lua and fizzle

A C++ class registered with `ClassDB` can be used from scripts by name:

```cpp
class Player : public Object {
	FZCLASS(Player, Object)
	int health;
protected:
	static void _bind_methods() {
		ClassDB::bind_method(D_METHOD("set_health", "health"), &Player::set_health);
		ClassDB::bind_method(D_METHOD("get_health"), &Player::get_health);
		ADD_PROPERTY(PropertyInfo(Variant::INT, "health"), "set_health", "get_health");
		ADD_SIGNAL(MethodInfo("died"));
	}
	...
};
ClassDB::register_class<Player>();
```

```lua
local p = NativeObject.new("Player")
p:set("health", 10)
print(p:call("get_health", ArrayList.new()):asInt())
p:connect("died", function() print("died") end)
```

From fizzle, use the core library below.

## Native extensions

A native extension is a DLL that adds classes to the engine at run time, in the manner of
Godot's GDExtension. Its classes are used exactly like built-in ones: from Lua with
`NativeObject.new` / `NativeReference.new`, from fizzle through the core library, and from
C++ through `ClassDB`.

**The interface** is `FizzleRT/extension/fizzlert_extension.h`, a plain C (C89) header, so an
extension can be built with any compiler, in C or C++. Its version is 1.1: 1.1 added math values
(`variant_set_vector2i`, `variant_as_color`, ...), `engine_get_singleton`, and `io_load_bytes` /
`io_save_bytes`, which read and write `app://` and `user://` URLs through the running app's
IoInterfaces (or paths on disk).
Nothing crosses it but pointers, integers and doubles: engine values (Variants) and objects
are opaque pointers, and strings are UTF-8, copied into buffers the extension provides.

- **The entry symbol** is given `get_proc_address`, which finds the engine's functions by
  name. Each one has a typedef named after it: `"variant_set_int"` is an
  `FZInterfaceVariantSetInt`. The entry symbol then fills in an `FZInitialization` with
  `initialize` and `deinitialize` callbacks.
- **Initialization levels:** `FZ_INITIALIZATION_CORE` runs once the core classes exist (register
  your classes here). `FZ_INITIALIZATION_SCRIPT` runs once the Lua and IO classes exist too.
  At shutdown they run in reverse order.
- **What an extension can do:**
  - Register classes (`classdb_register_class`) whose parent is an engine class such as
    `Object` or `RefCounted`. The engine creates the parent object and asks the extension for
    its instance data (`create_instance_func`), then frees that data when the object goes
    (`free_instance_func`). Notifications and `to_string` are optional callbacks.
  - Register on those classes: methods (with argument types, default values, `STATIC`,
    `CONST` and `VARARG` flags), properties, signals and integer constants.
  - Use Variants, arrays and dictionaries; call, get, set and emit signals on any object;
    instantiate engine classes; and register engine singletons (`NativeObject.getService`).

```c
static void m_add(void *ud, FZClassInstancePtr self, const FZConstVariantPtr *args, FZInt argc,
		FZVariantPtr r_return, FZCallError *r_error) {
	Counter *c = (Counter *)self;
	c->value += variant_as_int(args[0]);
	variant_set_int(r_return, c->value);
}
...
classdb_register_class(library, "SampleCounter", "RefCounted", &info);
m = method("add", m_add, 1, amount_names, int_type, 1, FZ_VARIANT_TYPE_INT);
classdb_register_method(library, "SampleCounter", &m);
```

`tests/extensions/sample/sample.c` is a complete extension that uses all of this.

**A `.fzext` file** describes an extension. It uses INI syntax, like Godot's `.gdextension`:

```ini
[configuration]
entry_symbol = "sample_extension_init"
compatibility_minimum = "1.0"

[libraries]
windows.x86_32 = "bin/sample.dll"        ; relative to the .fzext ("res://" means the same)
windows.debug = "bin/sample_debug.dll"

[dependencies]
windows = ["bin/helper.dll"]             ; more DLLs to copy out of a package with it
```

A `[libraries]` key is a set of dot-separated tags: `windows`, `x86_32` (`x86_64` in a 64-bit
build), and `debug` or `release`. The entry whose tags all apply and are most in number wins.

**Where extensions are loaded from:**

- **Installed:** every `.fzext` in the `extensions` folder next to `FizzleRT.exe`, or in
  `%FIZZLERT_EXTENSIONS%`, including subfolders. They are loaded at startup, before any
  initialization level runs.
- **The command line:** `FizzleRT --ext my.fzext run app.fzx`. The `--ext` options come before
  the command, and there may be several.
- **Packages:** an app or library package (`.fzx`/`.fzl`) can contain `.fzext` files and their
  DLLs. DLLs can only be loaded from disk, so they are first copied to a temporary folder,
  together with their `[dependencies]`, so the library finds them there. Such an extension
  runs the levels already reached at once, and it is unloaded, and its folder deleted, when
  the app finishes.

**Unloading:** at shutdown, or when an app's extension is unloaded, the engine runs the
deinitialization levels, then unregisters any classes the extension left registered. An
object of an extension class that is still alive then loses its extension data: it becomes a
plain object of its engine class, and a warning is printed. Scripts can list the loaded
extensions (`NativeExtensionManager.get_loaded_extensions()`, `get_extension(path)`, which
returns a `NativeExtension` with `get_class_list()` and so on). Scripts cannot load native code
themselves.

**Limits:**

With CMake, `fizzlert_add_extension()` (`cmake/FizzleRTExtension.cmake`) builds an extension and
installs it with its `.fzext` file:

```cmake
fizzlert_add_extension(my_ext NAME my FZEXT my.fzext SOURCES my_ext.c)
```

- An extension class must extend an engine class, not another extension class.
- Only Windows is supported. A class name can only be registered once, so two extensions (or
  two copies of one) cannot both register the same class.
- An extension class's objects are made by name (`ClassDB::instantiate`, as scripts do). In
  C++, `memnew(RefCounted)` always makes a plain `RefCounted`.

## SDL (extensions/sdl)

The SDL extension uses SDL3 to give apps a window, software drawing, input and audio. It is an
ordinary native extension (`extensions/sdl/fizzlert_sdl.c`, in C) and needs `SDL3.dll`, which its
`.fzext` lists as a dependency. Both are installed in `extensions\sdl`, so every app has it.

- **`Image`** (RefCounted): a 32-bit picture. `Image.create(width, height)`, `Image.load(path)`
  (BMP or PNG; `app://`, `user://` or a path on disk), `save(path)` (PNG for `.png`, else BMP),
  `get_size`, `fill`, `fill_rect`, `set_pixel`, `get_pixel`, `draw(image, position)`
  (alpha-blended), `draw_region` (part of a sprite sheet), `draw_scaled`, `key_out(color)` (makes
  a color transparent) and `duplicate`.
- **`Display`** (singleton): `open(size, title, fullscreen, resizable)`, `close`, `get_screen()`
  (an Image to draw on), `flip()` (shows it), `poll_events()`, `set_title`, `set_fullscreen`,
  `set_cursor_visible`, and the static `get_ticks()` and `delay(ms)`. `poll_events` emits a signal
  for each event: `key_pressed(key, repeat)`, `key_released`, `text_entered(text)`,
  `mouse_moved(position, relative)`, `mouse_button_pressed(button, position)`,
  `mouse_button_released`, `mouse_wheel(delta)`, `resized(size)`, `focus_changed(focused)`,
  `quit_requested()`, and `gamepad_connected`, `gamepad_disconnected`, `gamepad_button_pressed`,
  `gamepad_button_released` and `gamepad_axis_moved`.
- **`Input`** (singleton): `is_key_pressed(key)`, `is_mouse_button_pressed`,
  `get_mouse_position`, `get_key_name`, `get_key_from_name`, `get_gamepad_count`, constants
  (`KEY_A`, `KEY_ESCAPE`, `KEY_UP`, `MOUSE_BUTTON_LEFT`, ...; keys are SDL3 keycodes), and
  `simulate_key`, `simulate_mouse_button`, `simulate_mouse_motion` and `simulate_quit`, which queue
  events for the next `poll_events`.
- **`Audio`** (singleton) and **`Sound`** (RefCounted): `Sound.load(path)` (WAV);
  `Audio.open(frequency, channels)`, `play(sound, volume, loop)` (returns a channel, up to
  `Audio.CHANNELS` at once), `stop`, `stop_all`, `is_playing`, `set_volume`,
  `set_master_volume`.

```lua
local display = NativeObject.getService("Display")
local Input = NativeObject.getService("Input")
display:call("open", { Vector2i.new(320, 240), "Hello" })
local screen = display:call("get_screen", {}):asReference()
local hero = NativeObject.callStatic("Image", "load", { "app://hero.png" }):asReference()
local running = true
display:connect("quit_requested", function() running = false end)
while running do
	display:call("poll_events", {})
	screen:call("fill", { Color.new(0.1, 0.1, 0.2, 1) })
	screen:call("draw", { hero, Vector2i.new(100, 80) })
	display:call("flip", {})
	NativeObject.callStatic("Display", "delay", { 16 })
end
display:call("close", {})
```

Drawing is done in software on the screen image, and `flip` copies it to the window (scaled if
the window's size differs). Set `SDL_VIDEO_DRIVER=dummy` and `SDL_AUDIO_DRIVER=dummy` to run
without a window or sound, as the tests do.

## The core library (fizzlert)

`lib\fizzlert` is FizzleRT's core library, as libsunaba's `sunaba.core` and `sunaba.io`
are Sunaba's. It is written in fizzle, built by CMake into `libraries\fizzlert.fzl` and mounted for every app and build at `fizzlert://`:

```
#import "fizzlert://FizzleRT.fz"

using FizzleRT;          // App
using FizzleRT.Core;     // BaseObject, Reference, Json, Convert, VariantType, ErrorCode
using FizzleRT.IO;       // IoInterface, IoManager, FileSystemIo, IoInterfaceZip

class Hero extends BaseObject {
	constructor() { super("Player"); }
	get health() : Int { return get("health"); }
	func hurt(amount : Int) : Void { call("hurt", [amount]); }
}

func onDied() { print("died"); }

var hero := new Hero();
hero.connect("died", onDied);
App.io.saveData("user://save.json", { "best" : hero.health });
```

Engine objects are fizzle classes that take and return fizzle values (`Array`, `Dictionary`,
other `BaseObject`s):

- `Core/Object.fz`:
  - `BaseObject(?source)` creates an engine object of a class (`"Player"`) or wraps an
    existing one. It is not reference counted, so `free()` it when you are done.
  - `Reference(?source)` is for `RefCounted` classes.
  - Both offer `call`, `callv`, `get`, `set`, `className`, `isClass`, the meta methods,
    `hasMethod`, `hasSignal`, `getMethodList`, `connect(signal, function)`, `emitSignal`,
    `isNull` and `native` (the engine object).
  - `Json.parse`, `Json.stringify` and `Json.getError` use the native `Json` class.
  - `Convert` turns fizzle values into engine values and back.
- `Core/Types.fz`: `VariantType` (Godot 4 numbering) and `ErrorCode` constants.
- `IO/IoInterface.fz`: libsunaba's IO API in camelCase over the engine's IoInterface classes:
  - `loadText` (null when missing), `saveText`, `loadBytes`, `saveBytes`.
  - `loadData` and `saveData` (JSON).
  - `getFileList` and `getFileListAll` (`Array<String>`), `fileExists`, `deleteFile`,
    `moveFile`, and the directory methods.
  - `pathUrl`, `request`.
  - `IoManager` adds `register`, `registerPath`, `getPathUrls` and `getIoInterface`.
- `App.fz`: `App.io` (the app's IoManager), `App.name`, `App.type`, `App.args`.
- `Core/Native.fz`: the raw Lua bindings (`Variant`, `ArrayList`, `NativeDictionary`, `Callable`,
  `Signal`, `Vector2`, `Rect2`, `Color`, `NativeObject`, ...) as foreign classes. They come from
  `require("fizzlert.<Global>")`, and the runtime registers those modules. The engine's
  `Dictionary` is called `NativeDictionary` here, because fizzle has its own.

`tests/projects/hello_fizzle` uses the library.

## Tests

`tests/test_main.cpp` covers the core, the packaging code and the IoInterface classes. It also runs
`tests/lua/*.lua` against the bindings, then builds and runs the sample projects in
`tests/projects`: a Lua app, which uses `__ioManager` with a library (`hello_lib.fzl`) and
`user://`, and a fizzle app on the core library.

The native extension tests load the sample extension as an installed one (`test_extensions`). They use its classes from C++ (`ClassDB`) and from Lua
(`tests/lua/test_extension.lua`). They also run `tests/projects/hello_ext`, an app package that
carries its own build of the sample, and check unloading and objects that outlive their
extension. Then they load the SDL extension with SDL's dummy drivers and run
`tests/sdl/test_sdl.lua`: images, PNG and BMP files, the display, simulated input and audio.
Without the DLLs, these tests are skipped.

## Not done yet

- SDL: drawing is software only (no GPU renderer or shaders), images are BMP or PNG, sounds are
  WAV, and there is no fizzle wrapper for the SDL classes yet (use `BaseObject("Image")` and so on).
- Packages do not record the libraries they need: `"libraries"` is used at build time only,
  and running an app mounts the installed and `--lib` libraries.
- Script classes (`NativeObject.new` with a script type other than 0) and Sunaba's other API
  classes (nodes, resources and so on) are not implemented.
