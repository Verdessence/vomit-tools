# Changelog

## 0.99.3 — ok i guess i can shortlaunch this one (2026-12-09)
### General
- added an open button because im fat and lazy to go file > open > file
- updated readme with updated info
- home tab's recent and continue are now two tabs of one card, open moved to its footer
- one export form for every picture saved (format, lossless, quality, effort), saved in the background w/ a progress window
- preferences: map presets now fill every page that shares them, and each workspace's open only shows its own file types
### Map Editor
- terrain generator implementation
    - generate terrain from landforms and their types with displacements
    - create terrain with block tool w/ preview
    - granular controls for most landform types
    - granular cave/river/canyon system control with spline tool
    - import heightmaps w/ guesses of what landform and type it is
- height map converter (tools > height map converter)
    - export displacements (selected or the whole map) as a height map
    - convert height maps between png (16-bit too), pgm, tga, bmp, jpg, r16 and raw
    - resize, stretch to the whole range, invert, flip
    - also in the cli: `map heightmap` and `map heightmap-convert`
- compacted block tool tab to categorize
- added a new tab for properties: info
    - map info, materials, bounds, entity, contents, bla bla bla
- added visgroup idfk why i forgot lol
- compacted light tab
- texture dirs no longer r capitalized
- texture browser can filter by the materials' %keywords
- visibility implementation
    - preview areaportals, occluders, and visclusters to see if your optimization is working
- ported the 3d slice feature from demo tool to map editor to work on 2d views instead
- propper implementation
- radar generator (map > radar generator)
    - draws a cs:s radar from above, layout or textured, and saves the overview and its files
- lighting preview bakes a rough draft first on big maps so you're not staring at nothing
- select tool's box has the block tool's handles now (drag sides/corners, drag inside to move, esc to undo a pull)
- brush edit got cut ring and merge vertices sections, plus a right click menu blender style
- object properties
    - outputs sort by their headers, tab completes in key lines
    - worldspawn's skyname lists the game's skies
- new entities get their class's default keys and flags
- carve only takes out what actually overlaps, primitives get made in the view you drew them in
- instances whose file can't be read show as a grey box like hammer++
- 2d views draw hammer's handles, 3d view labels entities near the camera, wireframe uses mat_wireframe colours
- edit mode's tools are on the tool bar now (only in edit mode)
- improved performance via:
    - particle systems out of sight don't redraw the view every frame
    - particles and animated props only worked out when in view (ze_lifeforms went from 227 ms a frame to ~15), demo viewer too
- dry run implementation of logic preview
    - move around the map blender style 
        - walks like the game's player per game (cs:s, hl2, tf2, gmod), jumps, crouches and fall damage included
        - the player model shows in the 2d views where you are
        - no collision for props yet
    - see the game_text, fall damage, and entities be executed
        - vscript preview soon
        - entity log
- attempted to make things consistent by adding go to <...> for respective tools (particles, models, textures, soundscapes, skybox, scripts)
### Particle Editor
- control points set on an instance reach its children, stopping a system stops its children's emitters too
### Script Editor
- tab completion cycles through the suggestions

## 0.99.2 — The Can We Optimize This (2026-12-03)
### General
- moved the readers for files from outside (demos, compiled maps, VTFs, compiled shaders) and whole lighting bakes to rust, so a broken or hostile file can't crash the app (b928248, 54c71ef, ccc6922)
- added a home tab (e0d889b, e218887)
    - each workspace now has its own home tab with relevant info (e0d889b, f4f84db)
- replaced placeholder icons with custom made ones, courtesy of Nemesis for vtf and archive icons (e0d889b)
- added discord rpc (2e54cd2)
- added onboarding for quick setup (e0d889b)
- view > file tree hides the file tree, view > panes lists the current tab's panes (e0d889b)
- text files preview as their lines; sound previews get a playhead, pause and loop (e2c6dd0)
- closing any tab gives its memory back to the system (9c91900)
- crash logs keep a stack even when the crash jumped to a broken pointer (799fcbe)
### Map Editor
- improved performance via:
    - frustum culling worked out once per view instead of for every box (b9ac1b2)
    - particle systems stepped on several threads (b9ac1b2)
    - lighting after an edit: a moved prop is lit again only where its shadow falls, and editing only lights reuses the last bake's tracer (b928248)
