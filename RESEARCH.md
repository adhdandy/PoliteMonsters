# D2RPause — Research Notes

Status: research plus minimal test plugin. Static audit done. Dynamic split-frame trace next.

Bottom line: true pause required. NPC freeze and `nogethit` are guards only. Primary path: split-frame world-update hook. Fallback: zero-delta tick or selective world pause.

## Goal

Pause D2R gameplay while inventory screen open. Singleplayer/offline. Keep inventory interactive.

## Target Environment

| Item | Value |
|---|---|
| Game dir | `D:\Spiele\Diablo II - Resurrected` |
| `D2R.exe` | `3.0.91636` |
| `D2RLoader.exe` | `1.3.1-beta` |
| `D2RCore.dll` | 18,938,712 bytes |
| `D2R_loader.dll` | 8,404,176 bytes |
| Existing plugins | `Controller QOL Updates.dll`, `d2rl-belt-refill.dll` |
| Public RVA research build | mostly `3.3.93847` — **mismatch** |

## D2RLoader Plugin Support

Confirmed. Native DLL plugins first-class.

- Plugin = Windows x64 C++ DLL.
- Build: CMake 3.29+, MSVC or clang-cl.
- Exports: `D2RLoaderGetPluginInfo`, `D2RLoaderLoadPlugin`, optional `D2RLoaderUnloadPlugin`.
- Manifest embedded as resource.
- Roles: `Client`, `Server`, `Shared`.
- `PluginFlags::NativeHooks` needed for inline hooks / native patches.
- Plugin paths:
  - `<game>/d2rloader/plugins/`
  - `<game>/mods/<mod>/d2rloader/plugins/`
- SDK release inspected: `0.4.0`. Plugin ABI `4`. Loader accepts ABI 2/3/4.

## Inventory-Open Detection

Two viable paths.

### 1. UI messages

`SharedEventService` → `UiMessageEvent` / `RegisterUiMessageListenerFn`.

Watch:
- `PanelManager:OpenPanel`
- `PanelManager:ClosePanel`

Known native panel names from VR project:
- `PlayerInventoryExpansionLayout`
- `VendorPanelLayout`
- `BankExpansionLayout`
- `HoradricCubeLayout`
- `CharacterStatsPanel`
- `SkillsTreePanel`
- `SkillSelect`
- `QuestLogPanelExpansion`
- `PauseLayoutGarden`

### 2. Native UI state

Proven in RuffnecKk RemoteStash plugin.

```cpp
GetUiStateRva          = 0xCE500
OpenInterfaceStateRva  = 0xCD7C0
CloseInterfaceStateRva = 0xC7D30

InventoryInterfaceState = 0x01
StashInterfaceState     = 0x18
CubeInterfaceState      = 0x19
```

`GetUiState(1)` = inventory open. RVA set targets D2R 3.3 research, not installed 3.0.91636. Must re-resolve per build.

Also SDK:
- `Panels::StockPanel::PlayerInventory`
- `Panels::PanelInfo::presentationState`
- `PanelService::getPanelInfo`
- `WidgetService::findPanel` / `getWidgetState`

## Pause Mechanism Findings

SDK has **no pause service**, **no pause export**, **no pause flag API**.

### D2RLoader debug keybind

D2RLoader changelog / debug keybind list:

```
PageUp — Pause
Insert — Freecam
K      — Show level info
L      — Show path info
```

Strings `PageUp` / `Pause` found in `D2RCore.dll` help table at VA `0xc0de56148d0` / `0xc0de56148d8`. Table is a keybind help list, not pause implementation. Handler located 2026-11-27: `ToggleFrameAdvance`, export ordinal 1003, RVA `0x814ae0`. See "D2RCore Loader Xref — 2026-11-27" below.

**Tested 2026-11-26:** `PageUp` freezes world, but UI keeps running: tooltips render, HP/mana orbs animate. Item moves are blocked while frozen, but one click queues. Unpause processes first queued click and completes move. Additional clicks while frozen are dropped. Potion use while frozen applies effect without removing item — desync. Not usable as steady state.

This proves item mutation needs the game/server tick, but a queued click can be flushed with a short unpause. Pulse path viable, but queue depth is one. Pulse must fire per click.

SDK `InputService` has no synthetic key injection. Only register action / listener. Prototype via Win32 `SendInput` is possible, but hacky and likely `debug_mode`-only.

### D2RCore cheat commands

`D2RCore.dll` contains cheat metadata:

- `freeze` — usage `<0|1|2>`
- description: `Sets the global freeze mode to 0, 1, or 2 based on the first argument character.`
- `monfreeze` / `monsterFreeze` — monster freeze flag
- `mongod` — monster receive-no-damage flag
- `nogethit` — player no-damage/invincibility helper. Description says prefer `god`.
- `god` — no-damage + stamina + mana cheat.

Console wrapper exists:

```
cheat <cheatname> [arguments]
help cheats [page|name]
help cheats imgui
help cheats legacy
```

So `freeze` is likely reached as:

```
cheat freeze 0
cheat freeze 1
cheat freeze 2
```

**Cheapest experiment:** run `help cheats`, then `cheat freeze 1`, `cheat freeze 2`. Observe each mode. PageUp may map to one mode.

