# PoliteMonsters

D2RLoader plugin for Diablo II: Resurrected. While an inventory-style screen is open, monsters 
and friendlies stop attacking and the player cannot walk or run. The world itself keeps running. 
Closing the screen returns control immediately.

Works on D2R **3.0.91636** (single player). Addresses are hardcoded for that build.

## What it does

| Situation | Behaviour |
|---|---|
| Inventory / character / skills / quest log / waypoint / cube / stash / hireling / party / options open | Monster AI thinks postponed, player walk/run requests refused |
| F9 pressed | Same gate toggled manually |
| Screen closed | AI resumes on its next think, movement works normally |
| World, timers, buffs, projectiles in flight | Keep running |

Panels are detected through `SharedEventService` UI messages (`OpenPanel` / `ClosePanel` with
layout names), not by polling.

## What it does not do

- It is not a pause. The game world continues; only monster AI and player movement are held.
- Projectiles and effects already in flight still travel and can still hit. There is no god
  mode and no damage immunity.
- Movement skills (teleport, charge, whirlwind) are not blocked. Only walk/run requests are.
- No `pause`, no `god`, no `monfreeze` globals are touched. Those were the old design and are
  gone.
- Multiplayer is untested.

## How it works

Monster AI runs as game events. The event executor calls the type-2 think handler and frees the
event afterwards. Dropping the call kills the AI event chain permanently, which is what earlier
builds did. This plugin instead keeps the chain alive:

- Blocks `0x4A2A00` (AI think handler) while a panel is open. Each blocked think is re-queued
  for the next frame with `0x48B890` (remove pending type-2 event) + `0x48B720` (add type-2
  event), the same pattern the engine's own idle tactic uses.
- Blocks `0x4F3C70` and `0x4F3B80` (player walk/run request handlers, packet table
  `0x1D2A790`). While open they return success without creating a path. Input device is
  irrelevant: mouse and controller both send the same packets.

All hooks are inline hooks installed through D2RLoader, byte-verified against the game image.
Closing the panel flips one atomic flag; nothing to wake, no unit state written, no stuck NPCs.

## Install

1. Install D2RLoader for the matching game build.
2. Copy `d2r-politemonsters.dll` into `d2rloader/plugins/`.
3. Remove any older `d2r-pause.dll` from that folder — both would install the same hooks.

Log lines on open/close show hook state and counts:

```
ai: AI dispatcher hooked at 0x4A2A00.
ai: walk request hooked at 0x4F3C70.
ai: walk-to request hooked at 0x4F3B80.
ai: engaged (PlayerInventoryExpansionLayout), monster AI postponed.
ai: released (PlayerInventoryExpansionLayout), postponed=N.
ai: dispatcher resumed after release.
```

## Build

Requires CMake ≥ 3.29, MSVC, and the D2RLoader PluginSDK.

```sh
cmake -S plugin -B plugin/build -DD2RL_SDK_DIR=<path-to-PluginSDK>
cmake --build plugin/build --config Release --target d2r-pause
```

Output: `plugin/build/bin/d2r-politemonsters.dll`.

## Files

- `plugin/pause.cpp` — main plugin (`d2r-politemonsters.dll`)
- `plugin/imagedump.cpp` — in-process memory dumper used for reverse engineering
- `tools/scan_rip_refs.py` — RIP-relative xref scanner (capstone, handles memory-dumped images)
- `RESEARCH.md` — address notes, disassembly findings, failed attempts

## License

None granted. Do not redistribute.