- QOL improvements on object properties tab (b9ac1b2)
    - keys and outputs grouped by the base class that declared them
    - help tab for quick reference
    - (outputs) autocomplete, copy pasting, cutting, and duplication
    - (outputs) can be shown and edited as text instead, as a json array, with mistakes shown per line as you type
    - reorganized tabs so flags is after inputs
- compacted some tabs properties (new objects and the building generator lay fields two to a row) (b9ac1b2)
- merged face edit and textures tab (b9ac1b2)
- enabled animations for models (b9ac1b2)
- coloured icons, by what each is for (a preference) (b9ac1b2)
- particle systems turn with the entity they sit on; DecalModulate and Modulate blend like in game (b9ac1b2)
- saving goes through a temporary file and keeps the 3D camera (b9ac1b2)
- compiled maps (`.bsp`) open as normal editable maps and save as VMF (bc6742c)
    - protected maps are recovered (decoy entity lumps, zeroed brush sides, noisy planes, shuffled materials...), what comes back put in a "Recovered by vomit-tools" visgroup
    - maps missing their server-only entities get them guessed
    - file > open > compiled map without recovery reads a map as stored
### Demo Viewer
- improved performance via:
    - a tab in the background for 30 seconds lets go of its map, textures, models, particles and sounds (9c91900)
    - decoded sounds share one memory budget across every open demo (9c91900)
    - players posed on several threads, and only the ones the camera can see (9c91900)
- added search function for chats, finding lines in the whole demo (upcoming ones faded) (9c91900)
### Model Viewer
- moved browse models to home tab (e0d889b)
- improved performance via: (3fb00a2)
    - browser pictures drawn on several threads, and file info shown without reading the model
    - vertex buffer built once per model instead of every frame, and the bone names overlay only drawn when there are names to show
- sequences now automatically play on select (3fb00a2)
### VTFEdit
- changed vtf backend to rust (54c71ef)
- animated gifs, pngs, webps and videos can become a texture's frames: pick the stretch, frame count and order (3df9a54)
    - videos need ffmpeg installed
- texture options list pictures as a list or grid, reordered by dragging; play/pause and a frame field (3df9a54)
### Script Editor
- initial implementation: VScript (`.nut`), Lua, SourcePawn and console configs (e2c6dd0)
### Stripper Editor
- moved into the script editor's workspace (2e54cd2)
- its views are panes to move, stack and close, kept for the next config (c9291b1)
### Detail and HUD Editors
- detail editor's cards look like the sound editor's (1e3d1ed)
- fixed the HUD editor's sheet edits (1e3d1ed)


## 0.99.1 — The Um Uh (2026-11-23)

- Demo viewer: a Graphs page (players on each team, scores, damage taken); smoother heatmaps
  with a Granularity slider; Save Image… for the paths (JPEG XL, AVIF, PNG); Map File… to pick
  the map; much faster paths, scrubbing and sound on long demos.
- Map viewer: render keys (rendercolor, renderamt, renderfx), entity facing, Align, Move to
  Floor/Ceiling, orbit camera; a compiled map's Textured view is unlit.
- Preferences: style and colour scheme; changes wait for OK or Apply.
- Textures: ATI2N and ATI1N.
- The Game tree sorts by any column; the audio preview's waveform shows peaks and RMS.
- Fixes: a crash closing the window, folded demo panels on reopen, unreadable chat colours.

## 0.99.0 — The Demo (2026-11-20)

### Demo viewer (new)
- Source demos (`.dem`) open in a tab: summary, timeline to scrub and play, the recorder's
  camera path, console commands and frames.
- The World page draws the demo's map from its own compiled faces and lightmaps, with the
  players as their posed models holding their weapons, shots as tracers and deaths as marks.
  Free, recorder, first-person and chase cameras.
