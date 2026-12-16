/* fizzlert_sdl.c - SDL3 for FizzleRT, as a native extension (C, against fizzlert_extension.h).
 *
 * Classes:
 *   Image (RefCounted)   a 32-bit ARGB picture: create, load/save BMP and PNG, pixels, rectangles,
 *                        and drawing one image onto another (alpha-blended, optionally scaled).
 *   Sound (RefCounted)   a WAV file, loaded whole.
 *   Display (Object)     the window. Draw on get_screen(), an Image, then flip(). poll_events()
 *                        turns SDL's events into signals (key_pressed, mouse_moved, ...).
 *   Input (Object)       what is held down, key names, and simulated events (for tests and tools).
 *   Audio (Object)       an output device with up to CHANNELS sounds playing at once.
 * Display, Input and Audio are also engine singletons of those names (NativeObject.getService).
 *
 * Paths are URLs ("app://images/a.png", "user://shot.png") or paths on disk (io_load_bytes).
 * Everything runs on the main thread, except the callback that feeds looping sounds.
 */
#include "fizzlert_extension.h"

#include <SDL3/SDL.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUDIO_CHANNELS 16
#define MAX_IMAGE_SIZE 16384

/* ------------------------------------------------------------------ the engine's functions */

#define FZ_FUNCTIONS(X)                                                    \
	X(print_error, FZInterfacePrintError)                                  \
	X(variant_new, FZInterfaceVariantNew)                                  \
	X(variant_destroy, FZInterfaceVariantDestroy)                          \
	X(variant_set_bool, FZInterfaceVariantSetBool)                         \
	X(variant_set_int, FZInterfaceVariantSetInt)                           \
	X(variant_set_float, FZInterfaceVariantSetFloat)                       \
	X(variant_set_string, FZInterfaceVariantSetString)                     \
	X(variant_set_object, FZInterfaceVariantSetObject)                     \
	X(variant_set_vector2, FZInterfaceVariantSetVector2)                   \
	X(variant_set_vector2i, FZInterfaceVariantSetVector2i)                 \
	X(variant_set_color, FZInterfaceVariantSetColor)                       \
	X(variant_as_bool, FZInterfaceVariantAsBool)                           \
	X(variant_as_int, FZInterfaceVariantAsInt)                             \
	X(variant_as_float, FZInterfaceVariantAsFloat)                         \
	X(variant_as_string, FZInterfaceVariantAsString)                       \
	X(variant_as_object, FZInterfaceVariantAsObject)                       \
	X(variant_as_vector2i, FZInterfaceVariantAsVector2i)                   \
	X(variant_as_rect2i, FZInterfaceVariantAsRect2i)                       \
	X(variant_as_color, FZInterfaceVariantAsColor)                         \
	X(object_is_class, FZInterfaceObjectIsClass)                           \
	X(object_emit_signal, FZInterfaceObjectEmitSignal)                     \
	X(object_get_extension_instance, FZInterfaceObjectGetExtensionInstance) \
	X(object_destroy, FZInterfaceObjectDestroy)                            \
	X(ref_reference, FZInterfaceRefReference)                              \
	X(ref_unreference, FZInterfaceRefUnreference)                          \
	X(classdb_instantiate, FZInterfaceClassdbInstantiate)                  \
	X(classdb_register_class, FZInterfaceClassdbRegisterClass)             \
	X(classdb_register_method, FZInterfaceClassdbRegisterMethod)           \
	X(classdb_register_signal, FZInterfaceClassdbRegisterSignal)           \
	X(classdb_register_constant, FZInterfaceClassdbRegisterConstant)       \
	X(engine_register_singleton, FZInterfaceEngineRegisterSingleton)       \
	X(engine_unregister_singleton, FZInterfaceEngineUnregisterSingleton)   \
	X(io_load_bytes, FZInterfaceIoLoadBytes)                               \
	X(io_save_bytes, FZInterfaceIoSaveBytes)

#define DECLARE_FUNCTION(m_name, m_type) static m_type m_name;
FZ_FUNCTIONS(DECLARE_FUNCTION)

static FZLibraryPtr library;

static void errorf(const char *function, const char *format, ...) {
	char message[1024];
	va_list args;
	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);
	print_error(message, function, __FILE__, 0);
}
#define ERRORF(...) errorf(__func__, __VA_ARGS__)

/* The text of a variant (bytes included), in a buffer to free(). */
static char *text_of(FZConstVariantPtr v, size_t *r_length) {
	FZInt length = variant_as_string(v, NULL, 0);
	char *s = (char *)malloc((size_t)length + 1);
	variant_as_string(v, s, length + 1);
	if (r_length) {
		*r_length = (size_t)length;
	}
	return s;
}

static Uint8 to_byte(FZFloat f) {
	return f <= 0 ? 0 : f >= 1 ? 255 : (Uint8)(f * 255.0 + 0.5);
}

static SDL_Color color_of(FZConstVariantPtr v) {
	FZFloat r, g, b, a;
	SDL_Color c;
	variant_as_color(v, &r, &g, &b, &a);
	c.r = to_byte(r);
	c.g = to_byte(g);
	c.b = to_byte(b);
	c.a = to_byte(a);
	return c;
}

static void set_color(FZVariantPtr r, Uint8 cr, Uint8 cg, Uint8 cb, Uint8 ca) {
	variant_set_color(r, cr / 255.0, cg / 255.0, cb / 255.0, ca / 255.0);
}

static SDL_Point point_of(FZConstVariantPtr v) {
	FZInt x, y;
	SDL_Point p;
	variant_as_vector2i(v, &x, &y);
	p.x = (int)x;
	p.y = (int)y;
	return p;
}

static SDL_Rect rect_of(FZConstVariantPtr v) {
	FZInt x, y, w, h;
	SDL_Rect r;
	variant_as_rect2i(v, &x, &y, &w, &h);
	r.x = (int)x;
	r.y = (int)y;
	r.w = (int)w;
	r.h = (int)h;
	return r;
}

/* Emits a signal with up to 4 arguments, which build() fills in. */
typedef void (*BuildArgs)(FZVariantPtr *args, const void *data);
static void emit(FZObjectPtr object, const char *signal, int argc, BuildArgs build, const void *data) {
	FZVariantPtr args[4];
	FZConstVariantPtr cargs[4];
	int i;
	for (i = 0; i < argc; i++) {
		args[i] = variant_new();
		cargs[i] = args[i];
	}
	if (build) {
		build(args, data);
	}
	object_emit_signal(object, signal, cargs, argc);
	for (i = 0; i < argc; i++) {
		variant_destroy(args[i]);
	}
}

#define METHOD(m_name)                                                                                    \
	static void m_name(void *userdata, FZClassInstancePtr self, const FZConstVariantPtr *args, FZInt argc, \
			FZVariantPtr r, FZCallError *r_error)

/* ------------------------------------------------------------------ Image */

typedef struct {
	FZObjectPtr object;
	SDL_Surface *surface;
} Image;

static FZClassInstancePtr image_create(void *userdata, FZObjectPtr object) {
	Image *image = (Image *)calloc(1, sizeof(Image));
	image->object = object;
	return image;
}

static void image_free(void *userdata, FZClassInstancePtr instance) {
	Image *image = (Image *)instance;
	SDL_DestroySurface(image->surface);
	free(image);
}

static FZBool image_to_string(FZClassInstancePtr instance, FZVariantPtr r_string) {
	Image *image = (Image *)instance;
	char text[64];
	if (image->surface) {
		snprintf(text, sizeof(text), "<Image %dx%d>", image->surface->w, image->surface->h);
	} else {
		snprintf(text, sizeof(text), "<Image empty>");
	}
	variant_set_string(r_string, text, -1);
	return 1;
}

