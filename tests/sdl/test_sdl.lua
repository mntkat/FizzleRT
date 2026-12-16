-- The SDL extension (extensions/sdl), run by the test program with SDL's dummy video and audio
-- drivers, so no window opens and no sound plays. __testOutput is a folder to write files in.
local function eq(a, b, what)
	if a ~= b then error((what or "value") .. ": expected " .. tostring(b) .. ", got " .. tostring(a), 2) end
end
local function near(a, b, what)
	if math.abs(a - b) > 0.02 then error((what or "value") .. ": expected " .. tostring(b) .. ", got " .. tostring(a), 2) end
end
local function pixel(image, x, y)
	return image:call("get_pixel", { Vector2i.new(x, y) }):asColor()
end
local RED, GREEN, BLUE = Color.new(1, 0, 0, 1), Color.new(0, 1, 0, 1), Color.new(0, 0, 1, 1)
local out = __testOutput

-- Images: pixels, rectangles, saving and loading
local img = NativeObject.callStatic("Image", "create", { 4, 3 }):asReference()
eq(img:getClass(), "Image")
local size = img:call("get_size", {}):asVector2i()
eq(size.x, 4) eq(size.y, 3)
near(pixel(img, 1, 1).a, 0, "a new image is transparent")
img:call("fill", { RED })
near(pixel(img, 1, 1).r, 1)
img:call("set_pixel", { Vector2i.new(0, 0), BLUE })
img:call("fill_rect", { Rect2i.new(2, 0, 2, 3), GREEN })
near(pixel(img, 0, 0).b, 1, "set_pixel")
near(pixel(img, 3, 2).g, 1, "fill_rect")
near(pixel(img, 1, 2).r, 1, "outside fill_rect")
eq(img:toString(), "<Image 4x3>")
for _, ext in ipairs({ "png", "bmp" }) do
	local path = out .. "/sdl_test." .. ext
	eq(img:call("save", { path }):asBool(), true, "save " .. ext)
	local back = NativeObject.callStatic("Image", "load", { path }):asReference()
	eq(back:call("get_width", {}):asInt(), 4, ext)
	near(pixel(back, 0, 0).b, 1, ext .. " pixel")
	near(pixel(back, 3, 2).g, 1, ext .. " pixel")
end

-- Drawing: alpha blending, regions, scaling, key_out, duplicate
local canvas = NativeObject.callStatic("Image", "create", { 8, 8 }):asReference()
canvas:call("fill", { Color.new(1, 1, 1, 1) })
local shade = NativeObject.callStatic("Image", "create", { 2, 2 }):asReference()
shade:call("fill", { Color.new(0, 0, 0, 0.5) })
canvas:call("draw", { shade, Vector2i.new(1, 1) })
near(pixel(canvas, 1, 1).r, 0.5, "blended")
near(pixel(canvas, 0, 0).r, 1, "outside the drawn image")
canvas:call("draw_region", { img, Rect2i.new(2, 0, 2, 2), Vector2i.new(5, 5) })
near(pixel(canvas, 5, 5).g, 1, "draw_region")
canvas:call("draw_scaled", { img, Rect2i.new(0, 4, 8, 4) })
near(pixel(canvas, 7, 7).g, 1, "draw_scaled")
near(pixel(canvas, 0, 7).r, 1, "draw_scaled")
local copy = img:call("duplicate", {}):asReference()
copy:call("key_out", { RED })
near(pixel(copy, 1, 1).a, 0, "key_out")
near(pixel(img, 1, 1).a, 1, "the original is unchanged")

-- The display, on the dummy video driver
local Display = NativeObject.getService("Display")
local Input = NativeObject.getService("Input")
eq(Display:call("is_open", {}):asBool(), false)
eq(Display:call("open", { Vector2i.new(64, 48), "test" }):asBool(), true)
eq(Display:call("get_driver_name", {}):asString(), "dummy")
eq(Display:call("get_title", {}):asString(), "test")
local screen = Display:call("get_screen", {}):asReference()
eq(screen:call("get_size", {}):asVector2i().x, 64)
screen:call("fill", { BLUE })
screen:call("draw", { img, Vector2i.new(10, 10) })
Display:call("flip", {})
near(pixel(screen, 13, 12).g, 1)