Test each mode for:

- monsters frozen?
- projectiles frozen?
- timers/cooldowns frozen?
- item pickup/drop works?
- potion removal works?
- packets still processed?

**Tested negative (2026-11-26):** bare `freeze` command in D2RLoader console. Wrong level. Use `cheat freeze`.

SDK exposes low-level export:

```cpp
ExecuteConsoleCommand   // ordinal 14
```

Docs say it briefly enables D2R cheat flag, sends command, waits for dispatch, restores old flag.

Remaining unverified:
- Which `freeze` mode equals PageUp pause?
- Does any mode keep item operations working?
- Does any mode freeze world but keep packets processed?
- Available in normal play, or only `debug_mode`?
- Does it persist after command returns?

### Native pause panel

`D2R.exe` contains:

```
PauseLayout
PauseLayoutGarden
PausePanelMessage
pauseMenu
PauseText
PausePanel
Source\D2Client\src\UI\Widgets\PausePanel.cpp
```

Native pause menu exists. Likely opened by Esc, not exposed by SDK. No direct string xrefs found (UI names likely hash-looked-up). **Tested:** Esc while inventory open closes inventory. Opening native pause panel is not usable directly.

### Thread suspension

`D2RCore.dll` imports:

```
SuspendThread
ResumeThread
```

Inspected xrefs earlier: debugger/thread-list code, not confirmed pause. Thread suspension likely unsafe for inventory ops. Avoid.

### Loader internals

`D2R_loader.dll` shows no plain strings for `Pause`, `freeze`, `debug_mode`, `console`, `SuspendThread`. Likely packed/encrypted. `D2RCore.dll` is where debug UI strings live.

`D2RCore.dll` sections:

```
.text
.rdata
.data
.pdata
.d2rlapi
.d2rsym   // pointer pairs, not plain symbol names
.tls
.rsrc
.reloc
```

`.d2rsym` = 55,584 pairs of pointers. Not readable symbol names. Not useful without loader-side parser.

## Pause Requirements (from tests)

- Stop world simulation: monsters, projectiles, cooldowns, auras, timers.
- Keep render alive.
- Keep UI update alive.
- Keep inventory item moves working.
- Preserve cursor item and drag state.
- No client/server desync.

`PageUp` fails: item moves blocked. Potion effect applied without inventory removal. Desync.

Fundamental constraint: D2R item moves run through the game/server tick. Full tick pause blocks them. Real options: keep tick and freeze simulation time, run only inventory commands while paused, or accept pulse-unpause.

`Esc` closes inventory. Not usable directly.

## Candidate Architectures

Order: conceptual best first, then pragmatic fallback.

### A. Zero-delta simulation tick

Flow:

```
keep game/server tick running
inventory open  -> simulation delta = 0
inventory close -> restore delta
```

Pros:
- Item commands still process.
- World does not advance.
- UI stays alive.
- Closest to true pause with working inventory.

Cons:
- Must find game delta/time source.
- Must separate simulation delta from UI/audio delta.
- Zero delta may break animations, physics, timers.
- Needs `NativeHooks`.
- Per-build signature.

Verdict: **best concept**. Needs focused RE spike later. Not proven.

### B. Selective world pause

Flow:

```
keep full tick running
inventory open -> skip AI, movement, projectiles, world timers
```

Pros:
- Item system untouched.
- UI and inventory fully normal.

Cons:
- Many subsystems to find and gate.
- High regression risk.
- Per-build signatures.
- Easy to miss a damage source.

Verdict: **fallback** if zero-delta fails. Expensive.

### C. Pulse unpause (rejected)

Flow:

```
inventory open -> pause via native pause state
input action   -> unpause for 1+ ticks
               -> re-pause
```

Pros:
- Tested behavior: clicks queue while paused, unpause flushes them.
- Item moves use normal game path.
- No custom item code.
- No deep item-system RE.

Cons:
- World advances on each action.
- Queue depth 1: extra clicks while frozen are dropped.
- Must pulse on every click. No batch.
- Drag needs fallback for rapid input.
- Timing fragile.
- Repeated actions add up.
- Not a true pause.

Tested 2026-11-26:
- Frozen: click item -> no drag.
- Unpause: drag starts.
- Frozen: click item, click slot -> still dragging.
- Unpause: item lands in slot.
- Frozen: click item 1, 2, 3, 4 -> only item 1 processed on unpause. **Queue depth 1.**

Verdict: **rejected in current form**. Manual `PageUp` tapping too unreliable. Queue depth 1 makes timing critical. Only revisit if a direct native pause/unpause call is found and proven atomic per click. Still fragile.

### D. Replicate `PageUp` pause state

Flow:

```
inventory open  -> set native PageUp pause
inventory close -> clear
```

Pros:
- World freezes.
- UI renders, tooltips work, orbs animate.

Cons:
- **Item moves blocked.** Tested.
- Potion effect applies, item not removed. Desync. Tested.
- Debug-only keybind.
- Handler/flag address unknown.

Verdict: **reject**. Wrong layer.

### E. Full tick skip / thread suspend / pause panel