/* A surface in the images' format: 32-bit ARGB, blended when drawn. Takes `surface`. */
static SDL_Surface *to_image_format(SDL_Surface *surface) {
	SDL_Surface *converted;
	if (!surface) {
		return NULL;
	}
	if (surface->format == SDL_PIXELFORMAT_ARGB8888) {
		converted = surface;
	} else {
		converted = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_ARGB8888);
		SDL_DestroySurface(surface);
	}
	if (converted) {
		SDL_SetSurfaceBlendMode(converted, SDL_BLENDMODE_BLEND);
	}
	return converted;
}

/* A new Image object holding `surface`, which it takes. */
static FZObjectPtr image_new(SDL_Surface *surface) {
	FZObjectPtr object = classdb_instantiate("Image");
	Image *image;
	if (!object) {
		SDL_DestroySurface(surface);
		return NULL;
	}
	image = (Image *)object_get_extension_instance(object);
	image->surface = surface;
	return object;
}

/* The Image argument, or NULL (with an error) if it is not one or is empty. */
static Image *image_arg(FZConstVariantPtr v, const char *function) {
	FZObjectPtr object = variant_as_object(v);
	Image *image;
	if (!object || !object_is_class(object, "Image")) {
		errorf(function, "Expected an Image.");
		return NULL;
	}
	image = (Image *)object_get_extension_instance(object);
	if (!image || !image->surface) {
		errorf(function, "The image is empty.");
		return NULL;
	}
	return image;
}

#define SELF_IMAGE                                   \
	Image *image = (Image *)self;                    \
	SDL_Surface *surface = image->surface;           \
	if (!surface) {                                  \
		ERRORF("The image is empty (the display it showed was closed)."); \
		return;                                      \
	}

/* Image.create(width: int, height: int) -> Image, transparent */
METHOD(m_image_create) {
	FZInt w = variant_as_int(args[0]), h = variant_as_int(args[1]);
	SDL_Surface *surface;
	if (w <= 0 || h <= 0 || w > MAX_IMAGE_SIZE || h > MAX_IMAGE_SIZE) {
		ERRORF("Invalid image size %dx%d.", (int)w, (int)h);
		return;
	}
	surface = to_image_format(SDL_CreateSurface((int)w, (int)h, SDL_PIXELFORMAT_ARGB8888));
	if (!surface) {
		ERRORF("Cannot create an image: %s", SDL_GetError());
		return;
	}
	SDL_FillSurfaceRect(surface, NULL, 0);
	variant_set_object(r, image_new(surface));
}

/* Image.load(path: String) -> Image, from a BMP or PNG file */
METHOD(m_image_load) {
	char *path = text_of(args[0], NULL);
	FZVariantPtr bytes = variant_new();
	if (io_load_bytes(path, bytes)) {
		size_t length;
		char *data = text_of(bytes, &length);
		SDL_Surface *surface = to_image_format(SDL_LoadSurface_IO(SDL_IOFromConstMem(data, length), true));
		if (surface) {
			variant_set_object(r, image_new(surface));
		} else {
			ERRORF("Cannot load the image %s: %s", path, SDL_GetError());
		}
		free(data);
	} else {
		ERRORF("Cannot read %s.", path);
	}
	variant_destroy(bytes);
	free(path);
}

METHOD(m_image_get_width) {
	SELF_IMAGE
	variant_set_int(r, surface->w);
}

METHOD(m_image_get_height) {
	SELF_IMAGE
	variant_set_int(r, surface->h);
}

METHOD(m_image_get_size) {
	SELF_IMAGE
	variant_set_vector2i(r, surface->w, surface->h);
}

/* fill(color: Color) */
METHOD(m_image_fill) {
	SELF_IMAGE
	SDL_Color c = color_of(args[0]);
	SDL_FillSurfaceRect(surface, NULL, SDL_MapSurfaceRGBA(surface, c.r, c.g, c.b, c.a));
}

/* fill_rect(rect: Rect2i, color: Color) */
METHOD(m_image_fill_rect) {
	SELF_IMAGE
	SDL_Rect rect = rect_of(args[0]);
	SDL_Color c = color_of(args[1]);
	SDL_FillSurfaceRect(surface, &rect, SDL_MapSurfaceRGBA(surface, c.r, c.g, c.b, c.a));
}

/* set_pixel(position: Vector2i, color: Color) */
METHOD(m_image_set_pixel) {
	SELF_IMAGE
	SDL_Point p = point_of(args[0]);
	SDL_Color c = color_of(args[1]);
	if (!SDL_WriteSurfacePixel(surface, p.x, p.y, c.r, c.g, c.b, c.a)) {
		ERRORF("Pixel (%d, %d) is outside the %dx%d image.", p.x, p.y, surface->w, surface->h);
	}
}

/* get_pixel(position: Vector2i) -> Color */
METHOD(m_image_get_pixel) {
	SELF_IMAGE
	SDL_Point p = point_of(args[0]);
	Uint8 cr, cg, cb, ca;
	if (!SDL_ReadSurfacePixel(surface, p.x, p.y, &cr, &cg, &cb, &ca)) {
		ERRORF("Pixel (%d, %d) is outside the %dx%d image.", p.x, p.y, surface->w, surface->h);
		return;
	}
	set_color(r, cr, cg, cb, ca);
}

static bool check_source(Image *image, Image *source, const char *function) {
	if (!source) {
		return false;
	}
	if (source == image) {
		errorf(function, "An image cannot be drawn onto itself; draw a duplicate().");
		return false;
	}
	return true;
}

/* draw(image: Image, position: Vector2i) */
METHOD(m_image_draw) {
	SELF_IMAGE
	Image *source = image_arg(args[0], __func__);
	SDL_Point p = point_of(args[1]);
	SDL_Rect to;
	if (!check_source(image, source, __func__)) {
		return;
	}
	to.x = p.x;
	to.y = p.y;
	to.w = source->surface->w;
	to.h = source->surface->h;
	SDL_BlitSurface(source->surface, NULL, surface, &to);
}

/* draw_region(image: Image, region: Rect2i, position: Vector2i): part of an image (a sprite sheet) */
METHOD(m_image_draw_region) {
	SELF_IMAGE
	Image *source = image_arg(args[0], __func__);
	SDL_Rect from = rect_of(args[1]);
	SDL_Point p = point_of(args[2]);
	SDL_Rect to;
	if (!check_source(image, source, __func__)) {
		return;
	}
	to.x = p.x;
	to.y = p.y;
	to.w = from.w;
	to.h = from.h;
	SDL_BlitSurface(source->surface, &from, surface, &to);
}

