# DESIGN: Everwood Noggit World Editor (`NOGGITEW`)

**Status:** Design v1 (2026-12-10) · **Ledger:** `L20261209-NOGGITEW`

## 1. Goal & Scope

Provide a Noggit Cinder mod (**Everwood World Editor**, `everwood_world_editor`) and its supporting server/website/Noggit-API layers so authorized staff (**Owner** and **Lead Masters** only) can:

1. Connect Noggit to Everwood (`everwood.gg`), verify credentials and the special access flag `+NOGGITEDIT`.
2. Load NPC spawns (`creature`), GameObject spawns (`gameobject`), and creature waypoint patrol paths (`creature_movement`, `creature_movement_template`) for the ADT tiles currently open in Noggit.
3. View and edit them visually in Noggit's 3D viewport and World Editor dock panel:
   - Move, rotate, add (from template search), delete, and edit spawn metadata for NPCs and GameObjects.
   - View and edit waypoint path nodes (move, append, insert, delete, snap to ground, edit `waittime` and `orientation`).
4. Keep all edits **local to the Noggit project** in a versioned changeset file (`<project>/everwood/world_editor/<MapDirectory>.eweproj.json`) so work persists across saves/reopens without touching any live database.
5. Export a deterministic, GTID-safe **SQL patch + rollback** (`<project>/everwood/export/<MapDirectory>-world-<stamp>.sql` and `...-ROLLBACK.sql`) for the orchestrator to review and apply.

Non-goals:
- No direct MySQL connection or writes from Noggit.
- No live server reload or SQL execution from the mod or website.
- No modification of ADT terrain/M2/WMO placement files for NPCs/GOs (these live in `tw_world` and are kept separate from client ADT files).

---

## 2. Permission Flag: `+NOGGITEDIT`

### 2.1 Server Flag Definition
Added to `G:\mangos\tortoise-wow\bin\Debug\lua_scripts\MonkeyPermissions\MonkeyPermissionFlags.ext`:

- **Flag:** `NOGGITEDIT` (shown in UI as `+NOGGITEDIT`)
- **Group:** `build` (`sort = 135`)
- **Own-scoped:** `0` (`false` — world-level editor export, not per-GM-owned entity)
- **EN label / desc:** `"Noggit world editor"` / `"Connect the Noggit World Editor mod to Everwood to view and edit NPC spawns, patrol paths and GameObject placements for SQL export."`
- **RU label / desc:** `"Редактор мира Noggit"` / `"Подключать мод редактора мира Noggit к Everwood для просмотра и правки спавнов NPC, маршрутов патрулей и объектов с выгрузкой в SQL."`
- **Default levels:** **Level 4** (`Admin` / Lead Master, `core_rank = 4`) and **Level 5** (`Owner`, `core_rank = 5`) ONLY (`r4` in `defaults`). Levels 1–3 (`Observer`, `Moderator`, `GM`) do **not** receive it by default.

### 2.2 Generated & Incremental SQL
1. Regenerate via `py -3 tools/MonkeyStudioGenerateFlags.py`:
   - `sql/custom/MonkeyStudio_permissions_v1.sql`
   - `crates/monkey-studio/src/monkey_permission_catalog.rs` (on benilla branch for parity)
2. Incremental SQL migration for existing DBs:
   - `sql/custom/2026-12-10_monkey_noggitedit_flag.sql` (idempotent `INSERT ... ON DUPLICATE KEY UPDATE` on `monkey_permission_flag`, `INSERT IGNORE` for levels `4` and `5` in `monkey_permission_level_flag`, `UPDATE monkey_permission_meta SET version = version + 1 WHERE id = 1`).
   - `sql/custom/2026-12-10_monkey_noggitedit_flag_ROLLBACK.sql`.

---

## 3. Website Authentication & Read API (`website/`)

### 3.1 Personal Noggit World Editor Keys (`eww1_`)
Reuses the proven personal API-key pattern of `lib/wmoKeys.ts` (`web_wmo_key`, `ewn1_`), cleanly separated for `+NOGGITEDIT` so Lead Masters do not need `wmo.generate` and keys remain strictly purpose-bound:

