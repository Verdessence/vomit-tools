<table style="border: none;">
	<tr style="border: none;">
		<td width="80%" style="border: none;">
			<img src=src/assets/logo_wide.png alt="Vomit Editor" width="100%" />
		</td>
		<td width="20%" style="border: none;">
			<img src=src/assets/vomit-tools.png alt="Vomit Editor Logo" width="100%" />
		</td>
	</tr>
</table>
<h1 align="center">Vomit Editor</h1>
<p align="center">All in one IDE editor for Source Engine games, built in Qt.</p>
<div align="center">
	<img src=src/assets/previews/showcase.png alt="Showcase of the Map Editor in Vomit Editor" />
</div>

> [!WARNING]
> This is a fully vibe coded project, using Claude and ChatGPT. Though some decisions in development are due to my experience in Source mapping, and almost every decision by the LLM are carefully observed and tested.
## Preamble
This program was tailored to the creator's environment (Hyprland on Arch Linux w/ Kvantum), and thus most design decisions are aligned to said environment, including but not limited to:
- Limited extra windows (hyprland unfocus config)
- Compatibility with Kvantum (there was like multiple bugs relating to blur)

This does not mean the program only works in said environment, but I cannot guarantee 100% compatibility with your system, especially with Windows users.
## Features
<h3><img src="src/assets/soundscape-icon.svg" height="24" align="top"> Soundscape Editor</h3>
<div align="center">
	<img src=src/assets/previews/sound.png alt="Showcase of the Sound Editor in Vomit Editor" />
</div>

Soundscape/Soundscript editor with sound preview, easily configurable like keyvalues
- Easier interface with descriptions and simplified text
- Soundscape checks via lint for easier troubleshooting
- Preview sound states dependent on which play button is played
- Generate or list manifests
<h3><img src="src/assets/skybox-icon.svg" height="24" align="top"> Skybox Editor</h3>
<div align="center">
	<img src=src/assets/previews/skybox.png alt="Showcase of the Skybox Editor in Vomit Editor" />
</div>

Skybox Editor with skybox preview, guides, w/ smart selection
- Import HDRI/`.exr`
- View the skybox as is in a 3d space
- Linter for troubleshooting
- VMT previews for more complex 2d skyboxes
- Test Patterns so you can easily make your own in another program <!-- let me export this also cuh -->

<h3><img src="src/assets/texture-icon.svg" height="24" align="top"> VTFEdit</h3>
<div align="center">
	<img src=src/assets/previews/vtf.png alt="Showcase of the VTF Editor in Vomit Editor" />
</div>