/* draw_scaled(image: Image, rect: Rect2i, smooth: bool = false): stretched to fill rect */
METHOD(m_image_draw_scaled) {
	SELF_IMAGE
	Image *source = image_arg(args[0], __func__);
	SDL_Rect to = rect_of(args[1]);
	if (!check_source(image, source, __func__)) {
		return;
	}
	if (to.w <= 0 || to.h <= 0) {
		return;
	}
	SDL_BlitSurfaceScaled(source->surface, NULL, surface, &to,
			variant_as_bool(args[2]) ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
}

/* key_out(color: Color): pixels of that color (alpha ignored) become transparent */
METHOD(m_image_key_out) {
	SELF_IMAGE
	SDL_Color c = color_of(args[0]);
	Uint32 key = ((Uint32)c.r << 16) | ((Uint32)c.g << 8) | c.b;
	int x, y;
	if (!SDL_LockSurface(surface)) {
		return;
	}
	for (y = 0; y < surface->h; y++) {
		Uint32 *row = (Uint32 *)((Uint8 *)surface->pixels + (size_t)y * surface->pitch);
		for (x = 0; x < surface->w; x++) {
			if ((row[x] & 0x00FFFFFFu) == key) {
				row[x] = key; /* alpha 0 */
			}
		}
	}
	SDL_UnlockSurface(surface);
}

/* duplicate() -> Image */
METHOD(m_image_duplicate) {
	SELF_IMAGE
	SDL_Surface *copy = to_image_format(SDL_DuplicateSurface(surface));
	if (!copy) {
		ERRORF("Cannot copy the image: %s", SDL_GetError());
		return;
	}
	variant_set_object(r, image_new(copy));
}

static bool ends_with(const char *text, const char *suffix) {
	size_t a = strlen(text), b = strlen(suffix);
	return a >= b && SDL_strcasecmp(text + a - b, suffix) == 0;
}

/* save(path: String) -> bool: PNG if the path ends in .png, else BMP */
METHOD(m_image_save) {
	SELF_IMAGE
	char *path = text_of(args[0], NULL);
	SDL_IOStream *io = SDL_IOFromDynamicMem();
	bool ok = io && (ends_with(path, ".png") ? SDL_SavePNG_IO(surface, io, false) : SDL_SaveBMP_IO(surface, io, false));
	if (ok) {
		const char *data = (const char *)SDL_GetPointerProperty(SDL_GetIOProperties(io), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, NULL);
		ok = io_save_bytes(path, data, (FZInt)SDL_GetIOSize(io)) != 0;
		if (!ok) {
			ERRORF("Cannot write %s.", path);
		}
	} else {
		ERRORF("Cannot save the image %s: %s", path, SDL_GetError());
	}
	if (io) {
		SDL_CloseIO(io);
	}
	free(path);
	variant_set_bool(r, ok);
}

/* ------------------------------------------------------------------ Sound */

typedef struct {
	FZObjectPtr object;
	SDL_AudioSpec spec;
	Uint8 *data;
	Uint32 length;
} Sound;

static FZClassInstancePtr sound_create(void *userdata, FZObjectPtr object) {
	Sound *sound = (Sound *)calloc(1, sizeof(Sound));
	sound->object = object;
	return sound;
}

static void sound_free(void *userdata, FZClassInstancePtr instance) {
	Sound *sound = (Sound *)instance;
	SDL_free(sound->data);
	free(sound);
}

static double sound_seconds(const Sound *sound) {
	int frame = SDL_AUDIO_FRAMESIZE(sound->spec);
	return frame > 0 && sound->spec.freq > 0 ? (double)sound->length / frame / sound->spec.freq : 0.0;
}

static FZBool sound_to_string(FZClassInstancePtr instance, FZVariantPtr r_string) {
	char text[64];
	snprintf(text, sizeof(text), "<Sound %.2fs>", sound_seconds((Sound *)instance));
	variant_set_string(r_string, text, -1);
	return 1;
}

/* Sound.load(path: String) -> Sound, from a WAV file */
METHOD(m_sound_load) {
	char *path = text_of(args[0], NULL);
	FZVariantPtr bytes = variant_new();
	if (io_load_bytes(path, bytes)) {
		size_t length;
		char *data = text_of(bytes, &length);
		SDL_AudioSpec spec;
		Uint8 *samples = NULL;
		Uint32 sample_length = 0;
		if (SDL_LoadWAV_IO(SDL_IOFromConstMem(data, length), true, &spec, &samples, &sample_length)) {
			FZObjectPtr object = classdb_instantiate("Sound");
			Sound *sound = (Sound *)object_get_extension_instance(object);
			sound->spec = spec;
			sound->data = samples;
			sound->length = sample_length;
			variant_set_object(r, object);
		} else {
			ERRORF("Cannot load the sound %s: %s", path, SDL_GetError());
		}
		free(data);
	} else {
		ERRORF("Cannot read %s.", path);
	}
	variant_destroy(bytes);
	free(path);
}

METHOD(m_sound_get_length) {
	variant_set_float(r, sound_seconds((Sound *)self));
}

METHOD(m_sound_get_frequency) {
	variant_set_int(r, ((Sound *)self)->spec.freq);
}

METHOD(m_sound_get_channels) {
	variant_set_int(r, ((Sound *)self)->spec.channels);
}

/* ------------------------------------------------------------------ Audio */

typedef struct {
	SDL_AudioStream *stream;
	Sound *sound; /* its object is referenced while the channel plays */
	bool loop;
	Uint32 position; /* in the sound, for looping sounds (the audio thread's) */
} Channel;

static SDL_AudioDeviceID audio_device = 0;
static SDL_AudioSpec audio_spec;
static Channel channels[AUDIO_CHANNELS];

/* Feeds a looping sound, on the audio thread. The sound's data does not change while it plays. */
static void SDLCALL loop_callback(void *userdata, SDL_AudioStream *stream, int additional, int total) {
	Channel *channel = (Channel *)userdata;
	Sound *sound = channel->sound;
	if (!sound || sound->length == 0) {
		return;
	}
	while (additional > 0) {
		Uint32 n = sound->length - channel->position;
		if (n > (Uint32)additional) {
			n = (Uint32)additional;
		}
		SDL_PutAudioStreamData(stream, sound->data + channel->position, (int)n);
		channel->position = (channel->position + n) % sound->length;
		additional -= (int)n;
	}
}

static bool channel_playing(const Channel *channel) {
	return channel->stream &&
			(channel->loop || SDL_GetAudioStreamQueued(channel->stream) > 0 || SDL_GetAudioStreamAvailable(channel->stream) > 0);
}

static void channel_stop(Channel *channel) {
	if (channel->stream) {
		SDL_DestroyAudioStream(channel->stream); /* waits out the callback */
		ref_unreference(channel->sound->object);
	}
	memset(channel, 0, sizeof(*channel));
}

/* Releases the channels whose sound has finished. */
static void audio_reap(void) {
	int i;
	for (i = 0; i < AUDIO_CHANNELS; i++) {
		if (channels[i].stream && !channel_playing(&channels[i])) {
			channel_stop(&channels[i]);
		}
	}
}

static void audio_close(void) {
	int i;
	if (!audio_device) {
		return;
	}
	for (i = 0; i < AUDIO_CHANNELS; i++) {
		channel_stop(&channels[i]);
	}
	SDL_CloseAudioDevice(audio_device);
	audio_device = 0;
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

static Channel *channel_arg(FZConstVariantPtr v) {
	FZInt i = variant_as_int(v);
	return i >= 0 && i < AUDIO_CHANNELS ? &channels[i] : NULL;
}

/* open(frequency: int = 44100, channels: int = 2) -> bool */
METHOD(m_audio_open) {
	SDL_AudioSpec spec;
	audio_close();
	if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
		ERRORF("Cannot start SDL audio: %s", SDL_GetError());
		variant_set_bool(r, 0);
		return;
	}
	spec.format = SDL_AUDIO_F32;
	spec.freq = (int)variant_as_int(args[0]);
	spec.channels = (int)variant_as_int(args[1]);
	audio_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
	if (!audio_device) {
		ERRORF("Cannot open the audio device: %s", SDL_GetError());
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		variant_set_bool(r, 0);
		return;
	}
	if (!SDL_GetAudioDeviceFormat(audio_device, &audio_spec, NULL)) {
		audio_spec = spec;
	}
	variant_set_bool(r, 1);
}

METHOD(m_audio_close) {
	audio_close();
}

METHOD(m_audio_is_open) {
	variant_set_bool(r, audio_device != 0);
}

METHOD(m_audio_get_driver_name) {
	const char *name = SDL_GetCurrentAudioDriver();
	variant_set_string(r, name ? name : "", -1);
}

/* play(sound: Sound, volume: float = 1.0, loop: bool = false) -> int: the channel, or -1 */
METHOD(m_audio_play) {
	FZObjectPtr object = variant_as_object(args[0]);
	Sound *sound;
	Channel *channel = NULL;
	int i;
	variant_set_int(r, -1);
	if (!object || !object_is_class(object, "Sound")) {
		ERRORF("Expected a Sound.");
		return;
	}
	if (!audio_device) {
		ERRORF("The audio device is not open (Audio.open).");
		return;
	}
	sound = (Sound *)object_get_extension_instance(object);
	audio_reap();
	for (i = 0; i < AUDIO_CHANNELS && !channel; i++) {
		if (!channels[i].stream) {
			channel = &channels[i];
		}
	}
	if (!channel) {
		return; /* all busy */
	}
	channel->stream = SDL_CreateAudioStream(&sound->spec, &audio_spec);
	if (!channel->stream) {
		ERRORF("Cannot play the sound: %s", SDL_GetError());
		memset(channel, 0, sizeof(*channel));
		return;
	}
	channel->sound = sound;
	channel->loop = variant_as_bool(args[2]) != 0;
	channel->position = 0;
	ref_reference(object);
	SDL_SetAudioStreamGain(channel->stream, (float)variant_as_float(args[1]));
	if (channel->loop) {
		SDL_SetAudioStreamGetCallback(channel->stream, loop_callback, channel);
	} else {
		SDL_PutAudioStreamData(channel->stream, sound->data, (int)sound->length);
		SDL_FlushAudioStream(channel->stream);
	}
	SDL_BindAudioStream(audio_device, channel->stream);
	variant_set_int(r, (FZInt)(channel - channels));
}

METHOD(m_audio_stop) {
	Channel *channel = channel_arg(args[0]);
	if (channel) {
		channel_stop(channel);
	}
}

METHOD(m_audio_stop_all) {
	int i;
	for (i = 0; i < AUDIO_CHANNELS; i++) {
		channel_stop(&channels[i]);
	}
}

METHOD(m_audio_is_playing) {
	Channel *channel = channel_arg(args[0]);
	variant_set_bool(r, channel && channel_playing(channel));
}

/* set_volume(channel: int, volume: float) */
METHOD(m_audio_set_volume) {
	Channel *channel = channel_arg(args[0]);
	if (channel && channel->stream) {
		SDL_SetAudioStreamGain(channel->stream, (float)variant_as_float(args[1]));
	}
}

METHOD(m_audio_set_master_volume) {
	if (audio_device) {
		SDL_SetAudioDeviceGain(audio_device, (float)variant_as_float(args[0]));
	}
}

METHOD(m_audio_get_master_volume) {
	variant_set_float(r, audio_device ? SDL_GetAudioDeviceGain(audio_device) : 1.0f);
}

/* ------------------------------------------------------------------ Input state */

static bool keys_down[SDL_SCANCODE_COUNT];
static Uint32 mouse_buttons_down = 0;
static int mouse_x = 0, mouse_y = 0;
static SDL_Gamepad *gamepads[16];

static void input_reset(void) {
	memset(keys_down, 0, sizeof(keys_down));
	mouse_buttons_down = 0;
}

/* ------------------------------------------------------------------ Display */

static SDL_Window *window = NULL;
static FZObjectPtr display_object = NULL; /* the singleton, which emits the event signals */
static FZObjectPtr screen_object = NULL; /* the back buffer, an Image we keep a reference to */

static Image *screen_image(void) {
	return screen_object ? (Image *)object_get_extension_instance(screen_object) : NULL;
}

/* A new opaque black back buffer. The window surface is copied, not blended, from it. */
static SDL_Surface *new_back_buffer(int w, int h) {
	SDL_Surface *surface = SDL_CreateSurface(w > 0 ? w : 1, h > 0 ? h : 1, SDL_PIXELFORMAT_ARGB8888);
	if (surface) {
		SDL_FillSurfaceRect(surface, NULL, SDL_MapSurfaceRGBA(surface, 0, 0, 0, 255));
		SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_BLEND);
	}
	return surface;
}