- Full tick skip = `PageUp` behavior. Item ops die. Reject.
- `SuspendThread` = deadlock and UI freeze risk. Reject.
- Esc / `PauseLayout` = closes inventory. Reject.

### F. NPC freeze fallback

Flow:

```
keep game running
inventory open  -> freeze 2 (hostile NPCs only)
inventory close -> freeze 0
```

Observed 2026-11-26:

- `freeze 0` — unfreeze all NPCs.
- `freeze 1` — freeze all NPCs, including friendlies.
- `freeze 2` — freeze hostile NPCs only.
- Frozen NPC animation loops in place while root motion stops. Not a stuck frame: walk/attack clip keeps playing on the spot, broken looking.
- `monfreeze 1` behaves like `freeze 1`, but `freeze 0` does not always clear it.
- Sometimes `freeze 0` leaves one NPC frozen. Possible cheat-state bug.
- Projectiles, timers, potions, item system continue. Only NPC AI/position stops.
- Potions usable. Inventory normal except frozen NPCs.
- **Not true pause.** NPC AI/position freeze only.

Pros:
- Item moves normal. Tick still runs.
- No tick conflict.
- Simple command path.
- `freeze 2` avoids freezing vendors/friendlies.
- Blocks new melee/ranged attacks by hostiles.

Cons:
- Not true pause.
- Timers, cooldowns, auras continue.
- Existing projectiles may still hit.
- Frozen animation loops in place. Root motion stops, animation controller keeps ticking.
- `freeze 0` may not clear frozen state. `monfreeze` can stick.
- Global freeze state ownership unclear. Closing inventory may clobber user/other-plugin freeze mode.
- Cheat-like. May need debug mode.

Verdict: **conditional**. Item path works, but animation loop and sticky unfreeze are ugly. Not true pause.

### G. Inventory invulnerability (`nogethit`)

Flow:

```
inventory open  -> nogethit 1
inventory close -> nogethit 0
```

Pros:
- No NPC freeze.
- No animation loop.
- Item moves, potions normal.
- Protects from projectiles and melee while inventory open.
- Much simpler than world pause.

Cons:
- Not pause. World keeps running.
- Cheat flag. May persist or mark save.
- Toggle reliability unknown.
- May not cover all damage types.
- Conflicts with user/other-plugin cheat state.

Verdict: **guard only**. Not pause. World keeps running; enemies can surround player. Reject as task solution. Useful only to stop residual projectiles during a real pause.

## Recommended Plan

1. Primary: dynamic split-frame trace. Launch through D2RLoader, break on `UpdateClientsAndAutosave` or `ProcessTcpSocketPendingReadsSynchronized`, capture runtime-decrypted caller, and locate the 25Hz authoritative update.
2. Inside that update, identify the narrow world-update call downstream of packet/item processing and upstream of unit/AI/projectile/timer work.
3. Implement inventory mirror: UI messages into `std::atomic<bool>`, covering open/close/bulk-close/toggle, session reset, and unload.
4. Hook only the world-update call via `MutationService::stageInlineHook` with `Server | NativeHooks`. Skip it while inventory is open; call original otherwise.
5. Verify potion desync disappears: item use must remove the item while world is gated.
6. If no narrow seam exists, fall back to selective subsystem pause or zero-delta simulation tick.
7. Use `nogethit` only as residual damage guard, not as pause.
8. Use `freeze 2` only as debug comparison, not final. Animation loop and sticky unfreeze disqualify it.
9. Add build guard. Refuse unknown `D2R.exe` version. Resolve signatures, not hardcoded RVAs.
10. Test offline only. Block online/TCP/IP.
11. Test matrix: inventory, stash, cube, vendor, skills, quest log, pause menu, alt-tab, item drag, save/exit.

## Test Plugin

Minimal DLL plugin. ABI 4, x64, static CRT.

- Source: `plugin/freeze_test.cpp`
- Build: `plugin/build/bin/d2r-freeze-test.dll`
- Installed: `d2rloader\plugins\d2r-freeze-test.dll`
- Hotkeys:
  - `F6` → `freeze 1`
  - `F7` → `freeze 2`
  - `F8` → `freeze 0`
  - `F9` → `cheat freeze 1` fallback
  - `F10` → toggle auto freeze
- Auto mode: inventory open → `freeze 2`; inventory close → `freeze 0`. Default **off** (`F10` toggles). Sticky freeze state risk.
- Inventory detection: `PanelManager` UI messages, panel name contains `PlayerInventory`.
- Calls `D2RCore!ExecuteConsoleCommand` by name.
- Logs accepted/failed to developer console.

Status: v0.2.0 built, installed. Awaiting auto-toggle test.

## Split-Frame Audit — 2026-11-27

Four read-only assignments completed. No worker changed files.

### SDK surface

- No direct authoritative game/server frame callback.
- `ThreadService::runOnGameThread` is queued and one-shot. Self-requeue is an undocumented heartbeat, not a frame gate.
- Overlay `FrameCallback` is draw-only, phase `AfterGameUi`. Wrong surface for simulation control.
- `MonsterDeath` is the only server-thread callback and is per-death, observation-only.
- No pause service, no simulation delta API, no world-update skip API.
- Native gate requires `MutationService::stageInlineHook`, `PluginFlags::NativeHooks`, and per-build RVA + expected-byte validation.

