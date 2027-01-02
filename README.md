<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/logo/pulsepath-logo-for-dark-background.svg">
  <img alt="PulsePath" src="assets/logo/pulsepath-logo-for-light-background.svg" height="90">
</picture>

A vector drawing program for Windows that moves to music. You draw shapes on a canvas, and nodes beside it decide how they look, repeat, bend and react to whatever your computer is playing. Any setting can go on the Properties panel and be learned by a MIDI knob.

## Get it

Download the installer from [Releases](https://github.com/jacobmesick/Pulsepath/releases/latest) and run it. It needs no administrator password.

Windows may say "Windows protected your PC", because the installer isn't signed yet. Choose **More info**, then **Run anyway**.

It needs 64-bit Windows 10 or newer and a graphics card with OpenGL 4.2. AMD, Intel and NVIDIA all do; most PCs from about 2013 on have it.

## Using it

- **Draw**: Pen (P), Rectangle (R), Ellipse (E), Polygon (G), Star (S). Each object wires itself into the picture.
- **Edit points**: A. Double-click a line to add a point, or a point to switch between sharp and smooth.
- **Nodes**: press Tab or right-click the graph. Drag from one pin to another to wire them. Drop a wire on empty space to choose what comes next. Drop it on an input or wire that is already in use to take its place.
- **Select**: Ctrl+A selects everything in the canvas or the nodes, whichever you used last. Ctrl+Shift+A or Esc clears it. Dragging from an empty spot selects what is inside the box.
- **Align and space**: the row above the canvas lines shapes up with each other or with the canvas, and spaces them with even gaps or an exact one. It uses each shape's resting position, without the motion that music adds. A shape whose own X or Y is wired stays put, and the others line up with it.
- **Groups**: select nodes or shapes and press Ctrl+G (Ctrl+Shift+G ungroups). Double-click a group's title to switch between one small box and a labeled frame around its nodes. Right-click the title to rename or color it. Right-click a setting inside and choose Show on group to keep it on the closed box. On the canvas a closed group moves, resizes and turns as one shape; double-click it to reach a shape inside.
- **Palette**: click a swatch for the fill of what is selected, right-click for its outline. Double-click a swatch to change it, or drag it onto any color setting. Palettes has ready-made ones and saves your own. The Palette and Palette Spread nodes read the same swatches, so changing the palette recolors everything wired to them.
- **Selected node and Properties panels**: Selected node shows every setting of what you picked. Properties holds the ones you want at hand. Select a node and click the circle beside a setting. Then click **Learn MIDI** and move a knob.
- **Layout**: View > Layout puts the nodes beside or below the canvas (Ctrl+1, Ctrl+2, Ctrl+3). Or drag any panel by its name and drop it on the gold guides. PulsePath remembers it.
- **Sound**: it follows your default speakers. The Audio menu has other sources and a test beat.
- **Output only**: F11 shows just the picture, full screen. Esc returns.
- **Live output**: PulsePath appears as a Spout source in Resolume, HeavyM and OBS (OBS needs its [Spout2 plugin](https://github.com/Off-World-Live/obs-spout2-plugin)). It sends the canvas at full size, without the interface. The Output menu turns it off or leaves the background out.
- **Replay**: the last minute of canvas and sound is always in memory. F5, F6, F7 and F8 save the last 15, 30, 45 or 60 seconds as an MP4 in Videos\PulsePath. The Replay menu does the same, and can wait for a MIDI pad. It uses the graphics card's own encoder (NVENC on NVIDIA).
- **Points as nodes**: with the Edit points tool (A), select one or more points and right-click to add them as nodes, one each or one that moves them together. X, Y and the handles can then be typed, wired to the music or learned by a MIDI knob. Deleting a point takes its wires and controls with it.
- **Import**: File > Import drawing (Ctrl+I), or drop a file on the canvas or on a node. It reads .svg, .ai, .pdf, .eps, .ps and .cdr (CorelDRAW). The drawing is kept inside the scene, and the program says what it could not bring in. Text and pictures are always left out, so turn text into curves before saving the file. Mesh gradients, soft masks and effects such as lenses and blurs are left out too, and only the first page is used.
- **Copy, paste and combine**: Ctrl+C, Ctrl+X and Ctrl+V work on the canvas and in the node graph. Select two or more objects and right-click to unite, subtract, intersect or exclude them. That adds a Combine node, so the originals stay editable.
- **Point nodes**: with the edit points tool, select one or more points and right-click to give each its own node, with its place and its handles as numbers that can be wired or moved by MIDI.
- **Export**: File > Export SVG or PNG saves the current moment.
- **Wallpaper Engine**: File > Add to Wallpaper Engine makes a live wallpaper that moves to your music, and puts it straight in its Installed list. What is on the Properties panel becomes the wallpaper's settings, and so do the background color and every MIDI Knob and MIDI Note node, because a controller can't reach a wallpaper. They start where they stood when you exported. Without Wallpaper Engine on the same computer, Export wallpaper folder writes the files; drag `index.html` onto Create Wallpaper in its editor.

## Status

| Part | State |
|---|---|
| Drawing, point editing, node graph, animation, math, logic | Working |
| Desktop audio, beat detection | Working |
| Properties panel and MIDI Learn | Working, not yet tried with a physical controller |
| Color palette, including .gpl files from Inkscape and GIMP | Working |
| SVG import | Working. Compared with a browser on about 1,100 real files |
| AI, PDF and EPS import | Working. Compared with Ghostscript and Poppler on about 150 real files |
| CDR import | Working. Compared with CorelDRAW's own previews on about 65 real files, from version 2 to the recent ones |
| SVG and PNG export | Working. Combine keeps true curves; Offset turns them into fine straight segments |
| Spout output | Working. Checked on Windows with a software graphics driver, not yet with Resolume, OBS or HeavyM |
| NDI output | Not planned unless another computer has to receive the picture |
| Replay buffer (15, 30, 45, 60 s) | Working. Checked on Windows with Windows' own encoder, not yet with NVENC |
| Wallpaper Engine export | Working. Used in Wallpaper Engine itself |

## Building

Needs CMake 3.24+, Python 3 and Clang. Libraries download by themselves at pinned versions.

Windows, with Visual Studio 2022 or newer and its "C++ Clang tools" component, from the "x64 Native Tools" prompt. The first build takes a while because it includes Skia:

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
    cmake --build build
    ctest --test-dir build

From Linux, for Windows (`clang`, `mingw-w64`, `ninja-build`):

    cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-windows-cross.cmake
    ninja -C build

The installer is made with [NSIS](https://nsis.sourceforge.io), on Windows or Linux:

    makensis -DVERSION=0.8.0 -DEXE=<full path to PulsePath.exe> -DOUT=<full path to the installer to write> installer/pulsepath.nsi

## Where things are

- `src/core`: shapes, node library (`nodes.cpp`), graph, audio analysis, SVG. No window or graphics card needed, so this is what the tests cover.
- `src/app`: the interface. `renderer.cpp` is the only file that draws with Skia.
- `src/io`: desktop audio, MIDI input, Spout output and the replay buffer.
- `src/import` and `third_party/libcdr`: reading drawings from other programs.
- `src/wallpaper`: plays a scene inside Wallpaper Engine, using the same nodes built for the browser. After changing `src/core`, run `tools/wallpaper_engine_js.py build` (needs [Emscripten](https://emscripten.org)); a test fails until you do.

To add a node, add one entry to `src/core/nodes.cpp`. It appears in the menu, the graph, the panel, MIDI Learn and saved files with no other changes.

The licenses of the libraries and the font PulsePath uses are in `installer/third-party-licenses.txt`.
