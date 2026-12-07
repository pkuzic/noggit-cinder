# Everwood Mode

A per-project setting that adds the voxel tools of the game's EME map editor to Noggit's map view. Voxel
edits made here use the same maths as the game client, so an edit lands on exactly the same samples.
ADT files are never changed by voxel edits: the voxel layer is an overlay stored next to the project.

With the setting off (the default, and for every existing project) none of this code runs: no panel, no
voxel layer, the terrain shader is compiled without the carve mask, and tiles save byte for byte as before.

## Turning it on

- New project: the **Everwood Mode** checkbox in the project creation dialog.
- Existing project: **Noggit > Project Settings... > Everwood Mode**. It takes effect the next time a map is
  opened.

It is stored as `"EverwoodMode": true` in the `Project` object of the `.noggitproj` file. An absent key means
false, and the key is only written when true, so a project that never used it does not change.

## The tools

The **Everwood** entry at the end of the left toolbar (the terrain icon, tooltip "Everwood") opens the panel:

| Tool | What it does |
|---|---|
| Sculpt: Lower / Dig, Raise / Build | Soft by default: moves the ground vertically with a falloff (smooth, linear, flat) and a hardness. **Hard brush** switches to the CSG dig and build. Sphere, cube, upright cylinder. |
| Sculpt: Smooth | Soft (falloff) or hard (uniform, at most half strength). Always a sphere. **Also remove floaters under the brush** (default on): when the stroke ends, the floaters under it are removed in the same undo step (see Remove floaters). |
| Sculpt: Push out, Pull in | Grows sideways out of a surface or carves into it, along the surface normal or the view direction. Optional softened edge. |
| Flatten | Levels toward the height clicked at the start of the stroke, plus an offset. |
| Bridge / Tunnel | Click point A, point B, then click again or press **Build**. One stroke of hard edits along the path, with an arch and a deck thickness; up to 160 yd and 400 edits, as in the game. |
| Ramp / Path | Click the ground to lay out a path (two or more points); click the last point again or press **Build ramp** (Cancel clears it). Options: Width (flat width, yd), Slope (**Follow the clicked heights**: straight between the points' heights; **Fixed angle**: leaves the first point at the given angle, + rises / - falls), Edge softness (Sharp 60 deg / Normal 45 deg / Soft 30 deg bank), Strength, **Smooth edges**. One stroke = one undo step. See Ramp / Path below. |
| Remove floaters (button, every tool but Water flow) | Digs away tiny islands of ground that hang in the air, anywhere in the edited area; **Max floater size (voxels)** (default 64, 0.5 yd voxels). See Remove floaters below. |
| Paint (caves) | CONTRACT v3.10 3D voxel paint (journal mode 7): paints dug or built faces (cave floors, walls, ceilings) with a texture of the shared palette, through the air the brush reaches. See below. |

Hold the left mouse button to paint a stroke. Alt + wheel changes the radius. One stroke is one undo: Ctrl+Z,
Noggit's action history and the panel's buttons all work on it. Undoing rebuilds the affected chunks from the
remaining edits, the same canonical rebuild as the game.

The seed reads the raw ADT through Noggit's project-then-client file lookup, the same bytes the game reads. A tile
whose heights or holes were changed in this session with Noggit's other tools (raise, lower, smooth, holes, their
undo) seeds from memory instead, built with exactly the floats `MapChunk::save` writes, so the voxel surface follows
the terrain at once: about 0.3 s after the terrain stops changing, the layer replays every edit on the new heights
(the log says "reseeding from the live heights"). After a save the file gives the same seed bit for bit. Before
this, a raised ground stayed hidden under the edit while the voxel surface kept the old ground, and the seam opened
into a hole. **Re-seed from saved ADTs** replays every edit on the heights as saved on disk now (use it after
replacing ADT files outside Noggit).

## Cursor preview (brush core, spray)
The cursor sphere is the brush radius. Where the brush acts at full weight inside a falling edge, a second, stronger
sphere (or box, for cube / cylinder) marks that core:
- Sculpt Dig / Build / Smooth with a soft falloff (smooth or linear) and Hardness >= 1 %: radius x hardness.
- Flatten: radius - max(radius / 4, 1 yd), the world.rs band (none under 1 yd).
- Paint (caves) with a hard core 25 / 50 / 75 / 90 %: radius x core.
No core is drawn where none is defined: Hardness 0, a Flat falloff, Hard edge, Push / Pull, the smooth Paint falloff.
**Spray** (Paint caves): a white ring of the spray size on the plane through the dab centre, perpendicular to the aimed
surface normal (the plane the spray scatters in), so it follows slopes and walls; the dab sphere stays. Cost: one
sphere draw plus 48 line segments per frame, about 0.01 ms (`prof` -> `brush.draw`).
Smoke: `expect_brush_preview <outer> <inner> <spray>` (yd).

## Map journal size and load time
Every stroke rewrites `<project>/everwood/voxels/<MapDirectory>.mvoxj` (about 215 bytes per edit), and Noggit and
the game replay the whole journal when the map loads. The panel line `Map edits: 12,345 (2.6 MB), loads in 1.6 s` shows
the live edit count (undone strokes excluded), the file size and the time. The time is the measured read + replay
of the last map open, scaled by the edits added since (`~` = an estimate); with no journal at open, 0.8 ms per edit.
It turns amber, with a tooltip, from 2 s on (about 2500 edits): the map's edit history is large and loads slower in the
editor and the game. Updated after every stroke, undo, redo and load.
Measured (RelWithDebInfo, random brush-like dig / build / smooth / flatten dabs, radius 1-6, over 500 x 500 yd; read =
file + JSON + wire decode, replay = every edit on the field + carve masks, meshes build later per frame):

| edits | file | read | replay (reload in session) | replay at map open (cold ADT tiles) | per edit |
|---|---|---|---|---|---|
| 2,000 | 0.43 MB | 11 ms | 1.9 s | 3.0 s | 0.9-1.5 ms |
| 10,000 | 2.1 MB | 94 ms | 7.8 s | 5.8 s | 0.6-0.8 ms |
| 50,000 | 10.8 MB | 0.49 s | 20.7 s | 28 s | 0.4-0.6 ms |
| 100,000 | 21.6 MB | 0.81 s | 31.2 s | 36 s | 0.3-0.4 ms |
The read is under 3 %; the replay (ApplyEdit on freshly seeded chunks) is the cost, dearer per edit while the edits
are spread out. Ramp dabs replay at about 0.25 ms. Smoke: `journal` (count, bytes, last load read / replay ms),
`expect_journal_edits <n>`, `expect_journal_label normal|warn [text]`, `reload_journal`, `edits_batch <n> <seed> <cx>
<cy> <span>` (one stroke of n pseudo-random edits, for measuring), `perf_begin` / `perf_end` (frames, fps, draw and
brush draw cost between them).

