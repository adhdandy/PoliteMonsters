#include <D2RLPlugin/api.h>

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cwchar>

static constexpr D2RL::PluginInfo PausePluginInfo {
	.infoSize    = D2RL::PluginInfoSize,
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = "d2r-pause",
	.name        = "D2R True Pause",
	.version     = "3.0.0",
	.author      = "D2RPause",
	.description = "Pauses the world for game screens or F9; inputs advance three frames; god mode while paused. No monfreeze (avoids stuck NPC bug).",
	.flags       = D2RL::PluginFlags::Client,
};

static const D2RL::PluginContext* g_context = nullptr;
static HMODULE g_core = nullptr;
static HMODULE g_self = nullptr;

struct PadSnapshot {
	unsigned short buttons = 0;
	unsigned char  leftTrigger = 0;
	unsigned char  rightTrigger = 0;
	short leftX = 0;
	short leftY = 0;
	short rightX = 0;
	short rightY = 0;
};

struct PadState {
	unsigned int packet = 0;
	PadSnapshot  pad;
};

using XInputGetStateFn = unsigned long(__stdcall*)(unsigned long, PadState*);
static XInputGetStateFn g_xinput = nullptr;
static PadSnapshot g_prevPads[4] {};

static volatile bool g_engaged = false;
static volatile int g_pendingPulses = 0;
static char g_openPanelNames[16][64] {};
static int g_openPanelCount = 0;
using IsInGameFn = bool(__cdecl*)();
static IsInGameFn g_isInGame = nullptr;

static bool SetAddPanel(const char* name) noexcept {
	for (int i = 0; i < g_openPanelCount; ++i) {
		if (std::strncmp(g_openPanelNames[i], name, 63) == 0) {
			return false;
		}
	}
	if (g_openPanelCount < 16) {
		std::snprintf(g_openPanelNames[g_openPanelCount], 64, "%s", name);
		++g_openPanelCount;
	}
	return true;
}

static void SetRemovePanel(const char* name) noexcept {
	for (int i = 0; i < g_openPanelCount; ++i) {
		if (std::strncmp(g_openPanelNames[i], name, 63) == 0) {
			std::snprintf(g_openPanelNames[i], 64, "%s", g_openPanelNames[g_openPanelCount - 1]);
			--g_openPanelCount;
			return;
		}
	}
}
static int* g_pause = nullptr;
static int* g_advance = nullptr;
static unsigned char* g_monfreeze = nullptr;
static unsigned char* g_godA = nullptr;
static unsigned char* g_godB = nullptr;
static unsigned char* g_godC = nullptr;
static int g_savedPause = 0;
static unsigned char g_savedMonfreeze = 0;
static unsigned char g_savedGodA = 0;
static unsigned char g_savedGodB = 0;
static unsigned char g_savedGodC = 0;

static bool ResolveGame(uintptr_t& base) noexcept {
	const HMODULE game = GetModuleHandleW(L"D2R.exe");
	if (game == nullptr) {
		return false;
	}
	const uintptr_t resolved = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(g_core) + 0x716990);
	if (resolved == 0 || resolved != reinterpret_cast<uintptr_t>(game)) {
		return false;
	}
	base = resolved;
	return true;
}

static uintptr_t ResolvePlayerUnit() noexcept {
	uintptr_t base = 0;
	if (!ResolveGame(base)) {
		return 0;
	}
	using GetPlayerIdFn = int(__cdecl*)();
	using GetPlayerUnitFn = void*(__cdecl*)(int);
	auto getId = reinterpret_cast<GetPlayerIdFn>(base + 0x8B2D0);
	auto getUnit = reinterpret_cast<GetPlayerUnitFn>(base + 0x9A480);
	void* unit = getUnit(getId());
	if (unit == nullptr) {
		return 0;
	}
	return reinterpret_cast<uintptr_t>(unit);
}

static bool Readable(const void* pointer, size_t size) noexcept {
	MEMORY_BASIC_INFORMATION mbi {};
	if (VirtualQuery(pointer, &mbi, sizeof(mbi)) == 0) {
		return false;
	}
	if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
		return false;
	}
	const uintptr_t start = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
	return reinterpret_cast<uintptr_t>(pointer) + size <= start + mbi.RegionSize;
}

