# Darkest of Days: black screen fix for modern AMD GPUs

On AMD cards from GCN onwards (tested on an RX 7900 XTX, driver 32.0.31041.1004),
Darkest of Days shows the menu fine but turns black with audio as soon as a
level starts. This repository has the root cause and a drop-in fix.

## Install

1. Download `dist/opengl32.dll` (or build it, see below).
2. Copy it next to `darkestofdays.exe`.
3. Play.

The fix writes
`dod_glfix.log` next to the exe so you can confirm it is active.

## Cause

At level start the game renders a lighting pass like this:

```
glPushAttrib(GL_POLYGON_BIT | GL_ENABLE_BIT | GL_SCISSOR_BIT);
glEnable(GL_DEPTH_BOUNDS_TEST_EXT);
glDepthBoundsEXT(0.99944, 0.99948);
... draw ...
glPopAttrib();
```

The [EXT_depth_bounds_test](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_depth_bounds_test.txt)
spec puts the enable in the `enable` and `depth-buffer` attribute groups (and the bounds in
`depth-buffer`), so `glPopAttrib` must switch the test off again. AMD's current
OpenGL driver does not: blend and scissor are restored, the depth bounds test
stays on with the tiny range. The game never disables it explicitly, so every
later fragment is tested against a stored depth of 1.0 (the clear value), fails,
and nothing is drawn for the rest of the level.

The old TeraScale driver branch (HD 2000 to HD 6000) handled this correctly,
which is why the game worked on those cards.

How this was found: an apitrace capture of the black screen replays black on
the same card; all shaders compile and link, state dumps around draws look sane,
but the depth buffer stays at 1.0 even after the colour-masked depth pre-pass.
Bisecting the GL state showed `GL_DEPTH_BOUNDS_TEST_EXT` still enabled after the
matching `glPopAttrib`. A standalone 30-line push, enable, pop test reproduces it
on the driver for `GL_ENABLE_BIT`, `GL_DEPTH_BUFFER_BIT` and `GL_ALL_ATTRIB_BITS`.

# The issue has been reported to AMD
If a future driver fixes glPopAttrib, the proxy can stay installed: it only restores the state a correct driver already restores, so it becomes a harmless no-op.

## Fix

`glfix/` builds a proxy `opengl32.dll`. All 368 exports forward to the system
`opengl32.dll`. For the black screen, `glPushAttrib`/`glPopAttrib` are wrapped: on push it saves
the depth bounds enable and range, and after the real pop it restores them.
`glNewList`/`glEndList` are watched so pushes compiled into display lists don't
desync the shadow stack. `glGetString` and `wglGetProcAddress` are also wrapped,
for the geometry shader emulation on Mesa (see below); on a driver that has
`GL_EXT_geometry_shader4` they pass everything through.

Set `DOD_GLFIX_REAL_OPENGL32` to another `opengl32.dll` path to chain the fix
in front of a different wrapper (for example apitrace).

## Build

```
sudo apt install gcc-mingw-w64-i686   # or MSYS2 mingw-w64-i686-gcc
glfix/build.sh                          # -> glfix/build/opengl32.dll
```

GitHub Actions builds the DLL on every push and pull request (download it from the run's
artifacts). Pushing a tag such as `v1.1` also publishes a release with `opengl32.dll`
and `SHA256SUMS.txt`.

# Missing smoke, dust and sparks on Mesa (Linux)

Under Wine or Proton on Mesa (AMD and Intel on Linux), the game simulates its
APEX smoke, dust and spark particles but never draws them. It draws those
sprites with geometry shaders, and only when `GL_EXTENSIONS` lists
`GL_EXT_geometry_shader4` (checks in the exe at 0x4F8A90, used at 0x50CD96 when
loading shaders and at 0x48E995 when drawing). NVIDIA's driver still has that
2008 extension; Mesa has only core geometry shaders (OpenGL 3.2).

`glfix/gs4.c` emulates the extension on top of core geometry shaders:

* `glGetString(GL_EXTENSIONS)` also lists `GL_EXT_geometry_shader4` when the
  driver has OpenGL 3.2 or newer but not the extension;
* geometry shader sources are rewritten as GLSL 1.50 compatibility shaders
  (`glfix/gs_translate.c`: `varying in` to `in`, `gl_PositionIn[i]` to
  `gl_in[i].gl_Position` and so on, and `layout` lines for the input and output
  types); every other shader and call passes through unchanged;
* `glProgramParameteriEXT`/`ARB` and `glFramebufferTexture*EXT`/`ARB` map to
  their core equivalents. The game never fetches `glProgramParameteriEXT` on
  Mesa, so when a program gets no layout, it is read from the shader: points in
  (the shaders only read vertex 0), a triangle strip out, with the number of
  `EmitVertex()` calls as the vertex limit.

It switches itself off when the driver has the real extension or lacks OpenGL
3.2; `DOD_GLFIX_NO_GS4=1` turns it off by hand. `dod_glfix.log` reports how many
geometry shaders were compiled and linked, and any that failed.

Three of the game's skinned, instanced vertex shaders also need Mesa's
`allow_glsl_120_subset_in_110=true` (for example in the game's environment in
Lutris, or `allow_glsl_120_subset_in_110=true %command%` as Steam launch
options): they multiply integers by floats without a `#version` line, which
NVIDIA accepts and the GLSL 1.10 standard does not. (`force_glsl_version=120`
instead made the game crash at the main menu.)

Tests, not part of the DLL: `glfix/gs_test.c` translates the game's shaders and
draws one particle with Mesa on Linux (EGL); `glfix/gs4_wintest.c` does the same
through the built proxy under Wine, with and without the layout calls.