- Chat, kills, HUD messages, menus and rounds in side tabs and, through a player's eyes, in
  the game's own HUD; Tab shows the scoreboard. Sounds, sprays, particles and the map's
  logic guessed from its outputs.
- Voice tab: every stretch of voice chat (Steam voice and CELT), played alone or saved as WAV.
  Players can be muted.
- `vomit-tools-cli demo info|dump|feed|voice|logic`.

### Compiled maps
- A `.bsp` opens in the map viewer, read back into a Hammer map: brushes, displacements,
  entities, static props, overlays and the rest. It shows as compiled (its own faces and
  lighting) and is read-only. `vomit-tools-cli map decompile` writes the VMF.

### Hammer maps
- Load Portal File (Map menu) draws a compile's `.prt` portals; double-click one for its leaves.
- Object Properties shows and edits the selected props' model.
- Loading shows progress, and a map that can't be read says why.

### Also
- File → New… is one window for every kind of new file.
- Views that are loading show placeholders and what they are reading.
- Texture editor: Simple Interface names; Sprite Sheet plays a sequence at its frame durations.
- The material and model picture caches are JPEG XL, much smaller.
- Opening a demo or map uses far less memory: pakfiles are read in place, only the needed
  lumps are loaded.
- README: how to install the VTF thumbnailers for file managers.

## 0.9.0 — The HUD (2026-11-15)

### HUD editor (new)
- Tools > HUD Editor opens the game's HUD, a custom HUD's folder or any layout file, drawn as
  the game draws it (scheme fonts, colours, icons, "#Tokens", sample values) at any screen size.
- Drag, nudge or edit elements, with snapping and guides; anchors kept, lossless, undo.
- Panel files (`resource/ui/*.res`) and the main menu (`GameMenu.res`) open too.
- A scheme panel lists the colours, fonts and borders the selected element uses.

### Scheme editor (new)
- `ClientScheme.res`, `SourceScheme.res` and other schemes: colours, settings, fonts, borders
  and font files edited in place, lossless with undo. Open HUD tabs follow each change.

### Hammer maps
- World Grid (Shift+P): a grid on a plane of its own for the gizmo and the block tool.
- The lighting preview after an edit lights again only what changed, nearest the camera
  first; earlier bakes are kept and reused.
- Sky on Sky Faces toggle; detail prop draw distance setting.
- Any side panel, Face Edit included, can be taken out into its own window.

### Interface
- Each kind of editor can open in a window of its own; a scale for the whole interface.
- Help > About > Licenses lists every third-party library with its license.

## 0.8.0 — The Hammer (2026-11-12)

### Hammer maps (new)
- **Map editor:** `.vmf` maps in a tab laid out as Hammer++'s (3D view plus Top, Front and
  Side), with its keys, colours, grid and camera. Drawn on the graphics card or in software;
  large maps open in about a second.
- **Editing:** move, resize, rotate and shear by handles, a 3D gizmo, G/R/E with typed amounts,
  cut/copy/paste as VMF text, groups, tie to entity, pivot, Transform, Flip, Paste Special.
  Every edit undoes; saving is lossless and keeps a `.vmx`.
- **Tools:** block, entity, clipping, carve, make hollow, vertex, texture application with
  Face Edit and a texture browser, displacements (paint, sew, subdivide, sculpt), sprinkle,
  spline (roads of displacements), physics simulation (Box3D) and a building generator.