normally i'd call this VomiTFEdit but we're dragging with this one<br>
Brought VTFEdit to this household to fit the IDE concept
- Features from [MareTF](https://github.com/craftablescience/MareTF) and [VTFEdit++](https://github.com/ficool2/VTFLib)
	- sorry guys
- CLI
- Ability to preview materials from the associated VMT

<h3><img src="src/assets/detail-icon.svg" height="24" align="top"> Detail Editor</h3>
<div align="center">
	<img src=src/assets/previews/detail.png alt="Showcase of the Detail Editor in Vomit Editor" />
</div>

Easily edit a `detail.vbsp` file for your mods or for your maps, with 3D preview and easier sprite bound creation

<h3><img src="src/assets/particle-icon.svg" height="24" align="top"> Particle Editor</h3>
<div align="center">
	<img src=src/assets/previews/particle.png alt="Showcase of the Particle Editor in Vomit Editor" />
</div>

Create your own particles.... What else is there to say? Goodbye running `-tools`? probably
- Everything the particle editor got except for anything outside of SDK and Counter-Strike Source
- Insert models for reference and bone attachments
- Move Control Points in 3D via Gizmos
- Easily search for particles inside `.pcf`s
- Generate manifests

<h3><img src="src/assets/model-icon.svg" height="24" align="top"> Model Viewer</h3>
<div align="center">
	<img src=src/assets/previews/model.png alt="Showcase of the Model Editor in Vomit Editor" />
</div>

There's so much shit going on in there I don't even know what's in there
- Export a Model to VMF, decomposing the mesh into brushes via convex decomposition @ CoACD
- CLI

<h3><img src="src/assets/archive-icon.svg" height="24" align="top"> Archive Viewer</h3>
<div align="center">
	<img src=src/assets/previews/bsp.png alt="Showcase of the Archive Viewer in Vomit Editor" />
</div>

what else is there to note of the bsp/vpk viewer lol
- If available, preview stripper additions and modifications
- Preview and decompile maps easily while using the BSP's packed assets

<h3><img src="src/assets/script-icon.svg" height="24" align="top"> Script Editor</h3>
<div align="center">
	<img src=src/assets/previews/script.png alt="Showcase of the Script Editor in Vomit Editor" />
</div>

Preview and edit strippers easily
- Glorified text editor with syntax highlighting and completion
- Check for Problems
<h3><img src="src/assets/map-icon.svg" height="24" align="top"> Map Editor</h3>
<div align="center">
	<img src=src/assets/previews/map.png alt="Showcase of the Map Editor in Vomit Editor" />
</div>

you know who it is
- yeah buddy there's most of hammer++ features in here
	- sorry man
- dude there's like a bajillion additions i dont even know anymore
- more tools (spline tool, brush/edit mode, terrain generator)
- more complex and friendlier properties tab
	- lighting tab with extra stuff like shadows and tonemap and cc and env sun and light env properties
	- easily switch between multiple fogs
	- check for problems
	- screenspace general preview
- ortho camera
- door and rotating lip and angle and dir preview
- import strippers as user group

<h3><img src="src/assets/hud-icon.svg" height="24" align="top"> HUD Editor</h3>
<div align="center">
	<img src=src/assets/previews/hud.png alt="Showcase of the HUD Editor in Vomit Editor" />
</div>

Configure `client/sourcescheme.res` and other resource files for your custom huds
- Preview window
- Easily trace which element is using which property in the scheme

<h3><img src="src/assets/demo-icon.svg" height="24" align="top"> Demo Viewer</h3>
<div align="center">
	<img src=src/assets/previews/demo.png alt="Showcase of the Demo Viewer in Vomit Editor" />
</div>

> [!WARNING]
> May not look 1:1 to demos played in-game, but that's what you really get from extracting .dem data

Preview demos easily
- doesn't FUCKING crash or reload demos when moving the ticks around
- More granular controls for easier viewing
- Camera paths to see map hotspots and common paths
- Extract voice chat snippets

## Credits/Licenses
- [craftablescience](https://github.com/craftablescience): MareTF, VPKEdit inspirations
- [ficool2](https://github.com/ficool2): VTFEdit++, Hammer++ inspirations
- [Valve Developer Community](https://developer.valvesoftware.com) and the [Source SDK 2013](https://github.com/ValveSoftware/source-sdk-2013): format facts and behaviour
- [Neil "Jed" Jedrzejewski](https://github.com/NeilJed), [Ryan "Nem(esis)" Gregg](https://nemstools.github.io/): [VTFEdit Icon](https://developer.valvesoftware.com/wiki/File:Icon-VTFEdit.png), [GCFScape Icon](https://developer.valvesoftware.com/wiki/File:Gcfscape_icon.png)

vomit-tools is GPL-3.0-or-later; see [LICENSE](LICENSE). It's built with:

| Library | What for | License |
|---|---|---|
| [Qt 6](https://www.qt.io) | the app | LGPL-3.0-only |
| [sourcepp](https://github.com/craftablescience/sourcepp) (vpkpp, kvpp) | VPKs and other archives | MIT |
| [BufferStream](https://github.com/craftablescience/BufferStream), [half](https://half.sourceforge.net), [hat-trie](https://github.com/Tessil/hat-trie), [miniz](https://github.com/richgel999/miniz) | sourcepp's support code | MIT |
| [libtomcrypt](https://github.com/libtom/libtomcrypt), [libtommath](https://github.com/libtom/libtommath) | sourcepp's support code | Unlicense |
| [minizip-ng](https://github.com/zlib-ng/minizip-ng), [zlib-ng](https://github.com/zlib-ng/zlib-ng) | zip archives (BSP pakfiles) | Zlib |
| [Zstandard](https://github.com/facebook/zstd) | compression | BSD-3-Clause |
| [bzip2](https://sourceware.org/git/bzip2.git) | compression | bzip2-1.0.6 |
| [liblzma](https://github.com/tukaani-project/xz) (XZ Utils) | compression | 0BSD |
| PPMd (from [7-Zip](https://github.com/ip7z/7zip)) | compression | Public domain |
| [miniaudio](https://github.com/mackron/miniaudio) | sound playback | Unlicense OR MIT-0 |
| [libopus](https://opus-codec.org) | demos' Steam voice | BSD-3-Clause |
| [CELT](https://downloads.xiph.org/releases/celt/) 0.11.3 | demos' vaudio_celt voice | BSD-2-Clause |
| [stb](https://github.com/nothings/stb) | reading, writing, resizing and DXT-compressing images | MIT OR Unlicense |
| [CoACD](https://github.com/SarahWeiii/CoACD) | model to VMF: convex decomposition | MIT |
| [CDT](https://github.com/artem-ogre/CDT) | CoACD's triangulation | MPL-2.0 |
| [spdlog](https://github.com/gabime/spdlog) (with its bundled fmt) | CoACD's logging | MIT |
| [V-HACD](https://github.com/kmammou/v-hacd) | model to VMF: voxel decomposition | BSD-3-Clause |
| [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols) | the map view's mouselook on Wayland | MIT |
| [Box3D](https://github.com/erincatto/box3d) | the map viewer's physics tool | MIT |
| [libjxl](https://github.com/libjxl/libjxl) | JPEG XL picture caches and saved pictures | BSD-3-Clause |
| [Brotli](https://github.com/google/brotli), [Highway](https://github.com/google/highway), [skcms](https://github.com/google/skcms) | libjxl's support code (where libjxl is built with the app) | MIT, Apache-2.0, BSD-3-Clause |
| [libavif](https://github.com/AOMediaCodec/libavif) | saving AVIF pictures (Linux, the system's) | BSD-2-Clause |
| [libaom](https://aomedia.googlesource.com/aom), [dav1d](https://code.videolan.org/videolan/dav1d), [rav1e](https://github.com/xiph/rav1e), [SVT-AV1](https://gitlab.com/AOMediaCodec/SVT-AV1), [libyuv](https://chromium.googlesource.com/libyuv/libyuv) | libavif's AV1 codecs and colour conversion, as the system built it | BSD-2-Clause, BSD-3-Clause-Clear, BSD-3-Clause |

CoACD also carries nanoflann (BSD-2-Clause), Bullet's convex hull (Zlib), QuickHull (public
domain) and Sobol sequence routines (LGPL-3.0-only); CDT carries William C. Lenthe's robust
predicates (BSD-3-Clause).
## Building
### Linux
```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
./build/src/app/vomit-tools
```
### Windows (MSVC)
> [!WARNING]
> untested

With Visual Studio 2022 and Qt for `msvc2022_64`:

```bat
cmake -S . -B build -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
cmake --build build --config Release
cmake --install build --config Release --prefix dist
```

`dist` is then self-contained: `cmake --install` runs `windeployqt`.

### Windows, cross-compiled from Linux

Use [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) with Qt's `llvm_mingw` Windows build and a
Linux Qt of the same version for the host tools. Instructions are in
[cmake/toolchains/llvm-mingw-x86_64.cmake](cmake/toolchains/llvm-mingw-x86_64.cmake).