static void DumpUnitEntries() noexcept;

static void FindOwners(uintptr_t base, uintptr_t target, const char* label) noexcept;

static void DumpUnits(const char* reason) noexcept {
	uintptr_t base = 0;
	if (!ResolveGame(base)) {
		return;
	}
	const uintptr_t player = ResolvePlayerUnit();
	if (player == 0) {
		g_context->LogError("units: player unit unavailable.");
		return;
	}
	uintptr_t hits[16] {};
	int hitCount = 0;
	uintptr_t address = base + 0x228F000;
	const uintptr_t hi = base + 0x3C00000;
	while (address < hi) {
		MEMORY_BASIC_INFORMATION mbi {};
		if (VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi)) == 0) {
			break;
		}
		const uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
		const uintptr_t regionEnd = regionBase + mbi.RegionSize;
		if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0) {
			for (uintptr_t slot = address; slot + 8 <= regionEnd; slot += 8) {
				if (*reinterpret_cast<const uintptr_t*>(slot) != player) {
					continue;
				}
				if (hitCount < 16) {
					hits[hitCount] = slot;
				}
				++hitCount;
			}
		}
		address = regionEnd;
	}
	char list[400] {};
	size_t listLen = 0;
	for (int i = 0; i < hitCount && i < 12; ++i) {
		listLen += static_cast<size_t>(std::snprintf(list + listLen, sizeof(list) - listLen, " %#llx",
			static_cast<unsigned long long>(hits[i] - base)));
	}
	char message[640] {};
	std::snprintf(message, sizeof(message), "units: probe (%s) player=%#llx hits=%d:%s",
		reason, static_cast<unsigned long long>(player), hitCount, list);
	g_context->LogInfo(message);
	int logged = 0;
	for (int i = 0; i < hitCount && i < 16 && logged < 32; ++i) {
		const uintptr_t address2 = hits[i];
		const uintptr_t entry = address2 - 8;
		if (!Readable(reinterpret_cast<const void*>(entry), 16)) {
			continue;
		}
		const int id = *reinterpret_cast<const int*>(entry);
		const int type = *reinterpret_cast<const int*>(entry + 4);
		if (type != 0 || id < 0) {
			continue;
		}
		char line[200] {};
		std::snprintf(line, sizeof(line), "units: table at %#llx id=%d",
			static_cast<unsigned long long>(entry - base), id);
		g_context->LogInfo(line);
		int walked = 0;
		for (uintptr_t slot = address2; walked < 60; slot += 16, ++walked) {
			if (!Readable(reinterpret_cast<const void*>(slot), 8)) {
				break;
			}
			const uintptr_t unit = *reinterpret_cast<const uintptr_t*>(slot);
			if (unit == 0 || !Readable(reinterpret_cast<const void*>(unit), 0x100)) {
				continue;
			}
			const int unitType = *reinterpret_cast<const int*>(unit);
			const int unitId = *reinterpret_cast<const int*>(unit + 0x08);
			const int unitMode = *reinterpret_cast<const int*>(unit + 0x0C);
			const uintptr_t anim = *reinterpret_cast<const uintptr_t*>(unit + 0x70);
			if (unitType < 0 || unitType > 6 || unitMode < 0 || unitMode > 40) {
				continue;
			}
			std::snprintf(line, sizeof(line), "units: type=%d id=%d mode=%d anim=%#llx",
				unitType, unitId, unitMode, static_cast<unsigned long long>(anim));
			g_context->LogInfo(line);
			++logged;
			if (logged >= 32) {
				break;
			}
		}
	}
	FindOwners(base, base + 0x2A23910, "players-c");
	FindOwners(base, base + 0x2A47608, "players-s");
	DumpUnitEntries();
}

