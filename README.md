# D2RPause

> **⚠️ WARNING — EXPERIMENTAL, BUGGY, NOT RECOMMENDED FOR USE.**
>
> Proof-of-concept D2RLoader plugin. Do not install for normal play. Known broken behaviours
> are listed below. Nothing here is upstream-supported. Use at your own risk.

D2RLoader plugin for Diablo II: Resurrected that pauses the world while UI screens
(inventory, character, skills, quest log, waypoint, stash, …) are open, so screens can be
used while the game world is frozen. Each keyboard/mouse/controller input advances the world
by a few frames. God mode is enabled while paused.

## Status

| Area | State |
|---|---|
| Pause on screen open/close (layout name match) | works |
| Input → world tick (keyboard, mouse, XInput pads) | works |
| `god` while paused, restore on close | works |
| Manual pause toggle (F9) | works |
| Enemies stay still during input ticks | **broken** — without `monfreeze` they advance a few frames per input |
| Player stays still when a screen opens mid-walk | **broken** — the server path keeps running; player drifts per input |
| `monfreeze` support | **disabled** — holding `monfreeze` while paused + moving items reliably leaves NPCs permanently frozen (see below) |

### Known bug: stuck NPCs

`monfreeze 1` while the world is paused, then moving any inventory item (slot→slot, same
slot, drop to ground), leaves monsters/NPCs frozen after unpause until they despawn by
distance. `monfreeze` without pause is fine. Root cause not found; plugin therefore does not
set `monfreeze`.

## How it works

No hooks. The plugin locates the decrypted game image through D2RCore's game-base slot and
writes the same globals the loader's debug features use (runtime RVAs for D2R **3.0.91636**;
these do not exist in the packed on-disk `D2R.exe`):

- `pause` dword `D2R.exe+0x2A23448` — world frame gate (`pause && !advance` skips the world block)
- `advance` dword `D2R.exe+0x2A2344C` — one-frame advance request, engine clears it per frame
- `god` bytes `D2R.exe+0x2AA6A69`, `+0x2AA6A6A`, `+0x2AA6200`

Screen detection uses `SharedEventService::registerUiMessageListener` (`PanelManager` /
`OpenPanel` / `ClosePanel` with layout names, e.g. `PlayerInventoryExpansionLayout`).

Versions are hardcoded for one game build. Do not expect them to work on another.

## Files

- `plugin/pause.cpp` — main plugin (`d2r-pause.dll`)
- `plugin/imagedump.cpp` — in-process memory dumper used to create the runtime image dump and
  shadow-module walk during research
- `tools/scan_rip_refs.py` — RIP-relative xref scanner (capstone; handles memory-dumped images)
- `RESEARCH.md` — working notes: confirmed addresses, disassembly findings, failed attempts,
  the stuck-NPC repro

## Build

Requires CMake ≥ 3.29, MSVC/clang-cl, and the D2RLoader PluginSDK.

```sh
cmake -S plugin -B plugin/build -DD2RL_SDK_DIR=<path-to-PluginSDK>
cmake --build plugin/build --config Release
```

Copy `plugin/build/bin/d2r-pause.dll` into `d2rloader/plugins/`.

## License

None granted. Do not redistribute.