static void close_gamepads(void) {
	int i;
	for (i = 0; i < 16; i++) {
		if (gamepads[i]) {
			SDL_CloseGamepad(gamepads[i]);
			gamepads[i] = NULL;
		}
	}
}

static void display_close(void) {
	if (!window) {
		return;
	}
	if (screen_object) {
		Image *image = screen_image();
		SDL_DestroySurface(image->surface);
		image->surface = NULL; /* scripts may still hold it: it is now empty */
		ref_unreference(screen_object);
		screen_object = NULL;
	}
	close_gamepads();
	SDL_DestroyWindow(window);
	window = NULL;
	SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
	input_reset();
}

/* open(size: Vector2i, title: String = "FizzleRT", fullscreen: bool = false, resizable: bool = false) -> bool */
METHOD(m_display_open) {
	SDL_Point size = point_of(args[0]);
	char *title = text_of(args[1], NULL);
	SDL_WindowFlags flags = 0;
	SDL_Surface *back;
	variant_set_bool(r, 0);
	display_close();
	if (size.x <= 0 || size.y <= 0 || size.x > MAX_IMAGE_SIZE || size.y > MAX_IMAGE_SIZE) {
		ERRORF("Invalid display size %dx%d.", size.x, size.y);
		free(title);
		return;
	}
	if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
		ERRORF("Cannot start SDL video: %s", SDL_GetError());
		free(title);
		return;
	}
	SDL_InitSubSystem(SDL_INIT_GAMEPAD); /* optional */
	if (variant_as_bool(args[2])) {
		flags |= SDL_WINDOW_FULLSCREEN;
	}
	if (variant_as_bool(args[3])) {
		flags |= SDL_WINDOW_RESIZABLE;
	}
	window = SDL_CreateWindow(title, size.x, size.y, flags);
	free(title);
	if (!window) {
		ERRORF("Cannot open a window: %s", SDL_GetError());
		SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
		SDL_QuitSubSystem(SDL_INIT_VIDEO);
		return;
	}
	back = new_back_buffer(size.x, size.y);
	screen_object = back ? image_new(back) : NULL;
	if (!screen_object) {
		ERRORF("Cannot create the screen image: %s", SDL_GetError());
		SDL_DestroyWindow(window);
		window = NULL;
		return;
	}
	ref_reference(screen_object);
	SDL_StartTextInput(window);
	input_reset();
	variant_set_bool(r, 1);
}

METHOD(m_display_close) {
	display_close();
}

METHOD(m_display_is_open) {
	variant_set_bool(r, window != NULL);
}

/* get_size() -> Vector2i: the screen image's size, which follows the window's */
METHOD(m_display_get_size) {
	Image *image = screen_image();
	if (image && image->surface) {
		variant_set_vector2i(r, image->surface->w, image->surface->h);
	} else {
		variant_set_vector2i(r, 0, 0);
	}
}

METHOD(m_display_set_title) {
	char *title = text_of(args[0], NULL);
	if (window) {
		SDL_SetWindowTitle(window, title);
	}
	free(title);
}

METHOD(m_display_get_title) {
	variant_set_string(r, window ? SDL_GetWindowTitle(window) : "", -1);
}

METHOD(m_display_set_fullscreen) {
	if (window) {
		SDL_SetWindowFullscreen(window, variant_as_bool(args[0]) != 0);
	}
}

/* get_screen() -> Image: what flip() shows; null while closed */
METHOD(m_display_get_screen) {
	if (screen_object) {
		variant_set_object(r, screen_object);
	}
}