static void FindOwners(uintptr_t base, uintptr_t target, const char* label) noexcept {
	uintptr_t refs[8] {};
	int refCount = 0;
	uintptr_t address = base + 0x228F000;
	const uintptr_t hi = base + 0x3C00000;
	while (address < hi) {
		MEMORY_BASIC_INFORMATION mbi {};
		if (VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi)) == 0) {
			break;
		}
		const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
		if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0) {
			for (uintptr_t slot = address; slot + 8 <= regionEnd; slot += 8) {
				if (*reinterpret_cast<const uintptr_t*>(slot) != target) {
					continue;
				}
				if (refCount < 8) {
					refs[refCount] = slot;
				}
				++refCount;
			}
		}
		address = regionEnd;
	}
	char line[256] {};
	std::snprintf(line, sizeof(line), "units: owners %s refs=%d", label, refCount);
	g_context->LogInfo(line);
	for (int i = 0; i < refCount && i < 8; ++i) {
		std::snprintf(line, sizeof(line), "units: owner %s slot=%#llx", label,
			static_cast<unsigned long long>(refs[i] - base));
		g_context->LogInfo(line);
		char* const write = line;
		for (int q = -6; q <= 10; ++q) {
			const uintptr_t slot = refs[i] + static_cast<uintptr_t>(static_cast<intptr_t>(q) * 8);
			if (!Readable(reinterpret_cast<const void*>(slot), 8)) {
				continue;
			}
			const uintptr_t value = *reinterpret_cast<const uintptr_t*>(slot);
			std::snprintf(write, sizeof(line), "units:   %+#x = %#llx",
				q * 8, static_cast<unsigned long long>(value));
			g_context->LogInfo(write);
		}
	}
}

static void DumpUnitEntries() noexcept {
	uintptr_t base = 0;
	if (!ResolveGame(base)) {
		return;
	}
	uintptr_t address = base + 0x228F000;
	const uintptr_t hi = base + 0x3C00000;
	int logged = 0;
	uintptr_t seen[24] {};
	int seenCount = 0;
	while (address < hi && logged < 24) {
		MEMORY_BASIC_INFORMATION mbi {};
		if (VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi)) == 0) {
			break;
		}
		const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
		if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0) {
			for (uintptr_t slot = address; slot + 8 <= regionEnd && logged < 24; slot += 8) {
				const uintptr_t unit = *reinterpret_cast<const uintptr_t*>(slot);
				if (unit < base + 0x1000 || unit >= base + 0x6000000) {
					continue;
				}
				bool duplicate = false;
				for (int i = 0; i < seenCount; ++i) {
					if (seen[i] == unit) {
						duplicate = true;
						break;
					}
				}
				if (duplicate || !Readable(reinterpret_cast<const void*>(unit), 0x100)) {
					continue;
				}
				if (*reinterpret_cast<const int*>(unit) != 1) {
					continue;
				}
				const int id = *reinterpret_cast<const int*>(unit + 0x08);
				if (id < 0x1000000 || id > 0xFFFFFFF) {
					continue;
				}
				const int mode = *reinterpret_cast<const int*>(unit + 0x0C);
				if (mode < 0 || mode > 40) {
					continue;
				}
				if (seenCount < 24) {
					seen[seenCount] = unit;
					++seenCount;
				}
				const uintptr_t anim = *reinterpret_cast<const uintptr_t*>(unit + 0x70);
				const uintptr_t path = *reinterpret_cast<const uintptr_t*>(unit + 0xC0);
				char line[200] {};
				std::snprintf(line, sizeof(line), "unit3: ptr=%#llx off=%#llx id=%d mode=%d anim=%#llx path=%#llx",
					static_cast<unsigned long long>(unit), static_cast<unsigned long long>(slot - base),
					id, mode, static_cast<unsigned long long>(anim), static_cast<unsigned long long>(path));
				g_context->LogInfo(line);
				++logged;
				size_t size = 0x200;
				if (!Readable(reinterpret_cast<const void*>(unit), size)) {
					size = 0x100;
				}
				if (!Readable(reinterpret_cast<const void*>(unit), size)) {
					size = 0x80;
				}
				if (Readable(reinterpret_cast<const void*>(unit), size)) {
					wchar_t dir[MAX_PATH] {};
					const DWORD length = GetModuleFileNameW(g_self, dir, MAX_PATH);
					wchar_t* const slash = length != 0 && length < MAX_PATH ? wcsrchr(dir, L'\\') : nullptr;
					if (slash != nullptr) {
						*slash = L'\0';
						wchar_t file[MAX_PATH] {};
						std::swprintf(file, MAX_PATH, L"%s\\unit-%d-%u.bin", dir, id, GetTickCount());
						const HANDLE handle = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
						if (handle != INVALID_HANDLE_VALUE) {
							DWORD written = 0;
							WriteFile(handle, reinterpret_cast<const void*>(unit), static_cast<DWORD>(size), &written, nullptr);
							CloseHandle(handle);
						}
					}
				}
			}
		}
		address = regionEnd;
	}
}