### Static RE result

- Shipped `D2R.exe` 3.0.91636 `.text` is encrypted at rest. Entry stub is packer-like; no usable static call graph.
- `D2RCore.dll` is D2RLoader's rebuilt core, not the 25Hz world driver.
- No 25Hz loop found in `D2RCore.dll`. Time-import call sites are console/HTTP/CASC/CRT.
- `ToggleFrameAdvance` (ord 1003, RVA `0x814ae0`) is the PageUp pause handler. It does not toggle an in-core flag: it writes the game image directly (`D2R.exe+0x2a23448` pause flag toggled, `+0x2a2344c` cleared). No in-core reader — consumer is the game's own simulation loop. See "D2RCore Loader Xref — 2026-11-27" below.
- Useful runtime anchors:
  - `UpdateClientsAndAutosave` wrapper RVA `0x814CE0`
  - `ProcessTcpSocketPendingReadsSynchronized` RVA `0x8247C0`
  - `AddPlayerToGame` RVA `0x822FC0`
  - `SendClientGameplayPacket` RVA `0x822DD0`
- Static split-frame location is **negative**. Runtime-decrypted code must be traced dynamically.

### Inventory state mirror

- Use `std::atomic<bool>` for inventory-open state. Plain `bool` is a data race.
- Track `OpenPanel`, `OpenExclusivePanel`, `ClosePanel`, `UnloadPanel`, `CloseAll`, `UnloadAll`, and `TogglePanel`.
- Reset state on `GameLeft`, `GameJoined`, and plugin unload.
- `UiMessage` listener runs during UI updates. Treat as UI-thread-confined in practice; SDK does not state it as a hard contract.
- Register high priority and always return `Continue` so a lower-priority consumer cannot hide `PanelManager` messages.
- Current test plugin does not yet implement this mirror.

### Hook architecture

- One inline hook on a narrow `D2R.exe` world-simulation update.
- Hook must sit downstream of packet/item-command processing and upstream of world unit/AI/projectile/timer update.
- Wrong layer reproduces `PageUp` failure: item moves blocked or desynced.
- Plugin role: `Server | NativeHooks`.
- Fail closed on unknown version or expected-byte mismatch.
- Keep `getInlineHookOriginal` trampoline. No trampoline means no skipping.
- Rel32 patch is unsuitable: static branch, cannot read inventory atomic, and both endpoints must stay inside the game image.

### Required dynamic spike

1. Launch game through D2RLoader so `.text` is decrypted in memory.
2. Break on `UpdateClientsAndAutosave` or `ProcessTcpSocketPendingReadsSynchronized`.
3. Capture caller into runtime-decrypted `D2R.exe`.
4. Find steady 25Hz authoritative update function.
5. Split packet/item-command processing from world update inside it.
6. Gate only the world-update call while inventory atomic is set.
7. Test item moves, potion removal, projectiles, timers, UI, and unload rollback.

## D2RCore Loader Xref — 2026-11-27 (round 2)

Three read-only static worker assignments on `D2RCore.dll` (D2RLoader 1.3.1-beta core, D2R 3.0.91636). Every anchor below re-verified byte-level by architect against the on-disk binary. File-offset deltas for cross-checks: `.text` RVA−0xC00, `.rdata` RVA−0xE00, `.data` RVA−0x1200. ImageBase `0xC0DE5000000`.

### Address-resolution mechanism — the per-build oracle

- `.d2rsym` (RVA `0x838000`) = 55,565 × 16-byte records `{void** slot; resolver_fn}`. Each `.data` slot is zero at rest; **slot+8 holds the hardcoded D2R.exe RVA**. Resolver stub `0x1b48c0`: `*slot = base + rva`.
- Base stored at `0xC0DE5716990` by `D2RCore_PrepareGame` (RVA `0x1c79c0`) after MZ/PE validation; `0x484280` bounds-checks with log `"patch range is outside D2R.exe"`.
- Verified records: idx 1525 → slot `0x7046f8` = **D2R.exe+0x2a23448**; idx 1526 → slot `0x704708` = **D2R.exe+0x2a2344c**; idx 1721 → slot `0x7050c8` = **D2R.exe+0x2a96102**.
- Consequence: the loader ships a resolved address table for this exact game build. Runtime slot read = resolved game address, no decryption or signature hunt needed. Runtime image exceeds on-disk size (deltas reach `0x3BBE8B5` > on-disk SizeOfImage `0x2776000`) — expected: `.text` is expanded/decrypted at load.

### PageUp pause handler — found

- PageUp→Pause = `ToggleFrameAdvance`, **export ordinal 1003, RVA `0x814ae0`** (`.d2rlapi`). Key dispatch itself is inside packed `D2RLoader.exe` (sections RawSize 0, no PageUp/ToggleFrameAdvance strings); core has no PageUp poll (`GetAsyncKeyState` only Esc/Tab). Help table at RVA `0x614810` is display-only, printed by `/debug keybinds` (`0x24c790`).
- Handler writes, no calls:
  1. `D2R.exe+0x2a23448` (dword) ← toggled 0/1 — the pause flag. **Consumer found 2026-11-27** in the decrypted game image (frame gates `0x8b5fe` / `0x8c83f`); world-sim block skipped while `pause && !advance`, UI/ImGui pass keeps running. See "Runtime image dump — consumer settlement".
  2. `D2R.exe+0x2a2344c` (dword) ← cleared to 0. Companion, likely pending frame counter.