/* flip(): shows the screen image in the window */
METHOD(m_display_flip) {
	Image *image = screen_image();
	SDL_Surface *target;
	if (!window || !image || !image->surface) {
		ERRORF("The display is not open (Display.open).");
		return;
	}
	target = SDL_GetWindowSurface(window);
	if (!target) {
		ERRORF("Cannot draw to the window: %s", SDL_GetError());
		return;
	}
	SDL_SetSurfaceBlendMode(image->surface, SDL_BLENDMODE_NONE);
	if (target->w == image->surface->w && target->h == image->surface->h) {
		SDL_BlitSurface(image->surface, NULL, target, NULL);
	} else {
		SDL_BlitSurfaceScaled(image->surface, NULL, target, NULL, SDL_SCALEMODE_NEAREST);
	}
	SDL_SetSurfaceBlendMode(image->surface, SDL_BLENDMODE_BLEND);
	SDL_UpdateWindowSurface(window);
}

METHOD(m_display_set_cursor_visible) {
	if (variant_as_bool(args[0])) {
		SDL_ShowCursor();
	} else {
		SDL_HideCursor();
	}
}

METHOD(m_display_get_driver_name) {
	const char *name = SDL_GetCurrentVideoDriver();
	variant_set_string(r, name ? name : "", -1);
}

/* get_ticks() -> int: milliseconds since the extension started */
METHOD(m_display_get_ticks) {
	variant_set_int(r, (FZInt)SDL_GetTicks());
}

/* delay(milliseconds: int) */
METHOD(m_display_delay) {
	FZInt ms = variant_as_int(args[0]);
	if (ms > 0) {
		SDL_Delay((Uint32)ms);
	}
}

/* Event signals */

typedef struct {
	FZInt a, b;
	double x, y;
	const char *text;
} EventArgs;

static void build_int(FZVariantPtr *v, const void *d) {
	variant_set_int(v[0], ((const EventArgs *)d)->a);
}
static void build_key(FZVariantPtr *v, const void *d) {
	variant_set_int(v[0], ((const EventArgs *)d)->a);
	variant_set_bool(v[1], ((const EventArgs *)d)->b != 0);
}
static void build_bool(FZVariantPtr *v, const void *d) {
	variant_set_bool(v[0], ((const EventArgs *)d)->a != 0);
}
static void build_text(FZVariantPtr *v, const void *d) {
	variant_set_string(v[0], ((const EventArgs *)d)->text, -1);
}
static void build_size(FZVariantPtr *v, const void *d) {
	variant_set_vector2i(v[0], ((const EventArgs *)d)->a, ((const EventArgs *)d)->b);
}
static void build_motion(FZVariantPtr *v, const void *d) {
	const EventArgs *e = (const EventArgs *)d;
	variant_set_vector2i(v[0], e->a, e->b);
	variant_set_vector2(v[1], e->x, e->y);
}
static void build_button(FZVariantPtr *v, const void *d) {
	const EventArgs *e = (const EventArgs *)d;
	variant_set_int(v[0], e->a);
	variant_set_vector2i(v[1], (FZInt)e->x, (FZInt)e->y);
}
static void build_wheel(FZVariantPtr *v, const void *d) {
	variant_set_vector2(v[0], ((const EventArgs *)d)->x, ((const EventArgs *)d)->y);
}
static void build_pad_button(FZVariantPtr *v, const void *d) {
	variant_set_int(v[0], ((const EventArgs *)d)->a);
	variant_set_int(v[1], ((const EventArgs *)d)->b);
}
static void build_pad_axis(FZVariantPtr *v, const void *d) {
	variant_set_int(v[0], ((const EventArgs *)d)->a);
	variant_set_int(v[1], ((const EventArgs *)d)->b);
	variant_set_float(v[2], ((const EventArgs *)d)->x);
}

static void resize_back_buffer(int w, int h) {
	Image *image = screen_image();
	SDL_Surface *back;
	if (!image || !image->surface || (image->surface->w == w && image->surface->h == h)) {
		return;
	}
	back = new_back_buffer(w, h);
	if (back) {
		SDL_BlitSurface(image->surface, NULL, back, NULL); /* keep what was drawn */
		SDL_DestroySurface(image->surface);
		image->surface = back;
	}
}

static void handle_event(const SDL_Event *event) {
	FZObjectPtr d = display_object;
	EventArgs e;
	memset(&e, 0, sizeof(e));
	switch (event->type) {
		case SDL_EVENT_QUIT:
			emit(d, "quit_requested", 0, NULL, NULL);
			break;
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			if (event->key.scancode < SDL_SCANCODE_COUNT) {
				keys_down[event->key.scancode] = event->type == SDL_EVENT_KEY_DOWN;
			}
			e.a = (FZInt)event->key.key;
			e.b = event->key.repeat;
			if (event->type == SDL_EVENT_KEY_DOWN) {
				emit(d, "key_pressed", 2, build_key, &e);
			} else {
				emit(d, "key_released", 1, build_int, &e);
			}
			break;
		case SDL_EVENT_TEXT_INPUT:
			e.text = event->text.text;
			emit(d, "text_entered", 1, build_text, &e);
			break;
		case SDL_EVENT_MOUSE_MOTION:
			mouse_x = (int)event->motion.x;
			mouse_y = (int)event->motion.y;
			e.a = mouse_x;
			e.b = mouse_y;
			e.x = event->motion.xrel;
			e.y = event->motion.yrel;
			emit(d, "mouse_moved", 2, build_motion, &e);
			break;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
			mouse_x = (int)event->button.x;
			mouse_y = (int)event->button.y;
			if (event->button.button < 32) {
				if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
					mouse_buttons_down |= 1u << event->button.button;
				} else {
					mouse_buttons_down &= ~(1u << event->button.button);
				}
			}
			e.a = event->button.button;
			e.x = mouse_x;
			e.y = mouse_y;
			emit(d, event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ? "mouse_button_pressed" : "mouse_button_released", 2,
					build_button, &e);
			break;
		case SDL_EVENT_MOUSE_WHEEL:
			e.x = event->wheel.x;
			e.y = event->wheel.y;
			emit(d, "mouse_wheel", 1, build_wheel, &e);
			break;
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			resize_back_buffer(event->window.data1, event->window.data2);
			e.a = event->window.data1;
			e.b = event->window.data2;
			emit(d, "resized", 1, build_size, &e);
			break;
		case SDL_EVENT_WINDOW_FOCUS_GAINED:
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
				input_reset(); /* releases are not seen while unfocused */
			}
			e.a = event->type == SDL_EVENT_WINDOW_FOCUS_GAINED;
			emit(d, "focus_changed", 1, build_bool, &e);
			break;
		case SDL_EVENT_GAMEPAD_ADDED: {
			int i;
			for (i = 0; i < 16; i++) {
				if (!gamepads[i]) {
					gamepads[i] = SDL_OpenGamepad(event->gdevice.which);
					break;
				}
			}
			e.a = event->gdevice.which;
			emit(d, "gamepad_connected", 1, build_int, &e);
			break;
		}
		case SDL_EVENT_GAMEPAD_REMOVED: {
			int i;
			for (i = 0; i < 16; i++) {
				if (gamepads[i] && SDL_GetGamepadID(gamepads[i]) == event->gdevice.which) {
					SDL_CloseGamepad(gamepads[i]);
					gamepads[i] = NULL;
				}
			}
			e.a = event->gdevice.which;
			emit(d, "gamepad_disconnected", 1, build_int, &e);
			break;
		}
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
			e.a = event->gbutton.which;
			e.b = event->gbutton.button;
			emit(d, event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? "gamepad_button_pressed" : "gamepad_button_released", 2,
					build_pad_button, &e);
			break;
		case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			e.a = event->gaxis.which;
			e.b = event->gaxis.axis;
			e.x = event->gaxis.value / 32767.0;
			if (e.x < -1.0) {
				e.x = -1.0;
			}
			emit(d, "gamepad_axis_moved", 3, build_pad_axis, &e);
			break;
		default:
			break;
	}
}