- **Format:** `eww1_` + 43 base64url chars (32 random bytes, total 48 chars).
- **Storage:** `tw_web.web_noggit_world_key` (Drizzle migration `0053_noggit_world_editor.sql`):
  - `id` (PK), `account_id`, `label` (max 40 chars), `key_hash` (64-hex `HMAC-SHA256(deriveKey('noggitWorldKey'), key)`), `hint` (`eww1_xxxx…yyyy`), `created_at`, `last_used_at`, `revoked_at`.
  - Max 5 active (non-revoked) keys per account.
  - Raw key is returned **once** at creation time and never logged or stored.
- **Key Management UI & Routes (session-authenticated):**
  - Page: `/[lang]/admin/noggit-editor` (+ card link on `/[lang]/admin/index.astro` when eligible).
  - API: `GET / POST /api/admin/noggit-editor/keys` (create / list / `?revoke=<id>`).
  - **Gate:** loads session, reads `tw_world.monkey_permission_*` + `tw_logon.account.rank` via `loadAccount(session.accountId)` (`src/lib/accessFlags/store.ts`). Account must have `rank >= 1` AND `effective.includes('NOGGITEDIT')`. Returns **`404`** (not 403) to everyone else so the tool never confirms its existence to unauthorized users.
- **Bearer Key Verification on Mod API Routes:**
  - Header: `Authorization: Bearer <eww1_key>`.
  - `401 { error: 'key' }` (`WWW-Authenticate: Bearer`) if header missing, malformed, unknown, or revoked.
  - Re-checks `loadAccount(holder.accountId)` on **every** request: if the account lost `rank >= 1` or `+NOGGITEDIT` (via level change or account override), returns `403 { error: 'forbidden' }` immediately.
  - `429 { error: 'rate' }` via `ratelimit.ts` buckets:
    - `noggitWorldCheck`: 60 / hour per key (`whoami`)
    - `noggitWorldRead`: 240 / 10 min per key (`spawns`, `templates`, `template`)
    - `noggitWorldFail`: 30 / 15 min per IP (never extended)
  - `503 { error: 'server' }` if game/web DB or grants are unavailable.
  - All responses set `Cache-Control: no-store, private`.

### 3.2 Read Endpoints

1. `GET /api/noggit/world/whoami`
   - Returns:
     ```json
     {
       "ok": true,
       "accountId": 1,
       "actor": "Username",
       "rank": 5,
       "level": { "id": 5, "nameEn": "Owner", "nameRu": "Владелец" },
       "flags": ["...", "NOGGITEDIT"]
     }
     ```
2. `GET /api/noggit/world/spawns?map=<mapId>&tiles=<tx_tz,tx_tz,...>`
   - Validates `map` (non-negative int `0..9999`) and `tiles` (`1..25` entries matching `^(\d{1,2})_(\d{1,2})$` with `0 <= tx, tz <= 63`).
   - Converts each Noggit ADT tile `(tx, tz)` to WoW server world X/Y bounds (`MID = 17066.666666666666`, `TILE = 533.33333333333333`):
     - `Y in [MID - (tx + 1) * TILE, MID - tx * TILE)`
     - `X in [MID - (tz + 1) * TILE, MID - tz * TILE)`
   - Queries `tw_world` (parameterized `gamePool().execute`):
     - `creature` JOIN `creature_template` (`guid, id, map, position_x, position_y, position_z, orientation, spawntimesecsmin, spawntimesecsmax, wander_distance, movement_type, spawn_flags, name, subname, display_id1`).
     - `gameobject` JOIN `gameobject_template` (`guid, id, map, position_x, position_y, position_z, orientation, rotation0, rotation1, rotation2, rotation3, spawntimesecsmin, spawntimesecsmax, animprogress, state, spawn_flags, name, type, displayId, size`).
     - `creature_movement` for all returned creature `guid`s (`id, point, position_x, position_y, position_z, orientation, waittime, wander_distance, script_id`), ordered by `id ASC, point ASC`.
     - `creature_movement_template` for all distinct returned creature `entry` (`id`) values (`entry, point, position_x, position_y, position_z, orientation, waittime, wander_distance, script_id`), ordered by `entry ASC, point ASC`.
   - Returns `200 { ok: true, map, tiles, creatures, gameobjects, paths: { byGuid, byEntry }, counts }` (capped safely, e.g. 5000 creatures + 5000 GOs per request with `truncated` flag if hit).
