#include <D2RLPlugin/api.h>

#include <windows.h>

#include <cstdio>
#include <cstring>

using ExecuteConsoleCommandFn = bool(__fastcall*)(const char* command) noexcept;

static ExecuteConsoleCommandFn g_executeConsoleCommand = nullptr;
static const D2RL::ThreadService* g_threadService = nullptr;

static bool g_autoEnabled = false;
static bool g_inventoryOpen = false;
static bool g_frozenByUs = false;

static constexpr D2RL::PluginInfo FreezeTestPluginInfo {
	.infoSize    = D2RL::PluginInfoSize,
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = "d2r-freeze-test",
	.name        = "D2R Freeze Test",
	.version     = "0.2.0",
	.author      = "D2RPause",
	.description = "Freezes hostile NPCs while player inventory is open. Manual freeze hotkeys included.",
	.flags       = D2RL::PluginFlags::Client,
};

static void RunCommand(const D2RL::PluginContext* context, void* userData) noexcept {
	const char* command = static_cast<const char*>(userData);
	const bool ok = g_executeConsoleCommand != nullptr && command != nullptr && g_executeConsoleCommand(command);

	if (context != nullptr) {
		char message[160] {};
		std::snprintf(message, sizeof(message), "freeze-test: %s -> %s", command != nullptr ? command : "(null)", ok ? "accepted" : "failed");
		context->WriteConsoleMessage(message, ok ? D2RL::ConsoleMessageKind::Output : D2RL::ConsoleMessageKind::Error);
	}
}

static void QueueCommand(const D2RL::PluginContext* context, const char* command) noexcept {
	if (g_threadService != nullptr && g_threadService->runOnUiThread != nullptr) {
		if (g_threadService->runOnUiThread(context, RunCommand, const_cast<char*>(command)) == D2RL::Threads::Result::Success) {
			return;
		}
	}
	RunCommand(context, const_cast<char*>(command));
}

static auto OnHotkey(const D2RL::PluginContext* context, const D2RL::Input::ActionEvent* event, void* userData) noexcept -> D2RL::Input::ActionResult {
	if (context == nullptr || !D2RL::Input::HasActionEventField(event, D2RL::Input::ActionEventRequiredSize)) {
		return D2RL::Input::ActionResult::Ignored;
	}
	if (event->kind != D2RL::Input::ActionEventKind::Pressed) {
		return D2RL::Input::ActionResult::Ignored;
	}

	QueueCommand(context, static_cast<const char*>(userData));
	return D2RL::Input::ActionResult::Handled;
}

static auto OnToggleAuto(const D2RL::PluginContext* context, const D2RL::Input::ActionEvent* event, void*) noexcept -> D2RL::Input::ActionResult {
	if (context == nullptr || !D2RL::Input::HasActionEventField(event, D2RL::Input::ActionEventRequiredSize)) {
		return D2RL::Input::ActionResult::Ignored;
	}
	if (event->kind != D2RL::Input::ActionEventKind::Pressed) {
		return D2RL::Input::ActionResult::Ignored;
	}

	g_autoEnabled = !g_autoEnabled;
	context->WriteConsoleMessage(g_autoEnabled ? "freeze-test: auto freeze ON." : "freeze-test: auto freeze OFF.", D2RL::ConsoleMessageKind::Output);

	if (!g_autoEnabled && g_frozenByUs) {
		g_frozenByUs = false;
		QueueCommand(context, "freeze 0");
	} else if (g_autoEnabled && g_inventoryOpen && !g_frozenByUs) {
		g_frozenByUs = true;
		QueueCommand(context, "freeze 2");
	}
	return D2RL::Input::ActionResult::Handled;
}

static auto OnUiMessage(const D2RL::PluginContext* context, const D2RL::SharedEvents::UiMessageEvent* event, void*) noexcept -> D2RL::SharedEvents::UiMessageAction {
	if (!g_autoEnabled || context == nullptr || event == nullptr || event->target == nullptr || event->command == nullptr) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	if (std::strcmp(event->target, "PanelManager") != 0 || event->text == nullptr) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}
	if (std::strstr(event->text, "PlayerInventory") == nullptr) {
		return D2RL::SharedEvents::UiMessageAction::Continue;
	}

	const bool opening = std::strcmp(event->command, "OpenPanel") == 0 || std::strcmp(event->command, "OpenExclusivePanel") == 0;
	const bool closing = std::strcmp(event->command, "ClosePanel") == 0 || std::strcmp(event->command, "UnloadPanel") == 0;

	if (opening && !g_inventoryOpen) {
		g_inventoryOpen = true;
		if (!g_frozenByUs) {
			g_frozenByUs = true;
			QueueCommand(context, "freeze 2");
		}
	} else if (closing && g_inventoryOpen) {
		g_inventoryOpen = false;
		if (g_frozenByUs) {
			g_frozenByUs = false;
			QueueCommand(context, "freeze 0");
		}
	}

	return D2RL::SharedEvents::UiMessageAction::Continue;
}