/* poll_events(): emits a signal for each event since the last call (call it every frame) */
METHOD(m_display_poll_events) {
	SDL_Event event;
	while (SDL_PollEvent(&event)) {
		handle_event(&event);
	}
	audio_reap();
}

/* ------------------------------------------------------------------ Input */

METHOD(m_input_is_key_pressed) {
	SDL_Scancode sc = SDL_GetScancodeFromKey((SDL_Keycode)variant_as_int(args[0]), NULL);
	variant_set_bool(r, sc > SDL_SCANCODE_UNKNOWN && sc < SDL_SCANCODE_COUNT && keys_down[sc]);
}

METHOD(m_input_is_mouse_button_pressed) {
	FZInt b = variant_as_int(args[0]);
	variant_set_bool(r, b >= 0 && b < 32 && (mouse_buttons_down & (1u << b)) != 0);
}

METHOD(m_input_get_mouse_position) {
	variant_set_vector2i(r, mouse_x, mouse_y);
}

METHOD(m_input_get_key_name) {
	variant_set_string(r, SDL_GetKeyName((SDL_Keycode)variant_as_int(args[0])), -1);
}

METHOD(m_input_get_key_from_name) {
	char *name = text_of(args[0], NULL);
	variant_set_int(r, (FZInt)SDL_GetKeyFromName(name));
	free(name);
}

METHOD(m_input_get_gamepad_count) {
	int i, n = 0;
	for (i = 0; i < 16; i++) {
		n += gamepads[i] != NULL;
	}
	variant_set_int(r, n);
}

static void push(SDL_Event *event) {
	event->common.timestamp = SDL_GetTicksNS();
	if (!SDL_PushEvent(event)) {
		errorf("Input", "Cannot queue the event: %s", SDL_GetError());
	}
}

/* simulate_key(key: int, pressed: bool): queued for the next poll_events */
METHOD(m_input_simulate_key) {
	SDL_Event event;
	SDL_Keycode key = (SDL_Keycode)variant_as_int(args[0]);
	bool down = variant_as_bool(args[1]) != 0;
	memset(&event, 0, sizeof(event));
	event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
	event.key.key = key;
	event.key.scancode = SDL_GetScancodeFromKey(key, NULL);
	event.key.down = down;
	push(&event);
}

/* simulate_mouse_button(button: int, pressed: bool, position: Vector2i) */
METHOD(m_input_simulate_mouse_button) {
	SDL_Event event;
	SDL_Point p = point_of(args[2]);
	bool down = variant_as_bool(args[1]) != 0;
	memset(&event, 0, sizeof(event));
	event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
	event.button.button = (Uint8)variant_as_int(args[0]);
	event.button.down = down;
	event.button.clicks = 1;
	event.button.x = (float)p.x;
	event.button.y = (float)p.y;
	push(&event);
}

/* simulate_mouse_motion(position: Vector2i) */
METHOD(m_input_simulate_mouse_motion) {
	SDL_Event event;
	SDL_Point p = point_of(args[0]);
	memset(&event, 0, sizeof(event));
	event.type = SDL_EVENT_MOUSE_MOTION;
	event.motion.x = (float)p.x;
	event.motion.y = (float)p.y;
	event.motion.xrel = (float)(p.x - mouse_x);
	event.motion.yrel = (float)(p.y - mouse_y);
	push(&event);
}

METHOD(m_input_simulate_quit) {
	SDL_Event event;
	memset(&event, 0, sizeof(event));
	event.type = SDL_EVENT_QUIT;
	push(&event);
}

/* ------------------------------------------------------------------ registration */

typedef struct {
	const char *name;
	int type;
} Arg;

#define ARG(m_name, m_type) { m_name, FZ_VARIANT_TYPE_##m_type }
#define NO_RETURN -1

/* Registers a method. `defaults` are values for the last arguments (may be NULL). */
static void add_method(const char *class_name, const char *name, FZClassMethodCall call, unsigned int flags, int return_type,
		int argc, const Arg *args, int default_count, FZVariantPtr *defaults) {
	const char *names[8];
	int types[8];
	FZClassMethodInfo m;
	int i;
	for (i = 0; i < argc && i < 8; i++) {
		names[i] = args[i].name;
		types[i] = args[i].type;
	}
	memset(&m, 0, sizeof(m));
	m.name = name;
	m.call_func = call;
	m.method_flags = flags;
	m.has_return_value = return_type != NO_RETURN;
	m.return_type = return_type == NO_RETURN ? 0 : return_type;
	m.argument_count = argc;
	m.argument_names = argc ? names : NULL;
	m.argument_types = argc ? types : NULL;
	m.default_argument_count = default_count;
	m.default_arguments = (const FZConstVariantPtr *)defaults;
	classdb_register_method(library, class_name, &m);
	for (i = 0; i < default_count; i++) {
		variant_destroy(defaults[i]); /* the engine keeps copies */
	}
}

#define N FZ_METHOD_FLAG_NORMAL
#define C (FZ_METHOD_FLAG_NORMAL | FZ_METHOD_FLAG_CONST)
#define S FZ_METHOD_FLAG_STATIC
#define T(m_type) FZ_VARIANT_TYPE_##m_type
#define COUNT(m_array) ((int)(sizeof(m_array) / sizeof((m_array)[0])))

static FZVariantPtr def_int(FZInt v) {
	FZVariantPtr d = variant_new();
	variant_set_int(d, v);
	return d;
}
static FZVariantPtr def_float(FZFloat v) {
	FZVariantPtr d = variant_new();
	variant_set_float(d, v);
	return d;
}
static FZVariantPtr def_bool(FZBool v) {
	FZVariantPtr d = variant_new();
	variant_set_bool(d, v);
	return d;
}
static FZVariantPtr def_string(const char *v) {
	FZVariantPtr d = variant_new();
	variant_set_string(d, v, -1);
	return d;
}

static void add_signal(const char *class_name, const char *name, int argc, const Arg *args) {
	const char *names[4];
	int types[4];
	int i;
	for (i = 0; i < argc && i < 4; i++) {
		names[i] = args[i].name;
		types[i] = args[i].type;
	}
	classdb_register_signal(library, class_name, name, argc, argc ? names : NULL, argc ? types : NULL);
}

static void add_class(const char *name, const char *parent, FZClassCreateInstance create, FZClassFreeInstance free_func,
		FZClassToString to_string) {
	FZClassCreationInfo info;
	memset(&info, 0, sizeof(info));
	info.create_instance_func = create;
	info.free_instance_func = free_func;
	info.to_string_func = to_string;
	classdb_register_class(library, name, parent, &info);
}

static FZClassInstancePtr no_instance(void *userdata, FZObjectPtr object) {
	return object; /* Display, Input and Audio keep their state in this file */
}
static void no_free(void *userdata, FZClassInstancePtr instance) {}

