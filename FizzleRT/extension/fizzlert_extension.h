/* fizzlert_extension.h - the C interface between FizzleRT and native extensions.
 *
 * A native extension is a DLL that adds classes to the engine, in the manner of Godot's
 * GDExtension. It is described by a .fzext file, which names the DLL and its entry symbol:
 *
 *     [configuration]
 *     entry_symbol = "sample_extension_init"
 *     compatibility_minimum = "1.0"
 *
 *     [libraries]
 *     windows.x86_32 = "bin/sample.dll"
 *
 * The entry function receives `get_proc_address`, which looks up the engine's functions by
 * name ("variant_set_int", "classdb_register_class", ...: see the FZInterface* typedefs
 * below, named after the function), and fills in an FZInitialization whose `initialize`
 * callback registers the extension's classes:
 *
 *     static FZInterfaceClassdbRegisterClass register_class;
 *
 *     static void initialize(void *userdata, FZInitializationLevel level) {
 *         if (level == FZ_INITIALIZATION_CORE) { ... register classes ... }
 *     }
 *
 *     FZ_EXTENSION_EXPORT FZBool sample_extension_init(FZInterfaceGetProcAddress get_proc_address,
 *             FZLibraryPtr library, FZInitialization *r_initialization) {
 *         register_class = (FZInterfaceClassdbRegisterClass)get_proc_address("classdb_register_class");
 *         r_initialization->minimum_initialization_level = FZ_INITIALIZATION_CORE;
 *         r_initialization->initialize = initialize;
 *         r_initialization->deinitialize = deinitialize;
 *         return 1;
 *     }
 *
 * The interface is plain C (C89), so an extension can be built with any compiler, including
 * the Visual C++ 2008 that builds FizzleRT itself, and nothing crosses it but pointers,
 * integers and doubles. Engine values (Variants) and objects are opaque pointers; strings are
 * UTF-8 and copied into buffers the extension provides.
 */
#ifndef FIZZLERT_EXTENSION_H
#define FIZZLERT_EXTENSION_H