static void WakeStuckUnits() noexcept {
	uintptr_t base = 0;
	if (!ResolveGame(base)) {
		return;
	}
	uintptr_t address = base + 0x228F000;
	const uintptr_t hi = base + 0x3C00000;
	int woken = 0;
	while (address < hi) {
		MEMORY_BASIC_INFORMATION mbi {};
		if (VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi)) == 0) {
			break;
		}
		const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
		if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0) {
			for (uintptr_t entry = address; entry + 16 <= regionEnd; entry += 16) {
				const int id = *reinterpret_cast<const int*>(entry);
				const int type = *reinterpret_cast<const int*>(entry + 4);
				if (type != 1 || id < 0x1000000 || id > 0xFFFFFFF) {
					continue;
				}
				const uintptr_t unit = *reinterpret_cast<const uintptr_t*>(entry + 8);
				if (unit == 0 || !Readable(reinterpret_cast<const void*>(unit), 0x100)) {
					continue;
				}
				if (*reinterpret_cast<const int*>(unit) != 1) {
					continue;
				}
				const int mode = *reinterpret_cast<const int*>(unit + 0x0C);
				auto* const path = reinterpret_cast<uintptr_t*>(unit + 0xC0);
				const bool stuck = mode == 12 || (mode == 0 && *path != 0);
				if (!stuck) {
					continue;
				}
				const uintptr_t oldPath = *path;
				*reinterpret_cast<int*>(unit + 0x0C) = 1;
				*path = 0;
				++woken;
				char line[160] {};
				std::snprintf(line, sizeof(line), "wake: id=%d mode %d -> 1, path %#llx -> 0",
					id, mode, static_cast<unsigned long long>(oldPath));
				g_context->LogInfo(line);
			}
		}
		address = regionEnd;
	}
	if (woken > 0) {
		char line[96] {};
		std::snprintf(line, sizeof(line), "wake: %d units reset", woken);
		g_context->LogInfo(line);
	}
}

static void Engage(const char* reason) noexcept {
	if (g_engaged) {
		return;
	}
	uintptr_t base = 0;
	if (!ResolveGame(base)) {
		g_context->LogError("pause: engage skipped, game base unavailable.");
		return;
	}
	g_pause      = reinterpret_cast<int*>(base + 0x2A23448);
	g_advance    = reinterpret_cast<int*>(base + 0x2A2344C);
	g_monfreeze  = reinterpret_cast<unsigned char*>(base + 0x2AAEA9C);
	g_godA       = reinterpret_cast<unsigned char*>(base + 0x2AA6A69);
	g_godB       = reinterpret_cast<unsigned char*>(base + 0x2AA6A6A);
	g_godC       = reinterpret_cast<unsigned char*>(base + 0x2AA6200);
	const int current = *g_pause;
	if (current != 0 && current != 1) {
		g_context->LogError("pause: engage skipped, unexpected pause value.");
		return;
	}
	g_savedPause     = current;
	g_savedMonfreeze = *g_monfreeze;
	g_savedGodA      = *g_godA;
	g_savedGodB      = *g_godB;
	g_savedGodC      = *g_godC;
	*g_pause = 1;
	*g_advance = 1;
	g_pendingPulses = 1;
	*g_godA = 1;
	*g_godB = 1;
	*g_godC = 1;
	g_engaged = true;
	char message[160] {};
	std::snprintf(message, sizeof(message), "pause: engaged (%s) saved pause=%d monfreeze=%u god=%u/%u/%u",
		reason, g_savedPause, g_savedMonfreeze, g_savedGodA, g_savedGodB, g_savedGodC);
	g_context->LogInfo(message);
}

