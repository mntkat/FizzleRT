# Third-party code

- `SDL3`: [SDL](https://github.com/libsdl-org/SDL) 3.4.22 (tag `release-3.4.22`), zlib license
  (`SDL3/LICENSE.txt`). The release tree, without `test`, `examples`, `Xcode`, `VisualC` and
  `VisualC-GDK`, which FizzleRT's build does not use (keep `SDL_TESTS` and `SDL_EXAMPLES` off).
  Built by `CMakeLists.txt` as a shared library for the SDL extension (`extensions/sdl`).

Lua 5.1.5 is in `FizzleRT/lua5.1.5-main`.