#ifdef __cplusplus
extern "C" {
#endif

#define FZ_EXTENSION_API_VERSION_MAJOR 1
#define FZ_EXTENSION_API_VERSION_MINOR 1
#define FZ_EXTENSION_API_VERSION_PATCH 0

#ifdef _WIN32
#define FZ_EXTENSION_EXPORT __declspec(dllexport)
#else
#define FZ_EXTENSION_EXPORT __attribute__((visibility("default")))
#endif

#ifdef _MSC_VER
typedef __int64 FZInt;
typedef unsigned __int64 FZUInt;
#else
typedef long long FZInt;
typedef unsigned long long FZUInt;
#endif
typedef double FZFloat;
typedef int FZBool;

/* Opaque handles. A Variant pointer is valid only where it is handed over (method
 * arguments live for the call), unless it came from variant_new(). */
typedef void *FZVariantPtr;
typedef const void *FZConstVariantPtr;
typedef void *FZObjectPtr;
typedef void *FZClassInstancePtr; /* the extension's own data for one object */
typedef void *FZLibraryPtr; /* this extension, as the engine knows it */

/* Variant types, numbered as Godot 4 numbers them. Types FizzleRT has not got yet keep their
 * numbers but never occur. */
typedef enum {
	FZ_VARIANT_TYPE_NIL = 0,
	FZ_VARIANT_TYPE_BOOL = 1,
	FZ_VARIANT_TYPE_INT = 2,
	FZ_VARIANT_TYPE_FLOAT = 3,
	FZ_VARIANT_TYPE_STRING = 4,
	FZ_VARIANT_TYPE_VECTOR2 = 5,
	FZ_VARIANT_TYPE_VECTOR2I = 6,
	FZ_VARIANT_TYPE_RECT2 = 7,
	FZ_VARIANT_TYPE_RECT2I = 8,
	FZ_VARIANT_TYPE_COLOR = 20,
	FZ_VARIANT_TYPE_STRING_NAME = 21,
	FZ_VARIANT_TYPE_OBJECT = 24,
	FZ_VARIANT_TYPE_CALLABLE = 25,
	FZ_VARIANT_TYPE_SIGNAL = 26,
	FZ_VARIANT_TYPE_DICTIONARY = 27,
	FZ_VARIANT_TYPE_ARRAY = 28,
	FZ_VARIANT_TYPE_MAX = 39
} FZVariantType;

typedef enum {
	FZ_CALL_OK,
	FZ_CALL_ERROR_INVALID_METHOD,
	FZ_CALL_ERROR_INVALID_ARGUMENT, /* `expected` is the FZVariantType wanted */
	FZ_CALL_ERROR_TOO_MANY_ARGUMENTS, /* `expected` is the maximum number of arguments */
	FZ_CALL_ERROR_TOO_FEW_ARGUMENTS, /* `expected` is the minimum number of arguments */
	FZ_CALL_ERROR_INSTANCE_IS_NULL,
	FZ_CALL_ERROR_METHOD_NOT_CONST
} FZCallErrorType;

typedef struct {
	FZCallErrorType error;
	int argument;
	int expected;
} FZCallError;

typedef struct {
	unsigned int major;
	unsigned int minor;
	unsigned int patch;
	const char *string; /* "FizzleRT 1.0.0" */
} FZVersion;

/* Initialization levels, run in order at startup and in reverse at shutdown. An extension
 * loaded later (from a package) runs the levels already reached at once. */
typedef enum {
	FZ_INITIALIZATION_CORE, /* the core classes are registered: register your classes here */
	FZ_INITIALIZATION_SCRIPT, /* the Lua and IO classes are registered too */
	FZ_MAX_INITIALIZATION_LEVEL
} FZInitializationLevel;

typedef struct {
	FZInitializationLevel minimum_initialization_level;
	void *userdata;
	void (*initialize)(void *userdata, FZInitializationLevel level);
	void (*deinitialize)(void *userdata, FZInitializationLevel level);
} FZInitialization;

typedef void (*FZInterfaceFunctionPtr)(void);
/* Returns the engine function of that name, or NULL. */
typedef FZInterfaceFunctionPtr (*FZInterfaceGetProcAddress)(const char *name);
/* The entry symbol. Return 0 to refuse to load. */
typedef FZBool (*FZInitializationFunction)(FZInterfaceGetProcAddress get_proc_address, FZLibraryPtr library,
		FZInitialization *r_initialization);

/* ------------------------------------------------------------------ classes */

/* Makes the extension's data for a new object of the class. `object` is the engine object
 * (of the class's parent), which the data may keep: it outlives the data. */
typedef FZClassInstancePtr (*FZClassCreateInstance)(void *class_userdata, FZObjectPtr object);
/* Frees it, when the object is deleted (or the extension unloaded while the object lives). */
typedef void (*FZClassFreeInstance)(void *class_userdata, FZClassInstancePtr instance);
/* Engine notifications (0 POSTINITIALIZE, 1 PREDELETE, ...). Optional. */
typedef void (*FZClassNotification)(FZClassInstancePtr instance, int what, FZBool reversed);
/* The object's text form: set r_string (variant_set_string) and return 1. Optional. */
typedef FZBool (*FZClassToString)(FZClassInstancePtr instance, FZVariantPtr r_string);

typedef struct {
	FZBool is_abstract; /* registered, but cannot be instantiated */
	void *class_userdata;
	FZClassCreateInstance create_instance_func;
	FZClassFreeInstance free_instance_func;
	FZClassNotification notification_func;
	FZClassToString to_string_func;
} FZClassCreationInfo;

/* Calls a method. `instance` is NULL for a static method. Arguments have been checked against
 * the types given at registration and filled out with default values; for a vararg method
 * they are as the caller passed them. Leave r_return untouched to return nil. */
typedef void (*FZClassMethodCall)(void *method_userdata, FZClassInstancePtr instance, const FZConstVariantPtr *args,
		FZInt argument_count, FZVariantPtr r_return, FZCallError *r_error);

typedef enum {
	FZ_METHOD_FLAG_NORMAL = 1,
	FZ_METHOD_FLAG_CONST = 4,
	FZ_METHOD_FLAG_VARARG = 16,
	FZ_METHOD_FLAG_STATIC = 32
} FZMethodFlags;

typedef struct {
	const char *name;
	void *method_userdata;
	FZClassMethodCall call_func;
	unsigned int method_flags; /* FZMethodFlags */
	FZBool has_return_value;
	int return_type; /* FZVariantType; NIL for any type */
	int argument_count; /* ignored for vararg methods */
	const char *const *argument_names; /* argument_count names, or NULL */
	const int *argument_types; /* argument_count FZVariantTypes (NIL for any), or NULL */
	int default_argument_count; /* values for the last arguments */
	const FZConstVariantPtr *default_arguments;
} FZClassMethodInfo;

/* ------------------------------------------------------------------ interface functions */

typedef void (*FZInterfaceGetVersion)(FZVersion *r_version);
typedef void (*FZInterfacePrint)(const char *message);
/* Prints an error or warning, with where it happened (function, file and line may be NULL/0). */
typedef void (*FZInterfacePrintError)(const char *message, const char *function, const char *file, int line);
typedef void (*FZInterfacePrintWarning)(const char *message, const char *function, const char *file, int line);
/* Copies the path of the extension's DLL (UTF-8) into r_buffer; returns its full length. */
typedef FZInt (*FZInterfaceGetLibraryPath)(FZLibraryPtr library, char *r_buffer, FZInt buffer_size);

/* Variants. Text is copied into r_buffer, NUL-terminated and cut to buffer_size - 1 bytes; the
 * full length is returned, so call once with a NULL buffer to size it. */
typedef FZVariantPtr (*FZInterfaceVariantNew)(void); /* a nil variant to free with variant_destroy */
typedef FZVariantPtr (*FZInterfaceVariantNewCopy)(FZConstVariantPtr src);
typedef void (*FZInterfaceVariantDestroy)(FZVariantPtr self);
typedef void (*FZInterfaceVariantCopy)(FZVariantPtr dst, FZConstVariantPtr src);
typedef int (*FZInterfaceVariantGetType)(FZConstVariantPtr self);
typedef void (*FZInterfaceVariantSetNil)(FZVariantPtr self);
typedef void (*FZInterfaceVariantSetBool)(FZVariantPtr self, FZBool value);
typedef void (*FZInterfaceVariantSetInt)(FZVariantPtr self, FZInt value);
typedef void (*FZInterfaceVariantSetFloat)(FZVariantPtr self, FZFloat value);
/* length < 0: up to the NUL. */
typedef void (*FZInterfaceVariantSetString)(FZVariantPtr self, const char *utf8, FZInt length);
typedef void (*FZInterfaceVariantSetObject)(FZVariantPtr self, FZObjectPtr object);
/* A Callable that calls `method` on `object`. */
typedef void (*FZInterfaceVariantSetCallable)(FZVariantPtr self, FZObjectPtr object, const char *method);
typedef void (*FZInterfaceVariantSetArray)(FZVariantPtr self); /* a new empty array */
typedef void (*FZInterfaceVariantSetDictionary)(FZVariantPtr self); /* a new empty dictionary */
typedef FZBool (*FZInterfaceVariantAsBool)(FZConstVariantPtr self);
typedef FZInt (*FZInterfaceVariantAsInt)(FZConstVariantPtr self);
typedef FZFloat (*FZInterfaceVariantAsFloat)(FZConstVariantPtr self);
/* A STRING's text; other types as variant_stringify. */
typedef FZInt (*FZInterfaceVariantAsString)(FZConstVariantPtr self, char *r_buffer, FZInt buffer_size);
typedef FZInt (*FZInterfaceVariantStringify)(FZConstVariantPtr self, char *r_buffer, FZInt buffer_size);
/* NULL unless the variant holds a live object. */
typedef FZObjectPtr (*FZInterfaceVariantAsObject)(FZConstVariantPtr self);
typedef FZBool (*FZInterfaceVariantEquals)(FZConstVariantPtr a, FZConstVariantPtr b);

/* Math types (since 1.1). The getters convert as the engine does: a Vector2 from a Vector2i,
 * and so on; other types give zeros (a Color gives opaque black). */
typedef void (*FZInterfaceVariantSetVector2)(FZVariantPtr self, FZFloat x, FZFloat y);
typedef void (*FZInterfaceVariantSetVector2i)(FZVariantPtr self, FZInt x, FZInt y);
typedef void (*FZInterfaceVariantSetRect2)(FZVariantPtr self, FZFloat x, FZFloat y, FZFloat width, FZFloat height);
typedef void (*FZInterfaceVariantSetRect2i)(FZVariantPtr self, FZInt x, FZInt y, FZInt width, FZInt height);
/* Components from 0 to 1. */
typedef void (*FZInterfaceVariantSetColor)(FZVariantPtr self, FZFloat r, FZFloat g, FZFloat b, FZFloat a);
typedef void (*FZInterfaceVariantAsVector2)(FZConstVariantPtr self, FZFloat *r_x, FZFloat *r_y);
typedef void (*FZInterfaceVariantAsVector2i)(FZConstVariantPtr self, FZInt *r_x, FZInt *r_y);
typedef void (*FZInterfaceVariantAsRect2)(FZConstVariantPtr self, FZFloat *r_x, FZFloat *r_y, FZFloat *r_width, FZFloat *r_height);
typedef void (*FZInterfaceVariantAsRect2i)(FZConstVariantPtr self, FZInt *r_x, FZInt *r_y, FZInt *r_width, FZInt *r_height);
typedef void (*FZInterfaceVariantAsColor)(FZConstVariantPtr self, FZFloat *r_r, FZFloat *r_g, FZFloat *r_b, FZFloat *r_a);
/* Calls a method of the object (or Callable's target) a variant holds. */
typedef void (*FZInterfaceVariantCall)(FZVariantPtr self, const char *method, const FZConstVariantPtr *args,
		FZInt argument_count, FZVariantPtr r_return, FZCallError *r_error);

/* Arrays and dictionaries (shared by reference, as in Godot). */
typedef FZInt (*FZInterfaceArraySize)(FZConstVariantPtr self);
typedef void (*FZInterfaceArrayGet)(FZConstVariantPtr self, FZInt index, FZVariantPtr r_value);
typedef void (*FZInterfaceArraySet)(FZVariantPtr self, FZInt index, FZConstVariantPtr value);
typedef void (*FZInterfaceArrayAppend)(FZVariantPtr self, FZConstVariantPtr value);
typedef FZInt (*FZInterfaceDictionarySize)(FZConstVariantPtr self);
typedef FZBool (*FZInterfaceDictionaryGet)(FZConstVariantPtr self, FZConstVariantPtr key, FZVariantPtr r_value);
typedef void (*FZInterfaceDictionarySet)(FZVariantPtr self, FZConstVariantPtr key, FZConstVariantPtr value);
typedef void (*FZInterfaceDictionaryKeys)(FZConstVariantPtr self, FZVariantPtr r_array);

/* Objects. */
typedef FZInt (*FZInterfaceObjectGetClassName)(FZObjectPtr self, char *r_buffer, FZInt buffer_size);
typedef FZBool (*FZInterfaceObjectIsClass)(FZObjectPtr self, const char *class_name);
typedef void (*FZInterfaceObjectCall)(FZObjectPtr self, const char *method, const FZConstVariantPtr *args,
		FZInt argument_count, FZVariantPtr r_return, FZCallError *r_error);
typedef void (*FZInterfaceObjectGet)(FZObjectPtr self, const char *property, FZVariantPtr r_value);
typedef void (*FZInterfaceObjectSet)(FZObjectPtr self, const char *property, FZConstVariantPtr value);
/* Returns an engine Error code: 0 is OK. */
typedef int (*FZInterfaceObjectEmitSignal)(FZObjectPtr self, const char *signal, const FZConstVariantPtr *args,
		FZInt argument_count);
typedef FZUInt (*FZInterfaceObjectGetInstanceId)(FZObjectPtr self);
/* NULL if that object no longer exists. */
typedef FZObjectPtr (*FZInterfaceObjectGetInstanceFromId)(FZUInt instance_id);
/* The data an extension class made for the object, or NULL. */
typedef FZClassInstancePtr (*FZInterfaceObjectGetExtensionInstance)(FZObjectPtr self);
/* Deletes an object that is not reference counted. */
typedef void (*FZInterfaceObjectDestroy)(FZObjectPtr self);
/* Reference counting for RefCounted objects. unreference returns 1 when that freed it. */
typedef void (*FZInterfaceRefReference)(FZObjectPtr self);
typedef FZBool (*FZInterfaceRefUnreference)(FZObjectPtr self);

/* ClassDB. Names are UTF-8. Registration functions return 1 on success. */
typedef FZObjectPtr (*FZInterfaceClassdbInstantiate)(const char *class_name);
typedef FZBool (*FZInterfaceClassdbRegisterClass)(FZLibraryPtr library, const char *class_name, const char *parent_class_name,
		const FZClassCreationInfo *info);
typedef FZBool (*FZInterfaceClassdbRegisterMethod)(FZLibraryPtr library, const char *class_name, const FZClassMethodInfo *info);
/* A property read and written through methods of the class (either may be NULL or ""). */
typedef FZBool (*FZInterfaceClassdbRegisterProperty)(FZLibraryPtr library, const char *class_name, int type,
		const char *name, const char *setter, const char *getter);
typedef FZBool (*FZInterfaceClassdbRegisterSignal)(FZLibraryPtr library, const char *class_name, const char *name,
		int argument_count, const char *const *argument_names, const int *argument_types);
/* enum_name may be NULL or "". */
typedef FZBool (*FZInterfaceClassdbRegisterConstant)(FZLibraryPtr library, const char *class_name, const char *enum_name,
		const char *name, FZInt value);
/* Classes still registered when the extension is unloaded are unregistered for it. */
typedef FZBool (*FZInterfaceClassdbUnregisterClass)(FZLibraryPtr library, const char *class_name);

/* Engine singletons (services), which Lua reaches with NativeObject.getService(name). */
typedef void (*FZInterfaceEngineRegisterSingleton)(const char *name, FZObjectPtr object);
typedef void (*FZInterfaceEngineUnregisterSingleton)(const char *name);
/* The singleton registered as name, or NULL (since 1.1). */
typedef FZObjectPtr (*FZInterfaceEngineGetSingleton)(const char *name);

/* Files (since 1.1). A URL such as "app://images/a.bmp" or "user://save.dat" is read through
 * the running app's IoInterfaces; anything else is a path on disk. io_load_bytes sets r_bytes
 * to a String holding the file's bytes (read them with variant_as_string, which copies them all,
 * zeros included, and returns the length) and returns 1, or returns 0. */
typedef FZBool (*FZInterfaceIoLoadBytes)(const char *url, FZVariantPtr r_bytes);
typedef FZBool (*FZInterfaceIoSaveBytes)(const char *url, const char *data, FZInt length);

#ifdef __cplusplus
}
#endif

#endif