static void register_image(void) {
	static const Arg size[] = { ARG("width", INT), ARG("height", INT) };
	static const Arg path[] = { ARG("path", STRING) };
	static const Arg color[] = { ARG("color", COLOR) };
	static const Arg rect_color[] = { ARG("rect", RECT2I), ARG("color", COLOR) };
	static const Arg pos_color[] = { ARG("position", VECTOR2I), ARG("color", COLOR) };
	static const Arg pos[] = { ARG("position", VECTOR2I) };
	static const Arg draw[] = { ARG("image", OBJECT), ARG("position", VECTOR2I) };
	static const Arg region[] = { ARG("image", OBJECT), ARG("region", RECT2I), ARG("position", VECTOR2I) };
	static const Arg scaled[] = { ARG("image", OBJECT), ARG("rect", RECT2I), ARG("smooth", BOOL) };
	FZVariantPtr d[1];
	add_class("Image", "RefCounted", image_create, image_free, image_to_string);
	add_method("Image", "create", m_image_create, S, T(OBJECT), 2, size, 0, NULL);
	add_method("Image", "load", m_image_load, S, T(OBJECT), 1, path, 0, NULL);
	add_method("Image", "get_width", m_image_get_width, C, T(INT), 0, NULL, 0, NULL);
	add_method("Image", "get_height", m_image_get_height, C, T(INT), 0, NULL, 0, NULL);
	add_method("Image", "get_size", m_image_get_size, C, T(VECTOR2I), 0, NULL, 0, NULL);
	add_method("Image", "fill", m_image_fill, N, NO_RETURN, 1, color, 0, NULL);
	add_method("Image", "fill_rect", m_image_fill_rect, N, NO_RETURN, 2, rect_color, 0, NULL);
	add_method("Image", "set_pixel", m_image_set_pixel, N, NO_RETURN, 2, pos_color, 0, NULL);
	add_method("Image", "get_pixel", m_image_get_pixel, C, T(COLOR), 1, pos, 0, NULL);
	add_method("Image", "draw", m_image_draw, N, NO_RETURN, 2, draw, 0, NULL);
	add_method("Image", "draw_region", m_image_draw_region, N, NO_RETURN, 3, region, 0, NULL);
	d[0] = def_bool(0);
	add_method("Image", "draw_scaled", m_image_draw_scaled, N, NO_RETURN, 3, scaled, 1, d);
	add_method("Image", "key_out", m_image_key_out, N, NO_RETURN, 1, color, 0, NULL);
	add_method("Image", "duplicate", m_image_duplicate, C, T(OBJECT), 0, NULL, 0, NULL);
	add_method("Image", "save", m_image_save, C, T(BOOL), 1, path, 0, NULL);
}

static void register_sound_and_audio(void) {
	static const Arg path[] = { ARG("path", STRING) };
	static const Arg open[] = { ARG("frequency", INT), ARG("channels", INT) };
	static const Arg play[] = { ARG("sound", OBJECT), ARG("volume", FLOAT), ARG("loop", BOOL) };
	static const Arg channel[] = { ARG("channel", INT) };
	static const Arg volume[] = { ARG("channel", INT), ARG("volume", FLOAT) };
	static const Arg master[] = { ARG("volume", FLOAT) };
	FZVariantPtr d[2];
	add_class("Sound", "RefCounted", sound_create, sound_free, sound_to_string);
	add_method("Sound", "load", m_sound_load, S, T(OBJECT), 1, path, 0, NULL);
	add_method("Sound", "get_length", m_sound_get_length, C, T(FLOAT), 0, NULL, 0, NULL);
	add_method("Sound", "get_frequency", m_sound_get_frequency, C, T(INT), 0, NULL, 0, NULL);
	add_method("Sound", "get_channels", m_sound_get_channels, C, T(INT), 0, NULL, 0, NULL);

	add_class("Audio", "Object", no_instance, no_free, NULL);
	d[0] = def_int(44100);
	d[1] = def_int(2);
	add_method("Audio", "open", m_audio_open, N, T(BOOL), 2, open, 2, d);
	add_method("Audio", "close", m_audio_close, N, NO_RETURN, 0, NULL, 0, NULL);
	add_method("Audio", "is_open", m_audio_is_open, C, T(BOOL), 0, NULL, 0, NULL);
	add_method("Audio", "get_driver_name", m_audio_get_driver_name, C, T(STRING), 0, NULL, 0, NULL);
	d[0] = def_float(1.0);
	d[1] = def_bool(0);
	add_method("Audio", "play", m_audio_play, N, T(INT), 3, play, 2, d);
	add_method("Audio", "stop", m_audio_stop, N, NO_RETURN, 1, channel, 0, NULL);
	add_method("Audio", "stop_all", m_audio_stop_all, N, NO_RETURN, 0, NULL, 0, NULL);
	add_method("Audio", "is_playing", m_audio_is_playing, C, T(BOOL), 1, channel, 0, NULL);
	add_method("Audio", "set_volume", m_audio_set_volume, N, NO_RETURN, 2, volume, 0, NULL);
	add_method("Audio", "set_master_volume", m_audio_set_master_volume, N, NO_RETURN, 1, master, 0, NULL);
	add_method("Audio", "get_master_volume", m_audio_get_master_volume, C, T(FLOAT), 0, NULL, 0, NULL);
	classdb_register_constant(library, "Audio", NULL, "CHANNELS", AUDIO_CHANNELS);
}

static void register_display(void) {
	static const Arg open[] = { ARG("size", VECTOR2I), ARG("title", STRING), ARG("fullscreen", BOOL), ARG("resizable", BOOL) };
	static const Arg title[] = { ARG("title", STRING) };
	static const Arg enabled[] = { ARG("enabled", BOOL) };
	static const Arg visible[] = { ARG("visible", BOOL) };
	static const Arg ms[] = { ARG("milliseconds", INT) };
	static const Arg key_pressed[] = { ARG("key", INT), ARG("repeat", BOOL) };
	static const Arg key[] = { ARG("key", INT) };
	static const Arg text[] = { ARG("text", STRING) };
	static const Arg motion[] = { ARG("position", VECTOR2I), ARG("relative", VECTOR2) };
	static const Arg button[] = { ARG("button", INT), ARG("position", VECTOR2I) };
	static const Arg wheel[] = { ARG("delta", VECTOR2) };
	static const Arg size[] = { ARG("size", VECTOR2I) };
	static const Arg focused[] = { ARG("focused", BOOL) };
	static const Arg device[] = { ARG("device", INT) };
	static const Arg pad_button[] = { ARG("device", INT), ARG("button", INT) };
	static const Arg pad_axis[] = { ARG("device", INT), ARG("axis", INT), ARG("value", FLOAT) };
	FZVariantPtr d[3];
	add_class("Display", "Object", no_instance, no_free, NULL);
	d[0] = def_string("FizzleRT");
	d[1] = def_bool(0);
	d[2] = def_bool(0);
	add_method("Display", "open", m_display_open, N, T(BOOL), 4, open, 3, d);
	add_method("Display", "close", m_display_close, N, NO_RETURN, 0, NULL, 0, NULL);
	add_method("Display", "is_open", m_display_is_open, C, T(BOOL), 0, NULL, 0, NULL);
	add_method("Display", "get_size", m_display_get_size, C, T(VECTOR2I), 0, NULL, 0, NULL);
	add_method("Display", "set_title", m_display_set_title, N, NO_RETURN, 1, title, 0, NULL);
	add_method("Display", "get_title", m_display_get_title, C, T(STRING), 0, NULL, 0, NULL);
	add_method("Display", "set_fullscreen", m_display_set_fullscreen, N, NO_RETURN, 1, enabled, 0, NULL);
	add_method("Display", "get_screen", m_display_get_screen, C, T(OBJECT), 0, NULL, 0, NULL);
	add_method("Display", "flip", m_display_flip, N, NO_RETURN, 0, NULL, 0, NULL);
	add_method("Display", "set_cursor_visible", m_display_set_cursor_visible, N, NO_RETURN, 1, visible, 0, NULL);
	add_method("Display", "get_driver_name", m_display_get_driver_name, C, T(STRING), 0, NULL, 0, NULL);
	add_method("Display", "poll_events", m_display_poll_events, N, NO_RETURN, 0, NULL, 0, NULL);
	add_method("Display", "get_ticks", m_display_get_ticks, S, T(INT), 0, NULL, 0, NULL);
	add_method("Display", "delay", m_display_delay, S, NO_RETURN, 1, ms, 0, NULL);
	add_signal("Display", "quit_requested", 0, NULL);
	add_signal("Display", "key_pressed", 2, key_pressed);
	add_signal("Display", "key_released", 1, key);
	add_signal("Display", "text_entered", 1, text);
	add_signal("Display", "mouse_moved", 2, motion);
	add_signal("Display", "mouse_button_pressed", 2, button);
	add_signal("Display", "mouse_button_released", 2, button);
	add_signal("Display", "mouse_wheel", 1, wheel);
	add_signal("Display", "resized", 1, size);
	add_signal("Display", "focus_changed", 1, focused);
	add_signal("Display", "gamepad_connected", 1, device);
	add_signal("Display", "gamepad_disconnected", 1, device);
	add_signal("Display", "gamepad_button_pressed", 2, pad_button);
	add_signal("Display", "gamepad_button_released", 2, pad_button);
	add_signal("Display", "gamepad_axis_moved", 3, pad_axis);
}