3. `GET /api/noggit/world/templates?kind=creature|gameobject&q=<text>&limit=50`
   - Searches `creature_template` or `gameobject_template` by exact numeric `entry` OR `name LIKE ?` (`%escaped%`), ordered by `entry ASC`, capped at `<= 50`.
4. `GET /api/noggit/world/template?kind=creature|gameobject&entry=<id>`
   - Exact single template lookup (`404 { error: 'notFound' }` if missing).

### 3.3 Required Database Grants (`'web'@'%'`)
Read-only `SELECT` only:
```sql
GRANT SELECT ON `tw_world`.`creature` TO 'web'@'%';
GRANT SELECT ON `tw_world`.`creature_template` TO 'web'@'%';
GRANT SELECT ON `tw_world`.`creature_movement` TO 'web'@'%';
GRANT SELECT ON `tw_world`.`creature_movement_template` TO 'web'@'%';
GRANT SELECT ON `tw_world`.`gameobject` TO 'web'@'%';
GRANT SELECT ON `tw_world`.`gameobject_template` TO 'web'@'%';
```

---

## 4. Noggit C++ Overlay & Panel API (`noggit-red`, branch `everwood-world-editor`)

Bumps `Noggit::Mods::API_VERSION` to `4` (additive to API 2; `stage_update` remains on `noggit-mods-api3`). Adds a new mod permission `"world_overlay": true` in `mod.json`.

### 4.1 Coordinate System Contract
- **Noggit world:** `x, y (up), z`
- **WoW server world:** `X = MID - z`, `Y = MID - x`, `Z = y` (where `MID = 17066.666666666666`, `TILE = 533.33333333333333`).
- **WoW orientation (radians, CCW from WoW +X North):**
  - Forward vector in Noggit coords: `(-sin(orientation), 0, -cos(orientation))`.
  - Pure-yaw GameObject quaternion in `tw_world.gameobject`: `rotation0 = 0, rotation1 = 0, rotation2 = sin(orientation / 2), rotation3 = cos(orientation / 2)`.

### 4.2 New C++ Modules & Integration
1. `src/noggit/mods/ModOverlay.hpp/.cpp`:
   - Holds per-mod 3D markers (`OverlayMarker`: `id, kind, pos, orientation, radius, color, selected, dirty, label`) and polylines (`OverlayPath`: `id, color, closed, points`).
   - Renders inside `MapView::draw_map()` (after `WorldRender::draw` / before `ImGui` gizmo pass) using `Primitives::Sphere`, `Primitives::WireBox`, and `Primitives::Line` (facing arrows & path segments).
   - **3D Picking:** On left-click release in `MapView` (when not dragging/using `ImGuizmo` and when a mod has active overlay markers + click handler), tests the view ray against visible markers (nearest sphere/box hit within screen-adjusted pick radius) and emits `select` event to the owning mod.
   - **3D Transform Gizmo:** When a mod marks a marker `selected = true` and `draggable = true`, `MapView` runs `ImGuizmo::Manipulate` on that marker (supporting Translate and Y-axis Rotate). When the gizmo finishes moving/rotating (or on live update + commit), emits `transform` event (`{ type = "transform", id, pos, orientation }`) to the mod.
2. `src/noggit/mods/ModWorldPanel.hpp/.cpp`:
   - A dockable `QDockWidget` ("World Editor", right dock area, toggled from menu or `mod.panel_set_visible(true)`).
   - Declarative state-driven UI updated by the mod via `mod.panel_set_state(table)` and sending user actions back via `mod.panel_on_action(fn)`:
     - Connection banner (status text, Connect / Settings buttons).
     - Tile sync bar (Sync Loaded Tiles button, layer toggles: NPCs / GOs / Paths / Modified Only, search filter).
     - Entity list (filtered NPCs / GOs / Waypoint nodes with Jump / Select / Delete).
     - Selected Inspector (display-only ID/Name + editable X, Y, Z, Orientation, WaitMs, SpawnTimeMin, SpawnTimeMax, WanderDistance, MovementType + Snap to Ground + Add NPC/GO/Waypoint buttons).
     - Changeset footer (pending count, Save Changeset, Export SQL + Rollback, Discard Selected / All).