- Entry gates (checked by handler, bypassable by writing memory directly):
  - in-core `g_debugDisabled` byte `0xC0DE5716A38`, set when the mod ships `data/global/.DISABLE_DEBUG` (string RVA `0x603d78`, setter `0x1f2f80`);
  - byte `D2R.exe+0x2a96102` via slot `0x7050c8` — shared debug-input gate, read by every Toggle* export (`0x814b20`…`0x814ca0`).
- Game debug-settings block `0x2a233dd`–`0x2a2344c` is reset wholesale by core `0x1f3090`.

### Cheat flag gating — verdict

- Cheat flag = game-side int via getter slot `0x704950` / setter slot `0x704968` (NULL on disk, filled externally). `ExecuteConsoleCommand` (ord 14, RVA `0x1f9a20` → body `0x1f9b90`): thread gate (caller must match dword `0x7df080` = console owner thread), then RAII guard `old = Get(); Set(1); dispatch 0x23b100 (synchronous); Set(old)`. No wait object.
- Only 3 readers of the flag, all console-command authorization (`0x1f9ba6`, `0x2343c8`, `0x247fc7`). Zero readers in frame-advance, freeze, or simulation paths.
- **Verdict: direct state write via inline hook needs neither the cheat flag nor debug_mode.** The flag exists purely to authorize one console cheat command. Only loader API entry points check debug gates — bypassed by direct memory writes. If calling exported toggles instead, gates must be clear or the call is a silent no-op (likely field cause of "toggle did nothing").

### freeze / monfreeze handlers — found in runtime game image (planted block)

- Cheat metadata table: 157 × 0x28-byte records at VA `0xC0DE560E1E0` (file `0x60D3E0`), layout `{name*, value, usage*, desc*, flags}`. `freeze` idx 67 (file `0x60DE58`): value `0x4104B0`, flags `0x100`. `monfreeze` idx 50: `0x40F5E0`. `mongod`: `0x40F5C0`.
- Those values are RVAs into a loader-planted handler block at runtime game image `0x40EFF8`–`0x411800`, registered in the runtime `.pdata` (e.g. `monfreeze` fn `0x40F5E0`–`0x40F5FF`, `mongod` `0x40F5C0`–`0x40F5DF`). The block does not exist in on-disk D2R.exe: runtime `.text` is expanded/remapped (SizeOfImage `0x5643000` vs on-disk `0x2776000`; BaseOfCode `0x4001000`), and the loader writes handlers + unwind entries at load.
- Handlers disassembled from the runtime dump (2026-11-27):
  - `freeze` `0x4104B0`: `movzx eax,[r8]`; `'1'`/`'2'`/`'0'` → `dword [D2R.exe+0x2AA6204] = 1/2/0`; else return 0. Mode var = **`0x2AA6204`**.
  - `monfreeze` `0x40F5E0`: `al = (atoi(arg) != 0)` → `byte [D2R.exe+0x2AAEA9C]`. Runtime core slot `0x704C40` = `0x142AAEA9C` (confirmed).
  - `mongod` `0x40F5C0`: same shape → `byte [D2R.exe+0x2AA6201]`.
- Freeze-state consumers in sim code: `0x2AA6204` read at `0x446EBE`, `0x446FAA`; `0x2AEA9C` at `0x444B28`, `0x444E69`, `0x447434`; `0x2AA6201` at `0x44AEE7`, `0x44D001`, `0x44D00F`; debug menu/dispatch reads at `0x1D294C`, `0x2F285C`+. Sticky `freeze 0` = per-unit flags not cleared by the mode write; the `0x444xxx` readers are the per-unit enforcement sites.
- `monsterFreeze` core slot `0xC0DE5704C40` (file `0x703A40`) is filled at runtime with `0x142AAEA9C` — chain matches.

### Implications

1. PageUp replication is now one memory write pair — but behavior stays PageUp-equivalent (item ops blocked), so it serves Stage 1 automation/debug, not true pause.
2. The `.d2rsym` oracle removes the signature-hunt from the dynamic spike: dump runtime slot values to get every loader-resolved game address for 3.0.91636, then read decrypted D2R.exe code around `0x2a23448` consumers to find the tick split.
3. freeze handler bodies require unpacking `D2R_loader.dll` (runtime dump of its decrypted `.text`) or a breakpoint on the cheat dispatch `0x23b100` logging the resolved handler for `freeze`.

### Runtime image dump — consumer settlement (2026-11-27)

