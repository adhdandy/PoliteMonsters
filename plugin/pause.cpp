#include <D2RLPlugin/api.h>

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <atomic>

static constexpr D2RL::PluginInfo PausePluginInfo {
	.infoSize    = D2RL::PluginInfoSize,
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = "politemonsters",
	.name        = "PoliteMonsters",
	.version     = "1.0.0",
	.author      = "D2RPause",
	.description = "Stops monster AI and player movement while game screens are open or F9.",
	.flags       = D2RL::PluginFlags::Client | D2RL::PluginFlags::NativeHooks,
};

static const D2RL::PluginContext* g_context = nullptr;
static HMODULE g_core = nullptr;

static volatile bool g_engaged = false;
static std::atomic_bool g_aiHold = false;
static char g_openPanelNames[16][64] {};
static int g_openPanelCount = 0;
using IsInGameFn = bool(__cdecl*)();
static IsInGameFn g_isInGame = nullptr;

// D2R 3.0.91636 monster AI dispatcher (event type 2 handler).
static constexpr uint64_t kRvaAiDispatch = 0x4A2A00;
static constexpr unsigned char kPrefixAiDispatch[16] = {
	0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48,
};
static constexpr uint32_t kExpectedAiDispatch = 74;

// Event helpers: find/remove events of a type, then add one for a later frame.
static constexpr uint64_t kRvaEventFind = 0x48B890;
static constexpr unsigned char kPrefixEventFind[12] = {
	0x40, 0x53, 0x56, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC,
};
static constexpr uint64_t kRvaEventAdd = 0x48B720;
static constexpr unsigned char kPrefixEventAdd[11] = {
	0x48, 0x83, 0xEC, 0x48, 0x8B, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00,
};

static constexpr int kEventAiThink = 2;
static constexpr uint64_t kUnitMode = 0xC;
static constexpr uint64_t kUnitId = 0x8;

// Player walk/run request handlers. Packet table 0x1D2A790, 8-byte entries:
// 0x01 / 0x03 call 0x4F3C70, 0x02 / 0x04 call 0x4F3B80.
static constexpr uint64_t kRvaMoveWalk = 0x4F3C70;
static constexpr unsigned char kPrefixMoveWalk[16] = {
	0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x41, 0x54, 0x41, 0x57, 0x48,
};
static constexpr uint64_t kRvaMoveTo = 0x4F3B80;
static constexpr unsigned char kPrefixMoveTo[16] = {
	0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48,
};
static constexpr uint32_t kExpectedMove = 19;

using AiDispatchFn = void(__fastcall*)(void* game, void* unit, uint64_t a3, uint64_t a4, uint64_t a5) noexcept;
using EventFindFn = void(__fastcall*)(void* game, void* unit, int type, int param) noexcept;
using EventAddFn = void(__fastcall*)(void* game, void* unit, int type, int frame, uint32_t p1, uint32_t p2, uint32_t p3) noexcept;
using MoveRequestFn = int(__fastcall*)(void* game, void* player, int kind, const void* packet, uint32_t size) noexcept;
static AiDispatchFn g_origAiDispatch = nullptr;
static EventFindFn g_eventFind = nullptr;
static EventAddFn g_eventAdd = nullptr;
static MoveRequestFn g_origMoveWalk = nullptr;
static MoveRequestFn g_origMoveTo = nullptr;
static void* g_game = nullptr;
static int g_postponed = 0;
static bool g_resumed = true;

static void __fastcall HkAiDispatch(void* game, void* unit, uint64_t a3, uint64_t a4, uint64_t a5) noexcept {
	g_game = game;
	if (g_aiHold.load(std::memory_order_acquire)) {
		if (g_eventFind != nullptr && g_eventAdd != nullptr && unit != nullptr) {
			g_eventFind(game, unit, kEventAiThink, 0);
			g_eventAdd(game, unit, kEventAiThink, 0, 0, 0, 0);
			++g_postponed;
			if (g_postponed == 1) {
				auto* const bytes = static_cast<unsigned char*>(unit);
				char message[160] {};
				std::snprintf(message, sizeof(message), "ai: think postponed id=%d mode=%d.",
					*reinterpret_cast<const int*>(bytes + kUnitId),
					*reinterpret_cast<const int*>(bytes + kUnitMode));
				g_context->LogInfo(message);
			}
		}
		return;
	}
	if (g_origAiDispatch == nullptr) {
		return;
	}
	if (!g_resumed) {
		g_resumed = true;
		g_context->LogInfo("ai: dispatcher resumed after release.");
	}
	g_origAiDispatch(game, unit, a3, a4, a5);
}

static int __fastcall HkMoveWalk(void* game, void* player, int kind, const void* packet, uint32_t size) noexcept {
	if (g_aiHold.load(std::memory_order_acquire) || g_origMoveWalk == nullptr) {
		return 0;
	}
	return g_origMoveWalk(game, player, kind, packet, size);
}

static int __fastcall HkMoveTo(void* game, void* player, int kind, const void* packet, uint32_t size) noexcept {
	if (g_aiHold.load(std::memory_order_acquire) || g_origMoveTo == nullptr) {
		return 0;
	}
	return g_origMoveTo(game, player, kind, packet, size);
}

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