3. `ModApi.cpp` new gated bindings (`"world_overlay": true`):
   - `mod.loaded_tiles()` -> `{ { x, z }, ... }`
   - `mod.ground_height(pos)` -> `number | nil` (terrain height at `pos.x, pos.z`)
   - `mod.camera_look_at(pos [, distance])` -> moves camera near `pos` to inspect a spawn/node
   - `mod.overlay_set_markers(markers)`
   - `mod.overlay_set_paths(paths)`
   - `mod.overlay_clear()`
   - `mod.overlay_on_event(fn)` (`fn({ type="click"|"transform", id=..., pos=..., orientation=..., button=... })`)
   - `mod.panel_set_visible(bool)` / `mod.panel_is_visible()`
   - `mod.panel_set_state(state_table)`
   - `mod.panel_on_action(fn)` (`fn({ action=..., ... })`)

---

## 5. Noggit Mod: `everwood_world_editor`

Located at `G:\mangos\tortoise-wow\custom\noggit-mods\everwood_world_editor\` (and deployed to `G:\noggit-red-master\mods\everwood_world_editor\` + `build\bin\RelWithDebInfo\mods\everwood_world_editor\`).

### 5.1 Project Changeset File
Stored inside the open Noggit project:
`<project>/everwood/world_editor/<MapDirectory>.eweproj.json`

Format (`version = 1`):
```json
{
  "format": "everwood_world_editor",
  "version": 1,
  "mapId": 0,
  "mapDirectory": "Azeroth",
  "updatedAt": "2026-12-10T00:00:00Z",
  "creatures": {
    "upserts": [ ... ],
    "deletes": [ { "guid": 123, "before": { ... } } ]
  },
  "gameobjects": {
    "upserts": [ ... ],
    "deletes": [ { "guid": 456, "before": { ... } } ]
  },
  "paths": {
    "123": {
      "guid": 123,
      "kind": "guid",
      "before": [ ... ],
      "after": [ ... ]
    }
  }
}
```
- When tiles are synced from `everwood.gg`, the live server snapshot is merged **under** the local changeset: local moves, additions, deletions, and path edits always win and remain highlighted in the viewport and panel until discarded or exported.
- Every edit immediately updates the in-memory overlay and persists to `<MapDirectory>.eweproj.json` (or on Save Changeset + `on_save` hook).

### 5.2 SQL Patch + Rollback Export
Exported to:
- `<project>/everwood/export/<MapDirectory>-world-<YYYYMMDDTHHMMSS>.sql`
- `<project>/everwood/export/<MapDirectory>-world-<YYYYMMDDTHHMMSS>-ROLLBACK.sql`

SQL rules (GTID-safe, UTF-8, deterministic order):
- **Existing creature/GO `UPDATE`**: updates changed fields (`position_x, position_y, position_z, orientation, spawntimesecsmin, spawntimesecsmax, wander_distance, movement_type`, and for GO `rotation0..3`) by `WHERE guid = <guid>`. Rollback restores `before` values by `WHERE guid = <guid>`.
- **Existing creature/GO `DELETE`**: deletes spawn dependencies (`creature_movement`, `creature_addon` / `gameobject`) and `DELETE FROM creature|gameobject WHERE guid = <guid>`. Rollback re-inserts the full `before` row.
- **New creature/GO `INSERT`**: computes safe sequential GUIDs without `CREATE ... SELECT`:
  ```sql
  SET @ew_c_base := (SELECT COALESCE(MAX(guid), 0) FROM creature);
  SET @ew_c_new_1 := @ew_c_base + 1;
  INSERT INTO creature (...) VALUES (@ew_c_new_1, ...);
  ```
  If the new creature also has a local waypoint path, its `creature_movement` rows reference `@ew_c_new_1`! Rollback deletes by exact `(map, id, position_x, position_y, position_z)` tuple (or exact path rows for newly added creatures).
- **Waypoint Path (`creature_movement`)**: deletes existing rows `WHERE id = <guid>` and inserts the new contiguous `1..N` rows (`id, point, position_x, position_y, position_z, orientation, waittime, wander_distance, script_id`), plus updates `creature.movement_type = 2` (if waypoints > 0 and previously 0) or `0` (if cleared). Rollback restores the exact `before` `creature_movement` rows and original `creature.movement_type`.