static void Disengage(const char* reason) noexcept {
	if (!g_engaged) {
		return;
	}
	if (g_pause != nullptr) {
		*g_pause = g_savedPause;
		*g_advance = 0;
	}
	if (g_monfreeze != nullptr) {
		*g_monfreeze = g_savedMonfreeze;
	}
	if (g_godA != nullptr) {
		*g_godA = g_savedGodA;
		*g_godB = g_savedGodB;
		*g_godC = g_savedGodC;
	}
	g_engaged = false;
	char message[160] {};
	std::snprintf(message, sizeof(message), "pause: released (%s)", reason);
	g_context->LogInfo(message);
}

static bool MatchesPausePanel(const char* name) noexcept {
	static const char* const keys[] = {
		"nventory", "haracter", "kill", "uest", "aypoint", "ube", "tash", "ireling", "arty", "ptions",
	};
	for (const char* key : keys) {
		if (std::strstr(name, key) != nullptr) {
			return true;
		}
	}
	return false;
}

static auto OnUiMessage(const D2RL::PluginContext* context, const D2RL::SharedEvents::UiMessageEvent* event, void*) noexcept -> D2RL::SharedEvents::UiMessageAction {
	if (context == nullptr || event == nullptr || event->command == nullptr || event->text == nullptr) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	const bool isOpen = std::strcmp(event->command, "OpenPanel") == 0;
	const bool isClose = std::strcmp(event->command, "ClosePanel") == 0;
	if (!isOpen && !isClose) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	char message[192] {};
	std::snprintf(message, sizeof(message), "panel: %s %s", isOpen ? "open" : "close", event->text);
	context->LogInfo(message);
	if (!MatchesPausePanel(event->text)) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	if (g_isInGame == nullptr || !g_isInGame()) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	if (isOpen) {
		if (SetAddPanel(event->text) && g_openPanelCount == 1) {
			Engage(event->text);
		}
	} else {
		SetRemovePanel(event->text);
		if (g_openPanelCount == 0) {
			Disengage(event->text);
		}
	}
	return D2RL::SharedEvents::UiMessageAction::Continue;
}

static bool PadEdge(int slot) noexcept {
	if (g_xinput == nullptr) {
		return false;
	}
	PadState state {};
	if (g_xinput(static_cast<unsigned long>(slot), &state) != 0) {
		g_prevPads[slot] = PadSnapshot {};
		return false;
	}
	const PadSnapshot current = state.pad;
	const PadSnapshot previous = g_prevPads[slot];
	g_prevPads[slot] = current;
	bool edge = (current.buttons & ~previous.buttons) != 0;
	if ((previous.buttons & ~current.buttons) != 0) {
		edge = true;
	}
	if (previous.leftTrigger <= 30 && current.leftTrigger > 30) {
		edge = true;
	}
	if (previous.rightTrigger <= 30 && current.rightTrigger > 30) {
		edge = true;
	}
	const auto zone = [](short value) {
		return value > 0x4000 ? 1 : (value < -0x4000 ? -1 : 0);
	};
	if (zone(current.leftX) != zone(previous.leftX) && zone(current.leftX) != 0) {
		edge = true;
	}
	if (zone(current.leftY) != zone(previous.leftY) && zone(current.leftY) != 0) {
		edge = true;
	}
	if (zone(current.rightX) != zone(previous.rightX) && zone(current.rightX) != 0) {
		edge = true;
	}
	if (zone(current.rightY) != zone(previous.rightY) && zone(current.rightY) != 0) {
		edge = true;
	}
	return edge;
}