## Remove floaters
Tiny pieces of ground can end up floating (a thin ledge dug away from below, a build blob in the air); no brush
stroke removes them without biting the ground next to them. **Remove floaters** (panel button, whole edited
area = every active 16 yd block, one undo step) and the Smooth checkbox find them and dig them away with ORDINARY
hard dig edits (mode 0, sphere, strength 255) that the game replays like any other; no replay maths and no wire
format changed. The status line says `Removed 7 floaters (31 edits)`, and `, left N` for floaters it found no safe dig for.
- A **floater** is a 6-connected set of solid samples (density < 0) of at most *Max floater size* samples that is not
  grounded. Grounded = some sample has a solid 6-neighbour outside the active blocks (the seeded ground continues
  there: below the active column and beside the edited area), or the component grows past the size limit. So
  terrain, overhangs, arches and bridges, which all reach the seeded ground or a larger body through solid samples,
  are never floaters. A piece that touches the ground only diagonally (a corner contact) is a floater too: it is the
  typical stubborn voxel stuck on a slope, and it is removed like the others.
- **Dig safety**: before any dig is planned it is dry-run on a scratch copy of the field with the real edit
  function (`ApplyEditSet`, inactive blocks seeded): it is accepted only if every sample it changes is a floater
  sample, or air (density >= 0) with no solid non-floater sample in its 26-neighbourhood, and every floater sample
  ends up air. The smallest ball covering the floater is tried first; if it would bite the ground the floater is
  split along its longest axis and each half is covered separately, down to one dig per sample (smallest valid
  radius). A floater with no safe sequence is skipped and counted in `left`. Floaters whose digs only touch each
  other (neighbouring floaters) are planned together.
- The Smooth checkbox runs the same pass at the end of a Smooth stroke over the floaters having a sample within one
  voxel of one of the stroke's dabs; its digs carry the stroke's id, so Undo takes the stroke and the digs together.
- Code: `src/noggit/everwood/VoxelFloaters.{hpp,cpp}` (pure C++), `EverwoodLayer::planFloaters`,
  `EverwoodTool::removeFloaters`.

## Ramp / Path
A ground path set with the mouse, levelled to the wanted grade. The tool emits ordinary edits the game already
replays: mode 6 (LEVEL, with a soft bank) along the path, optionally followed by mode 2 (smooth, 1 pass, 50 %).
- LEVEL clamps the field into a window around a horizontal plane (`param` = plane offset in cm from `pos.z`, bits
  12-13 the bank slope, bits 14-15 the core size): flat inside the dab's core, a bank of the chosen slope out to its
  radius, so it cuts high ground and fills low ground. Dabs laid along the path, each with the plane height of its
  place, make the slope. A later dab overwrites an earlier one inside its core, so a dab's plane is the path height
  one core radius behind it and the dabs run one core radius past the end: the surface is exactly the requested
  line from the first to the last point (a short flat landing follows the last point). Pass 1: two bank tracks
  just outside the flat strip (radius 2 x the bank width: 2 / 4 / 8 yd for Sharp / Normal / Soft); pass 2: the flat
  strip with small dabs (radius Width / 2 within 2..6 yd) on an odd number of tracks across it, the centre line
  included; dabs are spaced 0.6-0.8 core radii. Where the ground is farther from the plane than a dab's vertical box
  (pos.z +- radius), the dab is stacked (same plane and xy, one per vertical slab) so a deep cut or fill is reached.