static void register_input(void) {
	static const Arg key[] = { ARG("key", INT) };
	static const Arg button[] = { ARG("button", INT) };
	static const Arg name[] = { ARG("name", STRING) };
	static const Arg sim_key[] = { ARG("key", INT), ARG("pressed", BOOL) };
	static const Arg sim_button[] = { ARG("button", INT), ARG("pressed", BOOL), ARG("position", VECTOR2I) };
	static const Arg sim_motion[] = { ARG("position", VECTOR2I) };
	static const struct {
		const char *name;
		FZInt value;
	} keys[] = {
		{ "KEY_BACKSPACE", SDLK_BACKSPACE }, { "KEY_TAB", SDLK_TAB }, { "KEY_RETURN", SDLK_RETURN },
		{ "KEY_ESCAPE", SDLK_ESCAPE }, { "KEY_SPACE", SDLK_SPACE }, { "KEY_DELETE", SDLK_DELETE },
		{ "KEY_UP", SDLK_UP }, { "KEY_DOWN", SDLK_DOWN }, { "KEY_LEFT", SDLK_LEFT }, { "KEY_RIGHT", SDLK_RIGHT },
		{ "KEY_INSERT", SDLK_INSERT }, { "KEY_HOME", SDLK_HOME }, { "KEY_END", SDLK_END },
		{ "KEY_PAGEUP", SDLK_PAGEUP }, { "KEY_PAGEDOWN", SDLK_PAGEDOWN },
		{ "KEY_LSHIFT", SDLK_LSHIFT }, { "KEY_RSHIFT", SDLK_RSHIFT }, { "KEY_LCTRL", SDLK_LCTRL },
		{ "KEY_RCTRL", SDLK_RCTRL }, { "KEY_LALT", SDLK_LALT }, { "KEY_RALT", SDLK_RALT },
		{ "MOUSE_BUTTON_LEFT", SDL_BUTTON_LEFT }, { "MOUSE_BUTTON_MIDDLE", SDL_BUTTON_MIDDLE },
		{ "MOUSE_BUTTON_RIGHT", SDL_BUTTON_RIGHT },
	};
	char constant[16];
	int i;
	add_class("Input", "Object", no_instance, no_free, NULL);
	add_method("Input", "is_key_pressed", m_input_is_key_pressed, C, T(BOOL), 1, key, 0, NULL);
	add_method("Input", "is_mouse_button_pressed", m_input_is_mouse_button_pressed, C, T(BOOL), 1, button, 0, NULL);
	add_method("Input", "get_mouse_position", m_input_get_mouse_position, C, T(VECTOR2I), 0, NULL, 0, NULL);
	add_method("Input", "get_key_name", m_input_get_key_name, C, T(STRING), 1, key, 0, NULL);
	add_method("Input", "get_key_from_name", m_input_get_key_from_name, C, T(INT), 1, name, 0, NULL);
	add_method("Input", "get_gamepad_count", m_input_get_gamepad_count, C, T(INT), 0, NULL, 0, NULL);
	add_method("Input", "simulate_key", m_input_simulate_key, N, NO_RETURN, 2, sim_key, 0, NULL);
	add_method("Input", "simulate_mouse_button", m_input_simulate_mouse_button, N, NO_RETURN, 3, sim_button, 0, NULL);
	add_method("Input", "simulate_mouse_motion", m_input_simulate_mouse_motion, N, NO_RETURN, 1, sim_motion, 0, NULL);
	add_method("Input", "simulate_quit", m_input_simulate_quit, N, NO_RETURN, 0, NULL, 0, NULL);
	for (i = 0; i < COUNT(keys); i++) {
		classdb_register_constant(library, "Input", NULL, keys[i].name, keys[i].value);
	}
	for (i = 0; i < 26; i++) { /* KEY_A .. KEY_Z */
		snprintf(constant, sizeof(constant), "KEY_%c", 'A' + i);
		classdb_register_constant(library, "Input", NULL, constant, SDLK_A + i);
	}
	for (i = 0; i < 10; i++) { /* KEY_0 .. KEY_9 */
		snprintf(constant, sizeof(constant), "KEY_%c", '0' + i);
		classdb_register_constant(library, "Input", NULL, constant, SDLK_0 + i);
	}
	for (i = 0; i < 12; i++) { /* KEY_F1 .. KEY_F12 */
		snprintf(constant, sizeof(constant), "KEY_F%d", i + 1);
		classdb_register_constant(library, "Input", NULL, constant, SDLK_F1 + i);
	}
}

static FZObjectPtr input_object = NULL;
static FZObjectPtr audio_object = NULL;

static void initialize(void *userdata, FZInitializationLevel level) {
	if (level == FZ_INITIALIZATION_CORE) {
		register_image();
		register_sound_and_audio();
		register_display();
		register_input();
	} else if (level == FZ_INITIALIZATION_SCRIPT) {
		/* Events (and simulated input) work before a window is open. */
		if (!SDL_Init(SDL_INIT_EVENTS)) {
			ERRORF("Cannot start SDL: %s", SDL_GetError());
		}
		display_object = classdb_instantiate("Display");
		input_object = classdb_instantiate("Input");
		audio_object = classdb_instantiate("Audio");
		engine_register_singleton("Display", display_object);
		engine_register_singleton("Input", input_object);
		engine_register_singleton("Audio", audio_object);
	}
}

static void deinitialize(void *userdata, FZInitializationLevel level) {
	if (level == FZ_INITIALIZATION_SCRIPT) {
		audio_close();
		display_close();
		engine_unregister_singleton("Display");
		engine_unregister_singleton("Input");
		engine_unregister_singleton("Audio");
		object_destroy(display_object);
		object_destroy(input_object);
		object_destroy(audio_object);
		display_object = input_object = audio_object = NULL;
		SDL_Quit();
	}
	/* The classes are unregistered by the engine when the library is unloaded. */
}

FZ_EXTENSION_EXPORT FZBool fizzlert_sdl_init(FZInterfaceGetProcAddress get_proc_address, FZLibraryPtr p_library,
		FZInitialization *r_initialization) {
	FZInterfaceGetVersion get_version = (FZInterfaceGetVersion)get_proc_address("get_version");
	FZVersion version;
	get_version(&version);
	if (version.major != FZ_EXTENSION_API_VERSION_MAJOR || version.minor < 1) {
		return 0; /* needs interface 1.1 (math types, io) */
	}
	library = p_library;
#define GET_FUNCTION(m_name, m_type)                       \
	m_name = (m_type)get_proc_address(#m_name);            \
	if (!m_name) {                                         \
		return 0;                                          \
	}
	FZ_FUNCTIONS(GET_FUNCTION)
	r_initialization->minimum_initialization_level = FZ_INITIALIZATION_CORE;
	r_initialization->userdata = NULL;
	r_initialization->initialize = initialize;
	r_initialization->deinitialize = deinitialize;
	return 1;
}