static auto RegisterHotkey(
	const D2RL::PluginContext* context,
	const D2RL::InputService* input,
	const char* logicalId,
	const char* displayName,
	D2RL::Input::Key key,
	const char* command,
	D2RL::Input::ActionCallback callback) noexcept -> bool
{
	const D2RL::Input::ActionRegistration registration {
		.structSize       = D2RL::Input::ActionRegistrationSize,
		.logicalId        = logicalId,
		.displayName      = displayName,
		.category         = "D2R Freeze Test",
		.defaultPrimary   = { .key = key },
		.defaultSecondary = { .key = D2RL::Input::Key::None },
		.callback         = callback,
		.userData         = const_cast<char*>(command),
	};
	D2RL::Input::ActionHandle action = D2RL::Input::InvalidHandle;
	return input->registerAction(context, &registration, &action) == D2RL::Input::Result::Success
		&& action != D2RL::Input::InvalidHandle;
}

D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* {
	return &FreezeTestPluginInfo;
}

D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept -> bool {
	if (context == nullptr) {
		return false;
	}

	const HMODULE core = GetModuleHandleW(L"D2RCore.dll");
	if (core == nullptr) {
		context->LogError("freeze-test: D2RCore.dll not loaded.");
		return false;
	}

	g_executeConsoleCommand = reinterpret_cast<ExecuteConsoleCommandFn>(GetProcAddress(core, "ExecuteConsoleCommand"));
	if (g_executeConsoleCommand == nullptr) {
		context->LogError("freeze-test: ExecuteConsoleCommand export missing.");
		return false;
	}

	if (context->QueryService(&g_threadService) != D2RL::ServiceQueryResult::Success) {
		g_threadService = nullptr;
	}

	const D2RL::InputService* input = nullptr;
	if (context->QueryService(&input) != D2RL::ServiceQueryResult::Success || !D2RL::HasInputServiceField(input, D2RL::InputServiceRequiredSize)) {
		context->LogError("freeze-test: InputService unavailable.");
		return false;
	}

	const bool registered =
		RegisterHotkey(context, input, "freeze-mode-1", "Freeze mode 1", D2RL::Input::Key::F6, "freeze 1", OnHotkey) &&
		RegisterHotkey(context, input, "freeze-mode-2", "Freeze mode 2", D2RL::Input::Key::F7, "freeze 2", OnHotkey) &&
		RegisterHotkey(context, input, "freeze-mode-0", "Freeze mode 0", D2RL::Input::Key::F8, "freeze 0", OnHotkey) &&
		RegisterHotkey(context, input, "cheat-freeze-1", "Cheat freeze 1", D2RL::Input::Key::F9, "cheat freeze 1", OnHotkey) &&
		RegisterHotkey(context, input, "toggle-auto", "Toggle auto freeze", D2RL::Input::Key::F10, nullptr, OnToggleAuto);

	if (!registered) {
		context->LogError("freeze-test: hotkey registration failed.");
		return false;
	}

	const D2RL::SharedEventService* sharedEvents = nullptr;
	if (context->QueryService(&sharedEvents) == D2RL::ServiceQueryResult::Success
		&& D2RL::HasSharedEventServiceField(sharedEvents, D2RL::SharedEventServiceRequiredSize)) {
		const D2RL::SharedEvents::UiMessageListener listener {
			.structSize = D2RL::SharedEvents::UiMessageListenerSize,
			.priority   = 0,
			.callback   = OnUiMessage,
		};
		D2RL::SharedEvents::ListenerHandle handle = D2RL::SharedEvents::InvalidHandle;
		if (sharedEvents->registerUiMessageListener(context, &listener, &handle) != D2RL::SharedEvents::Result::Success) {
			context->WriteConsoleMessage("freeze-test: UI listener registration failed. Auto freeze disabled.", D2RL::ConsoleMessageKind::Warning);
			g_autoEnabled = false;
		}
	} else {
		context->WriteConsoleMessage("freeze-test: SharedEventService unavailable. Auto freeze disabled.", D2RL::ConsoleMessageKind::Warning);
		g_autoEnabled = false;
	}

	context->LogInfo("freeze-test loaded. F6=freeze 1, F7=freeze 2, F8=freeze 0, F9=cheat freeze 1, F10=toggle auto.");
	return true;
}

D2RL_PLUGIN_EXPORT void D2RLoaderUnloadPlugin() noexcept {
	if (g_frozenByUs && g_executeConsoleCommand != nullptr) {
		g_executeConsoleCommand("freeze 0");
	}
	g_frozenByUs = false;
	g_inventoryOpen = false;
	g_executeConsoleCommand = nullptr;
	g_threadService = nullptr;
}