- Dump path: `plugin/imagedump.cpp` → installed `d2r-imagedump.dll` (ABI 4, Client). Fires on first `DataTablesLoaded`, gated on core slot `0x716990`. Writes next to the plugin DLL: `d2r-image-dump.exe` (game image), `d2rcore-runtime-dump.dll` (runtime core, filled slots), `d2r-shadow-*.dll` / `d2r-code-*.bin` (memory-walk finds).
- Runtime slot log (build guard): `gameBase=0x140000000 pause=0x142A23448(0) advance=0x142A2344C(0) dbgGate=0x142A96102(1)` — `.d2rsym` oracle confirmed live; debug input gate open, so only cheat/memory-write paths matter.
- Pause/advance site list (complete, robust sweep of 30 MB `.text`):

  | RVA | role |
  |---|---|
  | `0x873F0` | pause toggle: `old=pause; advance=0; pause=!old` (mirror of `ToggleFrameAdvance`) |
  | `0x8B5FE` | frame gate: `if (pause && !advance) blocked else call 0x667E30` |
  | `0x8C83F` | second gate in the UI/frame function; blocked branch still runs UI calls (`0x82E850`, `0x833730`, …) |
  | `0x8CBA6` | consume: `if (pause) advance = 0` — one-tick request cleared each frame |
  | `0x8E780` | step helper: `al=(advance==0); advance=al` |
  | `0x8FD80` | predicate fn: `return pause && !advance` |
  | `0x667E30` | probe called on tick path, returns `[D2R.exe+0x34045A8]` (engine blocked/pause byte) |

- **Design verdict: true pause = hold `pause=1`, pulse `advance=1` on input.** Engine clears `advance` itself while paused (`0x8CBAF`) → exactly one world tick per press, UI untouched. No hooks; write pair only, no timing race.
- Scanner bug fixed in `tools/scan_rip_refs.py`: Capstone `disasm` halts at the first undecodable byte, so the old linear sweep silently returned zero hits on the 30 MB game `.text`. Now chunked retry (resume at `last+1`, 16-byte forward probe, else skip 64 KB). Any earlier large-section "no hits" result needs re-validation.
- Shadow walk: `GetModuleHandleW("D2R_loader.dll")` fails inside the game process (module never listed). Memory walk dumps `d2r-shadow-0` at base `0xD20000000` = 11.1 MB PE with `.dime`/`.boot` sections and wiped names — not the loader, holds no state refs. `D2R_loader.dll` (8.4 MB, packed `.text` entropy 7.15) stays launcher-side; game-process handler bodies are the planted block above.

### Inventory auto-pause — plugin v0.3 (2026-11-27)

- Inventory open/close detection: UI message listener (`SharedEventService::registerUiMessageListener`). Native messages: `target=PanelManager`, `command=OpenPanel|ClosePanel`, `text=<layout name>`. Inventory layout on this build: **`PlayerInventoryExpansionLayout`**. Matcher = `text` contains `nventory`, so classic/controller variants match too.
- Engage on OpenPanel: save originals, write `pause=1` (`+0x2A23448`), `advance=0` (`+0x2A2344C`), `monfreeze=1` (`+0x2AAEA9C`), `nogethit=1` (`+0x2AAEAA6`).
- **v1.8 dropped `monfreeze`**: holding `monfreeze=1` during paused item moves reliably freezes NPCs forever (repro 2026-11-27). Auto-pause now uses `pause` + `god` only.
- Release on ClosePanel: restore saved `pause`/`monfreeze`/`nogethit`, `advance=0`.
- Pulse: worker thread scans `GetAsyncKeyState` VK `0x01`–`0xFE` every 10 ms, edge-triggered, 20 ms cooldown, writes `advance=1` only while `advance==0`. Mouse move ignored.
- Verified in game: repeated open/close cycles log `engaged (PlayerInventoryExpansionLayout) saved pause=0 monfreeze=0 nogethit=0` / `released`; item drag/drop works one click = one tick; world frozen between inputs; UI live.

## Test Log