static bool InstallOne(uint64_t rva, const unsigned char* prefix, size_t prefixLen, uint32_t expectedSize, void* detour, void** original, const char* what) noexcept {
	const unsigned char* const entry = reinterpret_cast<const unsigned char*>(g_context->exeBase + rva);
	if (std::memcmp(entry, prefix, prefixLen) != 0) {
		char message[160] {};
		std::snprintf(message, sizeof(message), "ai: %s not hooked, unexpected bytes at 0x%llX (game build changed?).",
			what, static_cast<unsigned long long>(rva));
		g_context->LogError(message);
		return false;
	}
	unsigned char expected[96] {};
	std::memcpy(expected, entry, expectedSize);
	if (!g_context->InstallInlineHook(rva, expected, expectedSize, detour, original)) {
		char message[160] {};
		std::snprintf(message, sizeof(message), "ai: loader refused the hook on %s (0x%llX).", what,
			static_cast<unsigned long long>(rva));
		g_context->LogError(message);
		return false;
	}
	char message[160] {};
	std::snprintf(message, sizeof(message), "ai: %s hooked at 0x%llX.", what, static_cast<unsigned long long>(rva));
	g_context->LogInfo(message);
	return true;
}

static bool InstallHooks() noexcept {
	if (g_context->exeBase == 0) {
		g_context->LogError("ai: exeBase unavailable.");
		return false;
	}
	if (std::memcmp(reinterpret_cast<const void*>(g_context->exeBase + kRvaEventFind), kPrefixEventFind, sizeof(kPrefixEventFind)) != 0
		|| std::memcmp(reinterpret_cast<const void*>(g_context->exeBase + kRvaEventAdd), kPrefixEventAdd, sizeof(kPrefixEventAdd)) != 0) {
		g_context->LogError("ai: event helpers not recognised, AI postpone disabled.");
		return false;
	}
	g_eventFind = reinterpret_cast<EventFindFn>(g_context->exeBase + kRvaEventFind);
	g_eventAdd = reinterpret_cast<EventAddFn>(g_context->exeBase + kRvaEventAdd);
	if (g_origAiDispatch == nullptr && !InstallOne(kRvaAiDispatch, kPrefixAiDispatch, sizeof(kPrefixAiDispatch), kExpectedAiDispatch, &HkAiDispatch,
			reinterpret_cast<void**>(&g_origAiDispatch), "AI dispatcher")) {
		return false;
	}
	if (g_origMoveWalk == nullptr && !InstallOne(kRvaMoveWalk, kPrefixMoveWalk, sizeof(kPrefixMoveWalk), kExpectedMove, &HkMoveWalk,
			reinterpret_cast<void**>(&g_origMoveWalk), "walk request")) {
		return false;
	}
	if (g_origMoveTo == nullptr && !InstallOne(kRvaMoveTo, kPrefixMoveTo, sizeof(kPrefixMoveTo), kExpectedMove, &HkMoveTo,
			reinterpret_cast<void**>(&g_origMoveTo), "walk-to request")) {
		return false;
	}
	return true;
}

static void Engage(const char* reason) noexcept {
	if (g_engaged) {
		return;
	}
	if (!InstallHooks()) {
		return;
	}
	g_postponed = 0;
	g_resumed = false;
	g_aiHold.store(true, std::memory_order_release);
	g_engaged = true;
	char message[160] {};
	std::snprintf(message, sizeof(message), "ai: engaged (%s), monster AI postponed.", reason);
	g_context->LogInfo(message);
}

static void Disengage(const char* reason) noexcept {
	if (!g_engaged) {
		return;
	}
	g_aiHold.store(false, std::memory_order_release);
	g_engaged = false;
	char message[160] {};
	std::snprintf(message, sizeof(message), "ai: released (%s), postponed=%d.", reason, g_postponed);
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
	if (!MatchesPausePanel(event->text)) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	if (g_isInGame == nullptr || !g_isInGame()) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	if (isOpen) {
		if (!SetAddPanel(event->text)) {
			return D2RL::SharedEvents::UiMessageAction::Continue;
		}
		if (g_openPanelCount == 1) {
			Engage(event->text);
		}
	} else {
		const int before = g_openPanelCount;
		SetRemovePanel(event->text);
		if (g_openPanelCount == before) {
			return D2RL::SharedEvents::UiMessageAction::Continue;
		}
		if (g_openPanelCount == 0) {
			Disengage(event->text);
		}
	}
	return D2RL::SharedEvents::UiMessageAction::Continue;
}

static DWORD WINAPI WatchLoop(void*) noexcept {
	bool f9Down = false;
	while (true) {
		Sleep(10);
		const bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
		if (f9 && !f9Down) {
			if (g_engaged) {
				g_openPanelCount = 0;
				Disengage("F9");
			} else if (g_isInGame == nullptr || g_isInGame()) {
				Engage("F9");
			}
		}
		f9Down = f9;
		if (g_engaged && g_isInGame != nullptr && !g_isInGame()) {
			g_openPanelCount = 0;
			Disengage("left game");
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

	context->LogInfo("ai: loaded. Monster think postponement gate.");
	return true;
}