- Limits: path 2..300 yd, width 1..32 yd, every radius <= 16 yd, and a **build budget**: at most 10000 edits and an
  estimated apply time of about 3 s (0.1 ms per edit + 0.026 ms per 1000 voxels of the dabs' boxes, so Soft banks
  with big dabs cost more per edit than Sharp ones). A path over the budget is refused with the edit count, the
  estimated seconds and the advice to split it or narrow it. Measured on the lane-3 hillside (apply = planning +
  all edits + one save; it was 4.6 ms per edit before the carve masks were flushed once per scripted stroke instead of
  after every edit; undo 8.6 s -> 0.34 s for 5500 edits after the journal removal became one pass): 23 yd W4 Sharp
  317 edits 70 ms; 50 yd W8 Normal 476 edits 120 ms; 150 yd W12 Sharp 1918 edits 0.3 s; 250 yd W32 Sharp 5503 edits
  1.5 s; 300 yd W32 Sharp 7909 edits 2.0-3.6 s (the PC's load doubles it); 300 yd W32 Soft 3419 edits 2.7-4.5 s.
  Undo 0.01-0.4 s, redo 0.1-1.7 s, 62 fps (the display's cap) before and after; the first frame after a 5500-edit ramp
  builds the new meshes in about 0.45 s. From about 0.4 s of estimated time on the panel shows `Building ramp... N
  edits` and the cursor turns to the wait cursor. No edits can be dropped without changing the surface: a dry
  run showed only 2-4 % of the planned dabs change nothing, and the vertical stacks already cover only the ground
  that needs them.
- Measured with the smoke test (`expect_ramp_line`): surface within 0.17 yd of the requested line on a 14 degree
  ramp in a hillside, 0.12 yd on a 12 degree fixed-angle ramp, 0.07 yd on an 8 degree falling polyline.
- Code: `EverwoodTool::rampEdits`, `drawRamp` (the live preview: centre line, flat edges, bank edges).

## Painting voxel ground

Use the normal **Texture Paint** tool (Shift + left mouse). The cursor and the brush land on the voxel surface where
the ray meets it around an edit: on top of a build, on the floor of a dig. Painting edits the ADT chunk's own layers
and alpha maps, as everywhere else, and the mesh is rebuilt from them at once, so no Re-seed or reopen is needed.
Vertex paint and shadow edits are picked up the same way. Undo works through Noggit's action history as usual, and
the paint is saved with the ADT. The voxel edits, their wire format and their density do not change.

Steep walls and undersides keep the fixed wall look of CONTRACT v3.3.6, as the game does: painting changes the ADT
layers under them, which shows only on the tops and gentle slopes.

### Paint (caves): the 3D voxel paint (CONTRACT v3.10, mode 7)

Texture Paint is 2D: a cave floor would paint the ground above it. **Tool > Paint (caves)** paints the voxel
volume instead. Each dab is one mode-7 edit at the hit + 0.5 yd along the surface normal (the air side); it floods
through the air inside its sphere (never through a ceiling or a wall) and paints that air plus the solid samples
bordering it. Options: a texture (only the 729 textures of the shared palette, `PaintPalette.hpp`: pick it in the
list, type part of its name, drop one onto the preview, or take the Texture Paint tool's texture), radius 0.5-8 yd
(default 3), opacity (default 30 %), falloff, **Erase this texture**, **Reveal** (fades every cave texture).
A dab is refused, with a hint under the panel, on untouched ground (edited weight < 0.5: use Texture Paint
there) and when a 16-yd block it touches already holds 4 other cave textures. A stroke of refused dabs leaves no
undo step. Undo and redo rebuild exactly the chunks whose paint can change.

Drawing: a painted chunk's mesh carries 4 slot weights per vertex (trilinear of the 8 lattice samples around it)
and its 4 slot textures (its own chunk's materials, then those of the neighbours its window apron reads). Each slot
is mapped like the face under it (the ground's triplanar on the top part, the wall's sharp triplanar on the wall
part) and blended over the ground and the wall; a painted wall loses the edited-wall light lift in proportion. The
palette textures use the samplers the ground layers left free (11 in all); a slot that does not fit is left out
and logged once. Unpainted meshes are drawn exactly as before. Not exported to the ADT.

## How it is drawn

The voxel mesh is drawn from the density with the game's rules for what counts as edited (`edited_weights`,
`seed_tilt_cos`, `RENDER_DROP`). One deliberate difference from the game: the game hides whole 16-yd columns of
ADT because its collision and shaders work per column. An editor has no such need, so here the ADT is hidden
only over the 0.5-yd lattice cells whose columns actually changed, and the mesh is drawn over those cells plus
a two-cell overlap. Untouched ground stays the real ADT with all its layers, shadows and vertex colours. The
density, the edits and everything saved are unaffected by this.

The mesh takes everything from the live ADT chunk under it: layers, alpha maps (sampled as the terrain's GL_LINEAR
does), specular flags, MCCV vertex colours and MCSH shadows, with the terrain's lighting, in the terrain's normal
convention (WoW x, up, WoW y). A triangle across an ADT chunk line is cut along it, so the seam lies where the
terrain's lies. Its shader also draws the brush cursor, the grid lines, the height contours and the normals view.
It does not have animated layers, Mists height blending, wireframe or the per-chunk overlays (area, impassable,
paintability, selection, ground effects).

## Files

Everything goes under `<project>/everwood/`:

- `voxels/<MapDirectory>.mvoxj`: the map's voxel edits. Written after every stroke, undo and redo, and read when
  the map is opened.
- `export/<MapDirectory>-voxel-edits-<timestamp>.mvoxexport`: written by **Export voxel edits**.

### `.mvoxj` format, version 1

JSON, one edit per line:

```json
{
"format":"mvoxj",
"version":1,
"wire":"EDIT3 CONTRACT v3.10",
"mapDirectory":"Azeroth",
"map":0,
"nextSeq":3,
"nextNonce":3,
"nextStroke":3,
"edits":[
{"seq":1,"wire":"02010001000000...","stroke":1,"nonce":1,"map":0,"x":-8900,"y":-90,"z":81.5,"radius":8,"mode":0,"strength":255,"param":0},
{"seq":2,"wire":"02020002000000...","stroke":2,"nonce":2,"map":0,"x":-8900,"y":-90,"z":81.5,"radius":4,"mode":2,"strength":51,"param":32768}
]
}
```

- `wire` is authoritative: the 54 hex characters of the 27-byte EDIT3 record of CONTRACT section 9.1 (`op` 0x02,
  `nonce`, `stroke`, `map`, `x`, `y`, `z`, `radius`, `mode`, `strength`, `param`, little-endian). It holds the
  floats bit for bit. The named fields repeat it for people and are ignored on load.
- `seq` is the local order the edits were made in, ascending. The field is seed + every edit in `seq` order.
- Coordinates are WoW axes (x north, y west, z up) in yards. `stroke` and `nonce` follow the contract: strokes
  are 1..65535, wrapping to 1.
- Only live edits are stored; undone strokes are dropped from the file.
- `mode`: 0 dig or lower, 1 build or raise, 2 smooth, 3 flatten. `param`: bit 15 soft (bits 0-1 falloff, 2-8
  hardness), bits 9-10 shape (1 cube, 2 cylinder) on modes 0 and 1; a signed plane offset in cm on mode 3.
  CONTRACT v3.10 adds mode 7 (3D paint, radius <= 8): `param` bits 0-10 palette id, 11-12 falloff, 13 erase,
  14 reveal. Files written before v3.10 (`"wire":"EDIT3 CONTRACT v3.6"`) load unchanged; the version stays 1.

### `.mvoxexport` format, version 1

The same `edits` array, plus what a server import needs to decide whether it may replay them:

```json
{
"format":"mvoxexport",
"version":1,
"wire":"EDIT3 CONTRACT v3.10",
"exportedAt":"2026-11-05T12:00:00",
"noggitVersion":"...",
"project":"MyProject",
"mapDirectory":"Azeroth",
"map":0,
"bounds":{"min":[-8908.0,-98.0,73.5],"max":[-8892.0,-82.0,89.5]},
"seedTiles":[{"x":32,"y":48,"size":1854681,"md5":"..."}],
"strokes":[{"stroke":1,"edits":1,"firstSeq":1,"lastSeq":1}],
"edits":[ ... ]
}
```

- `seedTiles` names every ADT under the edits with the size and MD5 of the bytes they were seeded from. Voxel
  edits are only meaningful on the same ground: an import should warn or refuse when the server's or client's
  ADT differs.
- Replaying means sending each `wire` in `seq` order as `.mvox <hex>` (rate, range and project rules of the
  contract apply). Exporting changes nothing and can be repeated.

## Tests

`src/noggit/everwood/VoxelGolden.cpp` checks the field against the game client's golden vectors
(`golden-v3.9.txt` — CONTRACT v3.9 dithered soft rounding + mode 6 level with a soft bank — and the older
`golden-v3.6.txt`, from `benilla-voxel/tests/golden_v3.rs`).

Setting the environment variable `NOGGIT_EVERWOOD_SMOKE=<script file>` makes Noggit run a test script instead of
showing the project selection window. Unset, the hook does nothing. While it is set, every default `QSettings`
goes to `settings/` next to the script, and results go to `<script>_result.txt`. Commands, one per line:

`window x y w h`, `project <dir>`, `map <id>`, `enter x y z yaw pitch`, `camera x y z yaw pitch` (WoW axes),
`wait <ms>`, `waittile <x> <z>`, `shot <png>`, `panel_shot <png>`, `save_tile <x> <z>`, `report <text>`, `exit`,
`golden <file>`, `project_everwood 0|1`, `expect_project_everwood 0|1`, `expect_no_everwood`, `tool`,
`set <option> <value>`, `move x y`, `press x y`, `release x y`, `undo`, `redo`,
`edit mode x y z radius strength param`, `bridge ax ay az bx by bz`, `ground x y`, `status`,
`expect_edits [>]n`, `expect_hidden [>]n`, `hash_save <name>`, `hash_same <name>`, `hash_differs <name>`,
`export`, `reseed`, `objects 0|1`, `camera_last dist height [side]`, `return_to_menu`, `settings_dialog_shot <png>`,
`creation_dialog_shot <png>`, `paint_tool <texture> <radius> <pressure> <hardness>`, `everwood_tool`, `shift 0|1`,
`cursor [0|1]`, `overlay shadows|mccv|lines 0|1`, `tint x y radius r g b`, `action_undo`, `action_redo`.
Paint (caves): `set tool paint`, `set texture <id|path|part>`, `set opacity <pct>`, `set paint_falloff
smooth|linear|flat`, `set erase 0|1`, `set reveal 0|1`; `paint_ray ox oy oz dx dy dz [ok|refused]`, `anchor` (the
last edit's position), `paint_rel ...` (paint_ray from the anchor), `camera_anchor dist height [side]`,
`camera_look cx cy cz tx ty tz` (both relative to the anchor), `expect_painted [>]n`, `phash_save <name>`,
`phash_same <name>`, `phash_differs <name>`; `status` also prints the painted chunks and the paint hash.
Remove floaters / Ramp: `set floaters 0|1` (Smooth checkbox), `set floater_max <n>`, `remove_floaters [max]`,
`expect_floaters <n|>n> [max]`, `list_floaters [max]`, `floater_snap <name> [max]` + `expect_floater_removal <name>`
(floater samples gone, every other solid sample byte-identical, nothing lowered), `expect_solid x y z [0|1]`;
`set tool ramp`, `set ramp_width|ramp_slope follow|angle|ramp_angle|ramp_edge sharp|normal|soft|ramp_smooth`,
`ramp_point x y [z]` (WoW axes; z = the surface when omitted), `ramp_apply [ok|refused]`, `ramp_cancel`,
`expect_ramp_line follow|<deg> <tol> [skip]` (the surface along the last ramp's centre line), `surface_line x0 y0 z0
x1 y1 z1 tol [skip]`.
`seed_journal <file> [MapDirectory]` (before `map`; default `Azeroth`) makes the project's `.mvoxj` a copy of
`<file>`, so a script can start from the edits a previous session left behind.
Noggit Mods (`docs/MODS.md`): `modal <png> <button>` (arm before the step that opens a dialog: the next modal dialog
is saved to `<png>`, its text reported and `<button>` clicked - e.g. the mod permission prompt before `project`),
`mods_menu <png prefix>` (main window + Mods menu + each mod's sub-menu, grabbed off-screen),
`mod_action <id> <label>`, `mod_report <id>` (state + log), `expect_file <path>`.

Only the script drives the window: real mouse, wheel, key, tablet and touch input from the desktop is ignored
during a smoke run (a click on that screen would otherwise start a stroke between the scripted ones and shift every
undo after it). When any arrived, the result file says so before `RESULT` (`note: ignored real desktop input`).

Undo, a stroke at a time: every stroke that changes something is one step of Noggit's action history. A new stroke
never reuses the id of an edit still in the journal (loaded or undone). The undone strokes stop being redoable when
the next stroke opens its undo step, together with Noggit's own redo steps; a stroke that leaves no step (every
paint dab refused) leaves redo alone.

## WMO scale

The last u16 of a MODF entry (+0x3E) is the WMO's uniform scale, 1024 = 1.0. Stock tiles store 0, which also
means 1.0. The Everwood game client and the server's vmap extractor honour it.

- **Every project, Everwood or not:** a stored scale is read, drawn, picked and written back, so opening and saving
  a tile never changes a scaled WMO. An unscaled WMO is written as 1024, exactly as before. The MODF extents are
  the box of the scaled model.
- **Everwood Mode only:** the scale can be edited with the object editor's scale field, the mouse and keyboard
  scale shortcuts, the gizmo (Scale), multi-select, the node editor and scripts. The range is 0.1 to 20, stored
  as round(scale x 1024), uniform only. Undo and redo cover it. Outside Everwood Mode these controls leave a
  WMO's scale alone. Random size on paste never scales WMOs.

## Map Check

**Assist > Map Check (floating objects)...** opens the Map Check panel (a dock; it floats by default). It finds M2s and
WMOs whose base does not sit on anything, and fixes them through the normal undo path. Every fix marks its tiles
changed, and Ctrl+Z restores it.

**Tiles.** The 64x64 picker shows the map's tiles; tiles that do not exist are greyed out. Click or drag to select.
The first cell you touch decides whether the drag selects or clears. **Current tile**, **Loaded tiles**, **All tiles**
and **Clear** set the selection; the count is shown below the picker. **Run check** walks the selected tiles, nearest
to the camera first. Tiles that are not loaded are loaded in the background, at most 4 at a time, with a progress bar
and **Cancel**. Once a tile has been checked it is unloaded again, as Noggit's own far-tile unloading would do. A
tile that a fix changed stays loaded until it is saved. Each object is checked once, on the tile that holds its
position.

A scan never changes a tile by itself. If tiles show up as changed after a scan, that is stock Noggit: when two
loaded tiles hold objects with the same uid, it gives one of them a new uid and marks the tile changed (the log says
"UID ... is already in use"). The scan loads many tiles at once, so it meets these duplicates more often than
flying around does. Those tiles stay loaded like any changed tile; save them to keep the new uids.

**Speed** (Everwood map 0, RelWithDebInfo build): 2 loaded tiles with 851 objects take under 1 s. 36 tiles with
11,717 objects take 40 s on a cold disk. 97 tiles with 40,041 objects take 15 s. The whole map, 741 tiles with
229,756 objects, takes 870 s. The editor stays usable while a scan runs, because it works in 30 ms slices.

**The base.** For an M2, every vertex is transformed by the instance (position, rotation, scale). The base is the
band of geometry just above the lowest vertex:
- plants: 5% of the height, clamped to 0.3..0.6 yd, so a tree's trunk ring is used and not its canopy;
- everything else: 25% of the height, clamped to 0.4..3 yd.

The lowest vertex of that band in each cell of a 5x5 grid becomes a sample. For a WMO, rays are cast straight up
from under its box on a 7x7 grid (15x15 if fewer than 3 rays hit). The first hit is the underside, and the band is
0.5..4 yd. WMOs larger than 256 yd are not checked.

**Support.** Support under a sample is the highest of these:
- the ADT terrain, from the exact height of the triangle under the point (holes have no terrain);
- the Everwood voxel ground, where the column was edited (it replaces the terrain there);
- WMO geometry (floors, bridges, rooftops);
- other M2s (crates, tables, rocks). Plants never support anything.

Only a WMO or M2 surface at most 1 yd above the sample counts. A liquid surface counts as support for base points
from the surface down to 3 yd under it, so lily pads, boats and piers float. Inside an indoor WMO group that has a
floor under the point, the terrain is ignored: a cellar floor under the ground is still a floor. A sample with
nothing at all below it (an ADT hole with no WMO under it, such as a cellar door) is left out of the count.

**The checks.** gap = sample height - support height.
- **Floating**: no base sample is within the hover threshold (default **0.3 yd**) of its support. The value is the
  smallest gap (the hover height), or "no ground".
- **Partly floating**: some samples touch, but at least the hanging share (default **20%**) hang more than the
  threshold (2x the threshold for plants). Partly floating needs 3 or more samples with support. The value is the
  share and the largest gap.
- **Buried**: every sample is sunk deeper than **2 yd**. This check is off by default, because many rocks are sunk on
  purpose.

**WMO overlap** (on by default) is a "please check" list of buildings that cut into each other. It never fixes
anything, because some overlaps are on purpose (a tower built into a wall, a bridge resting on a pier).
- **Pairs.** Two WMOs are tested when their boxes overlap. A pair belongs to the tile that holds the position of its
  lower-uid WMO, so a pair across a tile border is tested once, and the tile picker limits the check like the others.
- **Real geometry.** Each WMO's triangles (all of them: render and collision-only) are transformed by the instance
  (position, rotation, scale) once per scan and put in a grid; the cache is dropped when the scan ends.
- **The value: penetration depth.** It is a sampled "minimum push-out distance". Points are sampled on the triangles
  of each WMO inside the overlap of the two boxes (every 1 yd, wider spacing past 1,200 points; a coarse pass at 2.5
  yd first, and a pair with no point inside the other ends there). A point counts as inside the other WMO when rays
  in 18 directions (6 axes, 8 diagonals, 4 horizontal diagonals) hit it in all but at most 2 directions; an open door
  or window may let a ray out. Along each direction, A has to move as far as the largest distance from one of its
  inside points to where the ray leaves B for good (the last hit), and B's inside points have to clear A the same
  way in the opposite direction. The row's value is the smallest of those 18 distances, in yd: how far one of the
  two must move, in the cheapest of the 18 directions, before no sampled point is inside the other. The point that
  needs that distance is where **Jump** goes. A wall pushed 3 yd into another building reads 3.0 yd (tested on
  humantwostory.wmo: 0.6 / 1.6 / 2.6 / 3.6 yd for pushes of 0.6 / 1.6 / 2.6 / 3.6 yd past the first contact). A small
  building inside a room of a big one is inside the big one, so it is reported; its value is its shortest way out,
  often down through the floor. Points that would enter the other WMO on the way are not counted, so a long thin
  crossing reads shallower than it looks.
- **Touching** is not reported: a pair whose depth is at most **Overlap: touching within** (default **0.2 yd**) only
  touches. Two thin open shapes crossing (two fences, two single-sided walls) enclose nothing, so they are not reported.
- **Duplicate WMO** (its own checkbox, on by default) reports the same model twice at the same place (within 0.05 yd,
  0.5 deg, same scale). Such a pair is not also reported as an overlap.
- **Tiles under the box.** A WMO that overlaps one of the tile's WMOs may be referenced only by a neighbouring tile,
  so before the pairs of a tile are listed, the tiles under the boxes of its WMOs are loaded (and unloaded again
  afterwards, unless changed). That makes the result the same whatever happened to be loaded.
- **Row.** The Object column names both models and uids. **Jump** puts the camera at the deepest point and selects
  both. There is no Fix; the button is **Select both**. **Ignore** stores the pair (both uids and model paths, in
  either order) in the same ignore file, with `uid2` / `model2`. **Fix all shown** skips pairs, and **Select all
  shown** selects both WMOs of a pair.
- **Speed** (Everwood map 0, RelWithDebInfo): one tile with 4 test pairs, under 1 s. 97 tiles with 499 pairs,
  everything on: 44 s, of which the pairs take 18 s. The whole map, 741 tiles with 1,348 pairs and only the WMO
  checks on: 83 s, of which the pairs take 35 s and transforming 6.6 million triangles of 1,377 WMOs takes 0.9 s.
- **Not checked:** WMO doodads (M2s placed by the WMO), WMO liquids, and M2s inside WMO walls.

A tree on a gentle slope is not flagged, because its trunk ring touches the ground. Models whose path contains a word
from **Skip models with** are never reported. The default list is critter, bird, butterfl, firefl, banner, lantern,
chain, hanging, torch, lights/, cloud, smoke, fog, spell, _fx and sky: things that hang or fly on purpose.

**Fixes.** Each row has **Jump** (camera to the object, which is selected), **Fix** (the default fix; the arrow
offers the others) and **Ignore**. **Fix all shown** applies the default fix to every listed row in one undo step.
**Select all shown** selects the listed objects.
- **Rest**: moves the object down (or up) until its lowest gap is 0. Rotation and scale are kept. This is the default
  for Floating.
- **Settle**: lowers the object until its largest gap is gone. Points on the other side sink, and the row reports by
  how much. This is the default for Partly floating.
- **Align to terrain**: fits a plane through the support under the footprint, by least squares. Small objects use a
  ring of radius 1.5 yd instead. The object's up axis is tilted to that plane, keeping its heading, and the object
  is then rested. The tilt is clamped to **Align: max tilt** (default 30 deg).
  - **Align: upright** decides whether objects keep upright. The default is "Plants upright (by model name)": paths
    containing tree, bush, plant, shrub, flower, fern, grass, palm, vine, reed, cactus, mushroom, lamp or torch stay
    upright, while rocks, crates, fences and buildings tilt.
  - The Fix menu also has "Align, keep upright" and "Align, tilt (even plants)" to override the rule per click.

The same Rest and Align are in object mode for the selection, as one undo step each:
- **Rest selection** / Edit > "Rest on ground (Map Check)" / **Shift+Page Down**;
- **Align selection** / Edit > "Align to terrain (Map Check)" / **Ctrl+Page Down**.

Both are also in the object tool's context menu.

**Ignore list.** **Ignore** writes the finding to `<project>/everwood/mapcheck_ignore.json`:

```json
{"version":1,"ignored":[{"map":0,"uid":8388608,"model":"world/.../crategrain01.m2","kind":"floating"}]}
```

An entry is keyed by map, uid, model path (case and slashes normalised) and kind, so a reused uid with another model
is not hidden. Ignored rows are hidden unless **Show ignored** is ticked. **Un-ignore** (on a row, or for the selected
rows) removes the entries. The file is read when the map opens.

**Objects follow the ground.** This checkbox is in the panel and next to the snap boxes of the Raise / Lower and
Flatten / Blur tools; all copies stay in sync, and the setting is saved. It is **on by default**. It only moves
objects that were resting before the stroke, it moves them only vertically, by exactly as much as the ground under
their base moved, and the moves join the stroke's own undo step. Floating, buried, WMO-supported and M2-stacked
objects stay where they are. When it is on, it replaces Noggit's origin-only "Snap M2/WMO objects" for those tools;
the two snap boxes still choose whether M2s and/or WMOs follow. When it is off, the stock snap runs as before.
- **How it works.** The first time a stroke reaches an object, its base is evaluated with full support. It is
  "resting" if a sample touches and stands on terrain or voxel ground. Its gap to the terrain / voxel ground is
  remembered, and after each dab the object moves by the change. The cache is dropped when the stroke's action ends,
  so a stroke costs one footprint per object under the brush and nothing per frame.
- **Covered:** Raise / Lower (all brush types, the image stamp included), Flatten, Blur, and the Everwood voxel tools
  (dig, build, smooth, flatten, level, bridge, ramp; not paint).
- **Not covered:** vertex-selection edits, the brush stack, the node editor, scripts, and edits by Noggit Mods.

**Smoke commands** (`EverwoodSmoke.cpp`):
- panel: `mapcheck_show`, `mapcheck_tiles`, `mapcheck_set`, `mapcheck_run`, `mapcheck_report`, `mapcheck_panel_shot`;
- results and fixes: `expect_mapcheck count|contains|lacks|value|fraction|ignored`, `mapcheck_fix`, `mapcheck_ignore`,
  `mapcheck_show_ignored`, `mapcheck_select_shown`, `mapcheck_rest_selection` / `mapcheck_align_selection`;
- WMO pairs: `expect_mapcheck pair|nopair <a> <b> [kind]`, `expect_mapcheck pairvalue <a> <b> <v> <tol>`,
  `expect_mapcheck pairignored <a> <b> 0|1`, `mapcheck_ignore_pair <a> <b> [1|0]`, `mapcheck_jump_pair`,
  `mapcheck_select_pair`, `expect_selected <n> [uid...]`, `place_wmo <wmo> x y <z|g+-d> [yaw] [scale]`, `wmo_vbox <uid>`;
- objects: `place_model <m2> x y <z|g+-d|v+-d> [yaw] [scale]`, `name`, `move_model`, `model_info <uid> [v]`,
  `expect_rest|expect_settled|expect_support|expect_tilt|expect_model_z`;
- terrain: `sculpt x y r delta`, `follow_ground 0|1`, `expect_follow_moves`, `terrain_plane`, `terrain_step`,
  `terrain_at`, `vedit`.

**For later check types:** add an id to `MapCheck::checkTypes()`, a `Kind` value with a name in `kindId` / `kindLabel`,
and produce `Finding`s, either per object in `checkObject` or in a per-tile pass like the WMO overlap pass in
`MapCheckPanel::processTile`. A finding about two objects sets `Finding::pair`, `uid2` and `model2`; the list, Jump,
Ignore (by the pair key) and the smoke commands then handle it.

## Object IDs (UID)

Every M2 / WMO placement has a unique id (UID). Noggit numbers new objects from a per-map counter, the max UID,
stored in `<project>/uid.ini` (or in MySQL when the project uses it).

**What the box means.** "Object IDs were renumbered" appears (once per session) when a tile held an object whose ID
was already taken by another object. It happens when ADTs come from outside this Noggit (another mapper, a
generator, the ADT porter, a moved map) and the stored counter is lower than the real IDs.

**What Noggit does now.**
- On entering a map with a stored max UID, and with Settings > "Always check for max UID" on (default), Noggit scans
  every ADT of the map (on a worker thread, so the window stays usable) and takes the highest ID found. The stored
  value only ever goes up. About 5-15 s on the 741-tile Everwood map 0; logged as `UID scan of map N: ... ms`.
  The first new object, or the first clash, waits for the scan to finish.
- If a clash still happens while tiles load (check turned off, or an ADT changed under Noggit), the first clash
  scans the map once, raises the counter above every ID and saves it, then gives the clashing object a new ID.
  The tile is marked changed: save it. New objects will not clash afterwards.
- Nothing changes on a map whose stored counter is already correct.

**When to use "Fix all UIDs".** Only to renumber the whole map once (duplicates between tiles that you want gone
for good, or a map built with the old tools): Editor > Force uid check on next opening, then "Fix all UIDs".
It is slower and rewrites every ADT; the automatic healing above is enough for day-to-day editing.

Smoke commands: `uid_set_stored <n>` (after `map`, before `enter`), `uid_startup_check 0|1`, `uid_max`,
`uid_wait_scan`, `expect_uid_max_ge <n>`, `expect_uid_max_synced <n>`, `expect_uid_box <n>` (the box is logged and counted in smoke
mode, never opened), `expect_tiles_changed <n>`.

## Credits

The voxel field, the terrain seed and the brushes are ported from the Everwood game client's open crates
`benilla-voxel`, `benilla-formats`, `benilla-adt`, `benilla-world` and `eme` (Apache-2.0 / MIT), through the
server replica `MonkeyVoxelField`. The surface extraction is a port of `fast-surface-nets` 0.2.1 by Duncan
Fairbanks (Apache-2.0 / MIT).

---

# Everwood Mode (по-русски)

Настройка проекта: добавляет в окно карты воксельные инструменты игрового редактора EME. Математика та же, что
в клиенте, поэтому правка ложится на те же самые точки сетки. ADT-файлы воксельные правки не меняют: слой хранится
рядом с проектом, в `<проект>/everwood/voxels/<MapDirectory>.mvoxj`. Выключено по умолчанию; при выключенной настройке
этот код не работает вовсе, тайлы сохраняются байт в байт как раньше.

Включается галочкой **Everwood Mode** при создании проекта или в **Noggit > Project Settings...**; вступает в силу при
следующем открытии карты. Инструменты: лепка (копать, насыпать, сглаживать, вдавить, выдавить), выравнивание, мост и
тоннель. Кнопка **Export voxel edits** пишет файл для будущего импорта на сервер; форматы описаны выше.

Воксельный слой следует за ландшафтом: если поднять, опустить или сгладить землю обычными инструментами Noggit
под воксельной правкой или рядом с ней, примерно через 0,3 с после последнего мазка все правки пересчитываются
на новых высотах, и шов между землёй и вокселями не раскрывается в дыру. После сохранения тайла высоты из файла
совпадают с этими до бита. **Re-seed from saved ADTs** нужен только после замены ADT-файлов вне Noggit.

## Масштаб WMO

Последний u16 записи MODF (+0x3E) задаёт равномерный масштаб WMO, 1024 = 1.0; в обычных тайлах там 0, это тоже 1.0.
Клиент Everwood и vmap-экстрактор сервера его учитывают. В любом проекте сохранённый масштаб читается, рисуется и
записывается обратно, так что открытие и сохранение тайла не меняет масштабированный WMO; WMO без масштаба
пишется как 1024, как и раньше; границы MODF считаются по масштабированной модели. Менять масштаб можно только
в Everwood Mode: поле масштаба, мышь и клавиши, гизмо, мультивыделение, редактор нод и скрипты; диапазон от 0.1 до 20,
хранится round(масштаб x 1024), только равномерный; undo и redo работают. Вне Everwood Mode эти элементы масштаб WMO
не трогают.

## Map Check (проверка висящих объектов)

**Assist > Map Check (floating objects)...** открывает панель Map Check: док, по умолчанию плавающий. Панель находит
M2 и WMO, основание которых ни на что не опирается, и исправляет их обычным путём undo. Каждое исправление помечает
тайлы изменёнными, Ctrl+Z его отменяет.

**Тайлы.** Сетка 64x64 показывает тайлы карты; несуществующие тайлы серые. Щелчок или протяжка выделяет тайлы;
первая задетая клетка решает, выделять или снимать. Кнопки: **Current tile**, **Loaded tiles**, **All tiles**,
**Clear**; число выбранных тайлов показано под сеткой. **Run check** проходит выбранные тайлы, ближние к камере
первыми. Незагруженные тайлы грузятся в фоне, не больше 4 одновременно, с индикатором и кнопкой **Cancel**. После
проверки тайл выгружается, как это делает сам Noggit с дальними тайлами. Тайл, изменённый исправлением, остаётся
загруженным до сохранения. Каждый объект проверяется один раз, на тайле, где стоит его позиция.

Сама проверка тайлы не меняет. Если после проверки тайлы помечены изменёнными, это штатный Noggit: когда на двух
загруженных тайлах есть объекты с одинаковым uid, он даёт одному из них новый uid и помечает тайл изменённым (в логе
«UID ... is already in use»). Проверка грузит много тайлов сразу, поэтому встречает такие дубли чаще, чем полёт по
карте. Эти тайлы остаются загруженными, как любой изменённый тайл; сохраните их, чтобы новые uid остались.

**Скорость** (карта Everwood 0, сборка RelWithDebInfo): 2 загруженных тайла с 851 объектом проверяются меньше чем за
1 с. 36 тайлов с 11 717 объектами занимают 40 с при холодном диске. 97 тайлов с 40 041 объектом занимают 15 с. Вся
карта, 741 тайл с 229 756 объектами, занимает 870 с. Редактор во время проверки остаётся отзывчивым: проверка идёт
кусками по 30 мс.

**Основание.** У M2 берутся все вершины с трансформацией экземпляра (позиция, поворот, масштаб). Основание — слой
геометрии над самой нижней вершиной:
- растения: 5% высоты, но от 0,3 до 0,6 ярда; так у дерева берётся кольцо ствола, а не крона;
- остальное: 25% высоты, от 0,4 до 3 ярдов.

Самая нижняя вершина этого слоя в каждой клетке сетки 5x5 становится точкой основания. У WMO лучи идут вверх из-под
коробки по сетке 7x7 (15x15, если попало меньше 3 лучей). Первое попадание — низ WMO, слой от 0,5 до 4 ярдов. WMO
больше 256 ярдов не проверяются.

**Опора.** Опора под точкой — самое высокое из:
- ландшафта ADT, по точной высоте треугольника под точкой (в дырах ландшафта нет);
- воксельной земли Everwood там, где столбец правился (там она заменяет ландшафт);
- геометрии WMO (полы, мосты, крыши);
- других M2 (ящики, столы, камни). Растения никого не держат.

Поверхность WMO или M2 засчитывается, только если она не выше точки больше чем на 1 ярд. Поверхность жидкости
держит точки основания от уровня воды до 3 ярдов под ним, поэтому кувшинки, лодки и причалы плавают. Внутри
закрытой группы WMO, где под точкой есть пол, ландшафт не учитывается: пол погреба под землёй всё равно пол. Точка,
под которой нет вообще ничего (дыра ADT без WMO под ней, например дверь погреба), в подсчёт не входит.

**Проверки.** Зазор = высота точки минус высота опоры.
- **Floating** (висит): ни одна точка не ближе порога (по умолчанию **0,3 ярда**) к опоре. Значение —
  наименьший зазор (высота висения) или «no ground».
- **Partly floating** (частично висит): часть точек касается, но не меньше заданной доли (по умолчанию **20%**)
  висит выше порога (у растений порог вдвое больше). Нужно хотя бы 3 точки с опорой. Значение — доля и самый
  большой зазор.
- **Buried** (закопан): все точки ниже опоры больше чем на **2 ярда**. По умолчанию проверка выключена: многие
  камни утоплены нарочно.

Дерево на пологом склоне не попадает в список: кольцо ствола касается земли. Модели, в пути которых есть слово из
**Skip models with**, не показываются никогда. По умолчанию это critter, bird, butterfl, firefl, banner, lantern,
chain, hanging, torch, lights/, cloud, smoke, fog, spell, _fx и sky: всё, что висит или летает нарочно.

**WMO overlap** (по умолчанию включено) — список «проверьте, пожалуйста» для зданий, которые врезаются друг в
друга. Сама проверка ничего не исправляет: некоторые пересечения сделаны нарочно (башня, встроенная в стену, мост,
лежащий на опоре).
- **Пары.** Два WMO проверяются, когда их боксы пересекаются. Пара принадлежит тайлу, на котором стоит WMO с меньшим
  uid, так что пара на границе тайлов проверяется один раз, а выбор тайлов ограничивает проверку, как и для остальных.
- **Настоящая геометрия.** Треугольники каждого WMO (все: видимые и только для коллизии) один раз за проверку
  переводятся в мировые координаты экземпляра (позиция, поворот, масштаб) и раскладываются по сетке; после проверки
  кэш сбрасывается.
- **Значение: глубина проникновения.** Это выборочное «наименьшее расстояние выталкивания». На треугольниках каждого
  WMO внутри пересечения двух боксов берутся точки (через 1 ярд, при большой площади шаг растёт, чтобы точек было не
  больше 1200; сначала грубый проход с шагом 2,5 ярда, и если ни одна точка не внутри другого WMO, пара на этом
  заканчивается). Точка считается внутри другого WMO, если лучи в 18 направлениях (6 осей, 8 диагоналей, 4
  горизонтальные диагонали) попадают в него во всех направлениях, кроме не более чем 2: луч может выйти через открытую
  дверь или окно. Вдоль каждого направления A нужно сдвинуть на наибольшее расстояние от его внутренней точки до места,
  где луч окончательно выходит из B (последнее попадание), а внутренние точки B должны так же выйти из A в обратном
  направлении. Значение строки — наименьшее из этих 18 расстояний, в ярдах: на сколько нужно сдвинуть одно из двух
  зданий в самом выгодном из 18 направлений, чтобы ни одна точка выборки не осталась внутри другого. Туда, где нужна
  эта величина, ведёт **Jump**. Стена, вдвинутая в другое здание на 3 ярда, даёт 3,0 ярда (проверено на
  humantwostory.wmo: 0,6 / 1,6 / 2,6 / 3,6 ярда при сдвиге на 0,6 / 1,6 / 2,6 / 3,6 ярда после первого касания).
  Маленькое здание в комнате большого находится внутри большого, поэтому попадает в список; его значение — кратчайший
  путь наружу, часто вниз сквозь пол. Точки, которые по пути войдут в другое здание, не учитываются, поэтому длинное
  тонкое пересечение выглядит мельче, чем есть.
- **Тайлы под боксом.** WMO, пересекающий один из WMO тайла, может быть привязан только к соседнему тайлу, поэтому
  перед составлением пар тайла загружаются тайлы под боксами его WMO (и потом выгружаются, если не изменены). Так
  результат не зависит от того, что случайно было загружено.
- **Касание** не попадает в список: пара с глубиной не больше **Overlap: touching within** (по умолчанию **0,2 ярда**)
  только касается. Две тонкие открытые формы (два забора, две односторонние стены) ничего не охватывают, поэтому их
  пересечение не сообщается.
- **Duplicate WMO** (своя галочка, по умолчанию включена) сообщает об одной и той же модели дважды на одном месте
  (в пределах 0,05 ярда, 0,5 градуса, тот же масштаб). Такая пара не сообщается ещё и как пересечение.
- **Строка.** В колонке Object — обе модели и оба uid. **Jump** ставит камеру к самой глубокой точке и выделяет оба
  WMO. Исправления нет; вместо Fix кнопка **Select both**. **Ignore** записывает пару (оба uid и пути моделей, в любом
  порядке) в тот же файл игнорирования, с полями `uid2` / `model2`. **Fix all shown** пропускает пары, **Select all
  shown** выделяет оба WMO пары.
- **Скорость** (карта Everwood 0, сборка RelWithDebInfo): один тайл с 4 тестовыми парами — меньше 1 с. 97 тайлов с
  499 парами, все проверки включены: 44 с, из них пары — 18 с. Вся карта, 741 тайл с 1348 парами, включены только
  проверки WMO: 83 с, из них пары — 35 с, а перевод 6,6 млн треугольников 1377 WMO — 0,9 с.
- **Не проверяется:** доодады WMO (M2, расставленные самим WMO), жидкости WMO и M2 внутри стен WMO.

**Исправления.** В строке: **Jump** (камера к объекту, объект выделяется), **Fix** (исправление по умолчанию;
стрелка открывает остальные) и **Ignore**. **Fix all shown** исправляет все строки списка одним шагом undo.
**Select all shown** выделяет объекты списка.
- **Rest**: опускает (или поднимает) объект, пока наименьший зазор не станет 0. Поворот и масштаб не меняются.
  Это исправление по умолчанию для Floating.
- **Settle**: опускает объект, пока не исчезнет самый большой зазор. Другая сторона уходит в землю, и строка пишет,
  насколько. Это исправление по умолчанию для Partly floating.
- **Align to terrain**: строит плоскость по опоре под основанием методом наименьших квадратов (у мелких объектов —
  по кольцу радиусом 1,5 ярда). Ось «вверх» объекта наклоняется к этой плоскости с сохранением направления, затем
  объект опускается на опору. Наклон не больше **Align: max tilt** (по умолчанию 30°).
  - **Align: upright** решает, остаётся ли объект прямым. По умолчанию «Plants upright (by model name)»: если в пути
    есть tree, bush, plant, shrub, flower, fern, grass, palm, vine, reed, cactus, mushroom, lamp или torch, объект
    остаётся прямым, а камни, ящики, заборы и здания наклоняются.
  - В меню Fix есть «Align, keep upright» и «Align, tilt (even plants)», чтобы переопределить правило для одного щелчка.

Те же Rest и Align есть в режиме объектов для выделения, каждое одним шагом undo:
- **Rest selection** / Edit > «Rest on ground (Map Check)» / **Shift+Page Down**;
- **Align selection** / Edit > «Align to terrain (Map Check)» / **Ctrl+Page Down**.

Оба есть и в контекстном меню инструмента объектов.

**Список игнорирования.** **Ignore** записывает находку в `<проект>/everwood/mapcheck_ignore.json`. Запись задаётся
картой, uid, путём модели (без учёта регистра и вида слэшей) и видом проверки, так что тот же uid с другой моделью не
скрывается. Игнорируемые строки скрыты, пока не включено **Show ignored**. **Un-ignore** (в строке или для выделенных
строк) удаляет записи. Файл читается при открытии карты.

**Объекты следуют за землёй.** Галочка **Objects follow the ground** есть в панели и рядом с галочками привязки
инструментов Raise / Lower и Flatten / Blur; все копии синхронны, настройка сохраняется. По умолчанию она
**включена**. Она двигает только объекты, которые стояли на земле до мазка, и только по вертикали, ровно на столько,
на сколько сдвинулась земля под их основанием. Сдвиги входят в тот же шаг undo, что и мазок. Висящие, закопанные,
стоящие на WMO или на других M2 объекты остаются на месте. Когда галочка включена, она заменяет для этих инструментов
штатную привязку Noggit «Snap M2/WMO objects», которая смотрит только на точку начала координат объекта; две галочки
привязки по-прежнему решают, следуют ли M2 и/или WMO. Когда галочка выключена, работает штатная привязка, как раньше.
- **Как это работает.** Когда мазок впервые доходит до объекта, его основание проверяется с полной опорой. Объект
  «стоит», если точка основания касается ландшафта или воксельной земли. Его зазор до ландшафта / воксельной земли
  запоминается, и после каждого мазка объект сдвигается на изменение. Кэш сбрасывается в конце действия мазка, так
  что мазок стоит одного расчёта основания на объект под кистью и ничего за кадр.
- **Покрыто:** Raise / Lower (все кисти, включая штамп-картинку), Flatten, Blur и воксельные инструменты Everwood
  (копать, насыпать, сглаживать, выравнивать, level, мост, рампа; не покраска).
- **Не покрыто:** правки выделенных вершин, стек кистей, редактор нод, скрипты и правки модов Noggit.

**Для будущих проверок:** id в `MapCheck::checkTypes()`, значение `Kind` с именем в `kindId` / `kindLabel` и находки
`Finding` — либо для одного объекта в `checkObject`, либо в проходе по тайлу, как проход WMO overlap в
`MapCheckPanel::processTile`. Находка о двух объектах ставит `Finding::pair`, `uid2` и `model2`; список, Jump, Ignore
(по ключу пары) и смоук-команды её обрабатывают.

## ID объектов (UID)

У каждого M2 / WMO есть уникальный ID (UID). Новые объекты Noggit нумерует от счётчика карты (max UID), который
хранится в `<project>/uid.ini` (или в MySQL, если проект его использует).

**Что значит окно.** «Object IDs were renumbered» (раз за сессию) появляется, когда на тайле у объекта ID уже занят
другим объектом. Так бывает, когда ADT пришли не из этого Noggit (другой маппер, генератор, ADT-портер, перенос
карты), а сохранённый счётчик ниже реальных ID.

**Что теперь делает Noggit.**
- При входе в карту с сохранённым max UID и включённой настройке «Always check for max UID» (по умолчанию да)
  Noggit просматривает все ADT карты (в отдельном потоке, окно остаётся живым) и берёт наибольший ID. Сохранённое
  значение только растёт. Около 5-15 с на карте Everwood из 741 тайла; пишется в лог (`UID scan of map N: ... ms`).
  Первый новый объект или первый конфликт ждёт конца скана.
- Если конфликт всё же случился при загрузке тайлов (проверка выключена или ADT изменили снаружи), первый конфликт
  один раз просматривает карту, поднимает счётчик выше всех ID и сохраняет его, затем даёт объекту новый ID. Тайл
  помечается изменённым: сохраните его. Новые объекты после этого не конфликтуют.
- На карте с уже верным счётчиком ничего не меняется.

**Когда нужен «Fix all UIDs».** Только чтобы один раз перенумеровать всю карту (дубли между тайлами, которые нужно
убрать насовсем, или карта от старых инструментов): Editor > Force uid check on next opening, затем «Fix all UIDs».
Это медленнее и переписывает все ADT; для обычной работы хватает автоматического исправления.