| Date | Test | Result |
|---|---|---|
| 2026-11-26 | D2RLoader developer console `freeze` command | **No such command** |
| 2026-11-26 | `PageUp` debug pause in gameplay | World freezes. UI live: tooltips, HP/mana orbs animate. Item moves blocked. Potion effect applies, item not removed. |
| 2026-11-26 | `PageUp` frozen + inventory open/close | **Works.** Inventory can open and close while frozen. |
| 2026-11-26 | Frozen: click item | **No drag.** Input queued. |
| 2026-11-26 | Unpause after queued click | **Drag starts.** Queue flushes. |
| 2026-11-26 | Frozen: click item + click slot | Still dragging. Input queued. |
| 2026-11-26 | Unpause after queued move | **Item lands in slot.** One unpause flushes chain. |
| 2026-11-26 | Frozen: click items 1,2,3,4 | **Only item 1 queued.** Extra clicks dropped. Queue depth 1. |
| 2026-11-26 | Manual `PageUp` pulse | **Rejected.** Too unreliable. Timing critical. |
| 2026-11-26 | `cheat freeze 0` | Unfreezes all NPCs. |
| 2026-11-26 | `cheat freeze 1` | Freezes all NPCs, including friendlies. |
| 2026-11-26 | `cheat freeze 2` | Freezes hostile NPCs only. |
| 2026-11-26 | Freeze animation behavior | NPC animation loops in place. Root motion stops, clip keeps playing. |
| 2026-11-26 | `freeze 2` side effects | Projectiles/timers/potions/items continue. Only NPCs stop. |
| 2026-11-26 | `monfreeze 1` | Behaves like `freeze 1`. |
| 2026-11-26 | `monfreeze 1` + `freeze 0` | **Not cleared.** Freeze state can stick. |
| 2026-11-26 | Repeated `freeze 0` | Sometimes leaves one NPC frozen. Possible cheat bug. |
| 2026-11-26 | `Esc` while inventory open | **Inventory closes.** Esc pause not directly usable. |
| 2026-11-27 | Plugin `d2r-pause` F9 hold + F10 pulse, in game | **Works.** World frozen, UI live. 17 + 7 steps logged, every `advance after 300ms = 0` → engine consumed each pulse. No hooks, no timing race. |
| 2026-11-27 | Sticky NPC after `freeze 0` | Per-unit state, not mode var. Clears when walking far enough away (unit range-despawn → fresh sim state on return). Freeze predicates `0x446EB0`/`0x446FA0`/`0x447420` are stateless early-outs; no per-unit writes to fix. |
| 2026-11-27 | Plugin v0.3 inventory auto-pause, in game | **Works.** Open inventory → pause+monfreeze+nogethit, world frozen; click → one tick, drag/drop per click; close → all restored. Panel `PlayerInventoryExpansionLayout`. |
| 2026-11-27 | Movement cancel 1: null unit `+0xC0` path, mode→5 | **Failed.** Writes landed, player still advanced per pulse. `+0xC0` = client-side path; server rebuilds movement each tick. No crash → path null-checked. |
| 2026-11-27 | Movement cancel 2: null path before every advance pulse | **Failed.** Same motion. |
| 2026-11-27 | Movement cancel 3: velocity stat `0x69` = 0 (`0x2F7D10` + `0x4782B0`) | **Failed.** Stat changes not applied while moving; only take effect after full stop. |
| 2026-11-27 | Stuck-NPC repro attempts during v0.3 test | Not reproducible across ~6 rapid open/close cycles and repeated freeze toggles. |
| 2026-11-27 | v1.0 god mode replaces nogethit | `god 1` = bytes `0x2AA6A69`, `0x2AA6A6A`, `0x2AA6200` (via `0x419E60`, write-only). Plugin saves/restores all three. |
| 2026-11-27 | `monfreeze` + pause = stuck-NPC trigger | `monfreeze 1` → item move → `monfreeze 0` **without pause: clean**. With plugin pause held and `monfreeze=1`, any inventory item move (slot→slot, same slot, drop to ground) freezes NPCs permanently. v1.8 ships without `monfreeze`. |
| 2026-11-27 | Wake-kick attempt (v2.9) | Failed. Stuck signature seen in one session (mode 12 ×2, mode 0 + live path). Release-time scan by unit-table entries found **zero** entries in a town session → no `wake:` lines. Unit lists not reliably reachable from plugin memory scans. |
| 2026-11-27 | v3.0 ships monfreeze off | Default: pause + god + F9/screens + 3-tick bursts, **no monfreeze** → no stuck NPCs; cost = monsters advance 3 frames per input tick while paused. Root cause (monfreeze gates × sparse ticks) left to upstream. |
| 2026-11-28 | AI gate + mode reset (v5.4) | **Failed, harmful.** `0x448400(unit, mode)` returns the mode-table entry; `+0x10` is the per-unit AI runner (`0x4449E0` / `0x444D40`). Mode 1 (stand) has **no runner**, so resetting stuck units to mode 1 parked them and stopped all AI dispatch (`queued=0` on later closes). |
| 2026-11-28 | AI gate + runner re-arm (v5.5) | Re-arm calls the mode entry's own runner `(context, unit)` for each recorded unit, without touching mode. Runners: `0x4449E0` (modes 3–9, 14, and AI classes 0/1/4), `0x444D40` (AI classes 2/3). Bounded 16 units per tick, drained on the game thread from the `0x448400` and `0x4A2A00` hooks; unit currently executing is skipped. |
| 2026-11-28 | AI think postpone (v5.6) | **Works.** Type-2 AI think is re-queued for the next frame via `0x48B890` + `0x48B720` instead of dropped, so the AI event chain survives the hold. Enemies stop on panel open and resume on close, no stuck NPCs. |
| 2026-11-28 | monfreeze retest (v5.10-mf) | Failed. `monfreeze=1` held while a panel is open (no world pause) reproduces the stuck-NPC bug. Reverted. |
| 2026-11-28 | Rename | Mod renamed PoliteMonsters (plugin id `politemonsters`, output `d2r-politemonsters.dll`). Player walk/run request handlers `0x4F3C70` / `0x4F3B80` gated while a panel is open. |

## Feasibility

- Pulse via `PageUp`: **rejected**. Manual timing unreliable, queue depth 1.
- NPC freeze mode 2: **guard/debug only**. Animation loop, sticky unfreeze, not true pause.
- `nogethit`: **guard only**. Not pause. Enemies still surround player.
- Split-frame world-update hook: **primary**, medium feasibility, needs dynamic runtime trace.
- Zero-delta tick: **fallback**, medium-low, unproven.
- Selective world pause: **fallback**, low-medium, expensive.
- Native `PageUp` replicate: **unusable** due item desync.

## Effort Estimate