-- Events, through simulated input (math values reach handlers as Variant boxes)
local keys, released, buttons, moved, quit = {}, {}, {}, nil, false
Display:connect("key_pressed", function(key, rep) keys[#keys + 1] = key end)
Display:connect("key_released", function(key) released[#released + 1] = key end)
Display:connect("mouse_button_pressed", function(button, pos) local p = pos:asVector2i() buttons[#buttons + 1] = { button, p.x, p.y } end)
Display:connect("mouse_moved", function(pos, rel) moved = pos:asVector2i() end)
Display:connect("quit_requested", function() quit = true end)
local A = Input:call("get_key_from_name", { "A" }):asInt()
Input:call("simulate_key", { A, true })
Input:call("simulate_key", { 1073741906, true }) -- the up arrow
Input:call("simulate_mouse_motion", { Vector2i.new(5, 6) })
Input:call("simulate_mouse_button", { 1, true, Vector2i.new(7, 8) })
Display:call("poll_events", {})
eq(keys[1], A, "key_pressed")
eq(keys[2], 1073741906)
eq(Input:call("is_key_pressed", { A }):asBool(), true)
eq(Input:call("is_mouse_button_pressed", { 1 }):asBool(), true)
eq(buttons[1][1], 1) eq(buttons[1][2], 7) eq(buttons[1][3], 8)
eq(moved.x, 5)
eq(Input:call("get_mouse_position", {}):asVector2i().y, 8)
eq(Input:call("get_key_name", { A }):asString(), "A")
Input:call("simulate_key", { A, false })
Input:call("simulate_quit", {})
Display:call("poll_events", {})
eq(released[1], A, "key_released")
eq(Input:call("is_key_pressed", { A }):asBool(), false)
eq(quit, true, "quit_requested")

-- Closing empties the screen image the script still holds
Display:call("close", {})
eq(Display:call("is_open", {}):asBool(), false)
eq(screen:toString(), "<Image empty>")
local ticks = NativeObject.callStatic("Display", "get_ticks", {}):asInt()
NativeObject.callStatic("Display", "delay", { 20 })
eq(NativeObject.callStatic("Display", "get_ticks", {}):asInt() >= ticks + 15, true, "delay")

-- Audio, on the dummy audio driver: a generated half-second WAV
local function u32(n) return string.char(n % 256, math.floor(n / 256) % 256, math.floor(n / 65536) % 256, math.floor(n / 16777216) % 256) end
local function u16(n) return string.char(n % 256, math.floor(n / 256) % 256) end
local rate, frames = 8000, 4000
local samples = {}
for i = 1, frames do samples[i] = u16(math.floor(math.sin(i / 8) * 8000) % 65536) end
local data = table.concat(samples)
local wav = "RIFF" .. u32(36 + #data) .. "WAVEfmt " .. u32(16) .. u16(1) .. u16(1) .. u32(rate) .. u32(rate * 2) .. u16(2) .. u16(16) .. "data" .. u32(#data) .. data
local f = assert(io.open(out .. "/sdl_test.wav", "wb")) f:write(wav) f:close()
local sound = NativeObject.callStatic("Sound", "load", { out .. "/sdl_test.wav" }):asReference()
near(sound:call("get_length", {}):asFloat(), 0.5, "sound length")
eq(sound:call("get_frequency", {}):asInt(), 8000)
local Audio = NativeObject.getService("Audio")
eq(Audio:call("open", {}):asBool(), true)
eq(Audio:call("get_driver_name", {}):asString(), "dummy")
local ch = Audio:call("play", { sound, 0.5 }):asInt()
eq(ch >= 0, true, "play")
eq(Audio:call("is_playing", { ch }):asBool(), true)
local loop = Audio:call("play", { sound, 1.0, true }):asInt()
eq(loop ~= ch, true)
Audio:call("stop", { ch })
eq(Audio:call("is_playing", { ch }):asBool(), false, "stopped")
NativeObject.callStatic("Display", "delay", { 700 }) -- longer than the sound
eq(Audio:call("is_playing", { loop }):asBool(), true, "a looping sound keeps playing")
eq(Audio:call("play", { sound }):asInt(), ch, "a stopped channel is free again")
Audio:call("stop_all", {})
Audio:call("close", {})
eq(Audio:call("is_open", {}):asBool(), false)
print("ok   sdl lua")