static DWORD WINAPI WatchLoop(void*) noexcept {
	bool previous[256] {};
	DWORD lastPulse = 0;
	DWORD lastPadLog = 0;
	while (true) {
		Sleep(10);
		const bool f9Down = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
		if (f9Down && !previous[VK_F9]) {
			if (g_engaged) {
				g_openPanelCount = 0;
				Disengage("F9");
			} else if (g_isInGame == nullptr || g_isInGame()) {
				Engage("F9");
			}
		}
		previous[VK_F9] = f9Down;
		const bool f10Down = (GetAsyncKeyState(VK_F10) & 0x8000) != 0;
		if (f10Down && !previous[VK_F10]) {
			DumpUnits("F10");
		}
		previous[VK_F10] = f10Down;
		if (!g_engaged) {
			for (int vk = 0x01; vk <= 0xFE; ++vk) {
				previous[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;
			}
			for (int slot = 0; slot < 4; ++slot) {
				PadEdge(slot);
			}
			continue;
		}
		const DWORD nowLog = GetTickCount();
		if (g_engaged && g_isInGame != nullptr && !g_isInGame()) {
			g_openPanelCount = 0;
			Disengage("left game");
			continue;
		}
		if (g_xinput != nullptr && nowLog - lastPadLog >= 1000) {
			lastPadLog = nowLog;
			for (int slot = 0; slot < 4; ++slot) {
				PadState state {};
				const unsigned long result = g_xinput(static_cast<unsigned long>(slot), &state);
				if (result == 0) {
					char message[96] {};
					std::snprintf(message, sizeof(message), "pad: slot %d buttons=%#x lt=%u rt=%u",
						slot, state.pad.buttons, state.pad.leftTrigger, state.pad.rightTrigger);
					g_context->LogInfo(message);
				}
			}
		}
		bool pressed = false;
		for (int vk = 0x01; vk <= 0xFE; ++vk) {
			const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
			if (vk != VK_F9 && vk != VK_F10 && down && !previous[vk]) {
				pressed = true;
			}
			previous[vk] = down;
		}
		for (int slot = 0; slot < 4; ++slot) {
			if (PadEdge(slot)) {
				pressed = true;
			}
		}
		const DWORD now = GetTickCount();
		if (pressed && now - lastPulse >= 20 && *g_advance == 0) {
			*g_advance = 1;
			if (g_pendingPulses < 4) {
				g_pendingPulses += 2;
			}
			lastPulse = now;
		} else if (g_pendingPulses > 0 && now - lastPulse >= 20 && *g_advance == 0) {
			*g_advance = 1;
			--g_pendingPulses;
			lastPulse = now;
		}
	}
}

D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* {
	return &PausePluginInfo;
}

D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept -> bool {
	if (context == nullptr) {
		return false;
	}
	g_context = context;
	g_core = GetModuleHandleW(L"D2RCore.dll");
	if (g_core == nullptr) {
		context->LogError("pause: D2RCore.dll not loaded.");
		return false;
	}
	g_isInGame = reinterpret_cast<IsInGameFn>(GetProcAddress(g_core, "IsInGame"));
	GetModuleHandleExW(
		GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&PausePluginInfo),
		&g_self);

	const wchar_t* const xinputNames[] = { L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll" };
	for (const wchar_t* name : xinputNames) {
		const HMODULE xinput = LoadLibraryW(name);
		if (xinput != nullptr) {
			g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(xinput, "XInputGetState"));
			if (g_xinput != nullptr) {
				break;
			}
		}
	}
	if (g_xinput == nullptr) {
		context->LogError("pause: XInput unavailable, controller pulses disabled.");
	}

	const HANDLE thread = CreateThread(nullptr, 0, WatchLoop, nullptr, 0, nullptr);
	if (thread == nullptr) {
		context->LogError("pause: watcher thread failed.");
		return false;
	}
	CloseHandle(thread);

	const D2RL::SharedEventService* events = nullptr;
	if (context->QueryService(&events) == D2RL::ServiceQueryResult::Success
		&& D2RL::HasSharedEventServiceField(events, D2RL::SharedEventServiceRequiredSize)) {
		const D2RL::SharedEvents::UiMessageListener listener {
			.structSize = D2RL::SharedEvents::UiMessageListenerSize,
			.flags      = 0,
			.priority   = 100,
			.reserved   = 0,
			.callback   = OnUiMessage,
			.userData   = nullptr,
		};
		D2RL::SharedEvents::ListenerHandle handle = D2RL::SharedEvents::InvalidHandle;
		if (events->registerUiMessageListener(context, &listener, &handle) != D2RL::SharedEvents::Result::Success) {
			context->LogError("pause: UI message listener registration failed.");
			return false;
		}
	} else {
		context->LogError("pause: SharedEventService unavailable.");
		return false;
	}

	context->LogInfo("pause: loaded. Inventory pause auto mode.");
	return true;
}