| Phase | Time |
|---|---|
| Dynamic split-frame trace | 1–3 days |
| World-update inline hook prototype | 3–7 days |
| Selective world pause | 1–3 weeks |
| Guard toggles (`nogethit`/freeze) | 1–2 days |
| Inventory atomic mirror | 1 day |
| Test matrix + edge cases | 3–5 days |
| **MVP (guard only)** | **~1 week** |
| **True pause (split-frame hook)** | **2–5 weeks** |

Maintenance: per D2R patch, expect signature/RVA revalidation. Small but real.

## Risks

- Installed build `3.0.91636` differs from public `3.3.93847` research.
- `PageUp` pause desyncs item state. Do not ship.
- Manual `PageUp` pulse unreliable. Rejected.
- Zero-delta may break animations, physics, audio, or timers.
- Selective pause may miss a damage source.
- Safe-inventory is not true pause. Timers continue.
- Online play must stay unsupported.
- Other plugins may assume game time advances.
- D2RLoader internals packed; no stable public pause API.
- Hardcoded RVAs break on patch.

## In-Process Image Dump — 2026-11-27

Decrypted-image dump path chosen over debugger (no anti-debug exposure) and over unpacking `D2R_loader.dll`.

### Plugin `d2r-imagedump` v0.1.0

- Source: `plugin/imagedump.cpp`, target `d2r-imagedump` in `plugin/CMakeLists.txt`. ABI 4, role Client, no hooks.
- Trigger: first `LifecycleService::DataTablesLoaded` event. Gate: `*(uintptr_t*)(D2RCore+0x716990)` (game-base slot filled by `PrepareGame`) must equal `GetModuleHandleW(L"D2R.exe")`. Retry on next table load if not.
- Action: writes `SizeOfImage` bytes from game base to `d2r-image-dump.exe` next to the plugin DLL (`<game>/d2rloader/plugins/`).
- Logs resolved slots + current values (expected-byte baseline for the hook guard):
  - `D2RCore+0x7046F8` -> game `+0x2a23448` (pause flag)
  - `D2RCore+0x704708` -> game `+0x2a2344c` (frame-advance var, cleared on toggle)
  - `D2RCore+0x7050C8` -> game `+0x2a96102` (debug-input gate)
- Built: `plugin/build/bin/d2r-imagedump.dll`, installed to game plugins dir alongside `d2r-freeze-test.dll`.

### Scanner `tools/scan_rip_refs.py`

- Pure capstone + stdlib. Parses PE headers, scans `.pdata` function ranges for RIP-relative operands whose target RVA matches argv list; falls back to linear sweep per exec section when `.pdata` coverage < 99% (D2RCore `.text` 94.7%, `.d2rlapi` ~95%).
- Self-test on `D2RCore.dll` reproduces every verified anchor exactly: `ToggleFrameAdvance` reads (0x814ae0 -> 0x716a38, 0x814aeb -> 0x7050c8, 0x814afa -> 0x7046f8), write pair at 0x814b09/0x814b10/0x814b1d, `ResetAllCheatState` slot reads at 0x1f3383/0x1f3390, debug-disable `xchg` at 0x1f2fba.
- New anchor: function at RVA 0x375170 reads `0x7046f8` then `0x704708` together — loader-side pause-state reader or sync routine, not part of the game image.

### Next

1. User launches D2RLoader -> game reaches main menu (table load fires) -> dump at `D:\Spiele\Diablo II - Resurrected\d2rloader\plugins\d2r-image-dump.exe`.
2. Scan dump: `C:\Python312\python.exe tools\scan_rip_refs.py <dump> 2a23448 2a2344c`.
3. Open only hit functions in Ghidra (`E:\Portable\ghidra_12.1.4`, headless) and read the consumers. Judge whether the `+0x2a2344c` var is an advance-N-ticks counter (pulse option) or request flag.

## Open Questions

- Where is the 25Hz authoritative update in runtime-decrypted `D2R.exe` 3.0.91636?
- Does that update split packet/item-command processing from world update?
- Does skipping only the world-update call keep item moves and potion removal working?
- Do frame counter, timer queue, or autosave sit inside the skipped call?
- Does `runOnGameThread` self-requeue work, and at what rate relative to the native tick?
- Does `PanelManager` emit inventory open/close for controller `UISwitcher` pages?
- Does item move complete in one tick, or several?
- Does drag need continuous ticks?
- Does pause need to stop both client and local server simulation?
- Does `nogethit` toggle cleanly as a residual damage guard?

## Sources

- `https://d2rloader.net/docs.html`
- `https://d2rloader.net/changelog.html`
- `https://github.com/D2RLoader/PluginSDK`
- Local SDK clone: `C:\Users\Unreal\AppData\Local\Temp\opencode\sdk`
- RuffnecKk suite clone: `C:\Users\Unreal\AppData\Local\Temp\opencode\suite`
- RemoteStash: `suite\plugins\remote-stash\src\runtime.cpp`
- D2R VR project: `C:\Users\Unreal\AppData\Local\Temp\opencode\vr`
- Installed binaries: `D2R.exe`, `D2RCore.dll`, `D2R_loader.dll`, `D2RLoader.exe`
- Loader config: `d2rloader\config\d2rloader.toml`