- **Object Properties** and **Map Properties** edit keys, flags and outputs with SmartEdit.
- **Reports:** Replace Textures, Find Entities, Entity Report, Check for Problems.
- **Cordons**, **Run Map** (F9, Hammer's compile window and sequences, leaks drawn),
  `vomit-tools-cli map compile`, autosave and recovery, manifests (`.vmm`), Set Up Hammer.
- **Shown:** materials with `$detail` and animated proxies, overlays and decals, the 2D and 3D
  skies, fog, detail sprites, particles, dust motes, FGD helpers, where doors and trains move,
  and a Lighting panel for the map's sun, shadows, tone map and colour correction.
- Import Stripper Config as an undoable edit, grouped in visgroups.
- Tool bars round the views, movable and customizable.

### Shaders (new)
- Compiled shaders (`.vcs` v4–6) read and disassembled; `vomit-tools-cli shader`.
- ps_2_0–ps_3_0 pixel shaders run in software: screenspace_general materials preview in the
  material editor, and over the map's 3D views (Screenspace Shaders panel, on the card as GLSL).

### Settings file (new)
- Settings live in `vomit-tools.nut` (Squirrel tables read as data), written back in place;
  problems show with their line. Keys, tab group rules, per-editor settings and the theme.

### Also
- Skyboxes: Import Panorama (HDRI too, with the HDR set), OpenEXR, sky proxies run.
- Tabs grouped by kind; a shorter File menu; a searchable Recent list.
- Particle browser and live material previews in the browsers; pinned folders in the trees.
- Garry's Mod's `mount.cfg`; GMod playermodel export from ValveBiped models.

## 0.7.0 — The Model (2026-10-27)

- **Models (new):** viewer for `.mdl` and its files (bodies, skins, LODs, sequences), in-place
  editing, exports and glTF import, compiling and packing; a model browser of the whole game;
  Model to VMF (brushes from hulls, cutouts or convex decomposition). Also `vomit-tools-cli model`.
- **Archives:** VPK, GCF, GMA, PAK, WAD, XZP and ZIP open in a tab; `.bsp` shows its pakfile,
  entities and lumps.
- **Sounds:** listen from env_soundscape's positions on a top-down plan; Generate Manifest.
- File windows use the desktop's own chooser on Linux (XDG portal).

## 0.6.6 - qol (2026-10-25)

- Program icon and a splash screen.
- Sound editor: copy and paste entries, blocks and keys.
- Details editor: types, groups and entries as draggable panels; duplicate and copy.
- The open folder and tabs come back at the next start; faster saving; a debug log.

## 0.6.5 — The Detail Sprite (2026-10-24)

- **Details editor (new):** `.vbsp` detail files with lossless saves, undo, checks, a 3D
  preview, and sprite rectangles drawn and packed on the sheet.
- File browsers: right-click menus, Show in File Manager, resizable columns.
- Manifest reminder on save, with Don't remind me again.

## 0.6.0 — The VTF (2026-10-24)

- **Texture editor (new):** `.vtf` with every mip, frame, face and slice; import (frames, cube
  maps, volumes, every format but P8), convert, export, sprite sheets, sprays, batch convert.
- **Material editor (new):** visual or raw editing with live preview and messages; Create VMT.
- **vomit-tools-cli (new)** for textures, and VTF thumbnails in Linux file managers.
- Sound editor: Simple Interface with typed fields.

## 0.5.0 — The Vulkan (2026-10-24)

- **Preferences** (Ctrl+,): Interface, Graphics and Particles.
- **Every preview draws on the graphics card** through Qt's RHI (Vulkan, OpenGL, Direct3D),
  matching the software renderers; software is the fallback.
- **Particles:** every built-in function with the game's settings and defaults (from the SDK's
  data tables), the game's older names, more operators (all CS:S and HL2 systems run), models
  in the preview, a timeline, control points written into the file, and a Simple Interface.
- **Material view:** any `.vmt` previewed as the game draws it, proxies running, with its
  resolved parameters and textures.
- Skybox fixes: cube-map skies, shared-texture faces, crashes picking a sky.

## 0.4.0 — The Particle (2026-10-23)

- **Particle editor (new):** open, edit and save `.pcf` files: systems, operators, properties,
  copy and paste, search across the game, checks, lossless saving and undo.
- **Particle preview:** sprites, trails and ropes with the game's materials, draggable control
  points, limits, bounds and playback controls, on the GPU where available.
- The code follows the Source SDK's naming conventions.

## 0.3.0 — The Sky (2026-10-23)

- **Skybox creator:** six faces on a cross, a preview from inside, checks and fixes, export to
  VTF and VMT.
- Sound previews with a playhead; Help → About; Windows and Linux builds from tags.
