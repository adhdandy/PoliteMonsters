#include <D2RLPlugin/api.h>

#include <windows.h>

#include <cstdio>
#include <cwchar>

static constexpr D2RL::PluginInfo ImageDumpPluginInfo {
	.infoSize    = D2RL::PluginInfoSize,
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = "d2r-imagedump",
	.name        = "D2R Image Dump",
	.version     = "0.1.0",
	.author      = "D2RPause",
	.description = "Writes the decrypted D2R.exe image next to the plugin DLL after the game tables load.",
	.flags       = D2RL::PluginFlags::Client,
};

static HMODULE g_self     = nullptr;
static bool    g_dumped   = false;

static bool DumpGameImage(const D2RL::PluginContext* context) noexcept {
	const HMODULE core = GetModuleHandleW(L"D2RCore.dll");
	const HMODULE game = GetModuleHandleW(L"D2R.exe");
	if (core == nullptr || game == nullptr) {
		context->LogError("imagedump: D2RCore.dll or D2R.exe not loaded.");
		return false;
	}

	const uintptr_t coreBase  = reinterpret_cast<uintptr_t>(core);
	const uintptr_t gameBase  = *reinterpret_cast<const uintptr_t*>(coreBase + 0x716990);
	if (gameBase == 0 || gameBase != reinterpret_cast<uintptr_t>(game)) {
		context->LogError("imagedump: PrepareGame has not run yet. Will retry on next table load.");
		return false;
	}

	const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(gameBase);
	const auto* const nt  = reinterpret_cast<const IMAGE_NT_HEADERS64*>(gameBase + dos->e_lfanew);
	const DWORD imageSize = nt->OptionalHeader.SizeOfImage;

	wchar_t path[MAX_PATH] {};
	const DWORD pathLength = GetModuleFileNameW(g_self, path, MAX_PATH);
	wchar_t* const lastSlash = pathLength != 0 && pathLength < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
	if (lastSlash == nullptr) {
		context->LogError("imagedump: plugin path unavailable.");
		return false;
	}
	*lastSlash = L'\0';
	wcscat_s(path, L"\\d2r-image-dump.exe");

	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		context->LogError("imagedump: CreateFile failed for d2r-image-dump.exe.");
		return false;
	}

	DWORD written = 0;
	const BOOL ok = WriteFile(file, reinterpret_cast<const void*>(gameBase), imageSize, &written, nullptr);
	CloseHandle(file);
	if (!ok || written != imageSize) {
		context->LogError("imagedump: WriteFile failed.");
		return false;
	}

	const uintptr_t pauseSlot   = *reinterpret_cast<const uintptr_t*>(coreBase + 0x7046F8);
	const uintptr_t advanceSlot = *reinterpret_cast<const uintptr_t*>(coreBase + 0x704708);
	const uintptr_t debugSlot   = *reinterpret_cast<const uintptr_t*>(coreBase + 0x7050C8);
	char message[320] {};
	std::snprintf(message, sizeof(message),
		"imagedump: wrote %lu bytes. gameBase=0x%llX pause=0x%llX(0x%08X) advance=0x%llX(0x%08X) dbgGate=0x%llX(0x%02X)",
		written,
		static_cast<unsigned long long>(gameBase),
		static_cast<unsigned long long>(pauseSlot),
		*reinterpret_cast<const unsigned int*>(pauseSlot),
		static_cast<unsigned long long>(advanceSlot),
		*reinterpret_cast<const unsigned int*>(advanceSlot),
		static_cast<unsigned long long>(debugSlot),
		*reinterpret_cast<const unsigned char*>(debugSlot));
	context->LogInfo(message);
	return true;
}

static void DumpModuleImage(const D2RL::PluginContext* context, const wchar_t* module, const wchar_t* file) noexcept {
	const HMODULE handle = GetModuleHandleW(module);
	if (handle == nullptr) {
		context->LogError("imagedump: module not loaded.");
		return;
	}

	const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(handle);
	const auto* const nt  = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<uintptr_t>(handle) + dos->e_lfanew);
	const DWORD imageSize = nt->OptionalHeader.SizeOfImage;

	wchar_t path[MAX_PATH] {};
	const DWORD pathLength = GetModuleFileNameW(g_self, path, MAX_PATH);
	wchar_t* const lastSlash = pathLength != 0 && pathLength < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
	if (lastSlash == nullptr) {
		context->LogError("imagedump: plugin path unavailable.");
		return;
	}
	*lastSlash = L'\0';
	wcscat_s(path, file);

	const HANDLE fh = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (fh == INVALID_HANDLE_VALUE) {
		context->LogError("imagedump: CreateFile failed for module dump.");
		return;
	}

	DWORD written = 0;
	const BOOL ok = WriteFile(fh, reinterpret_cast<const void*>(handle), imageSize, &written, nullptr);
	CloseHandle(fh);
	if (!ok || written != imageSize) {
		context->LogError("imagedump: WriteFile failed for module dump.");
		return;
	}

	char message[192] {};
	std::snprintf(message, sizeof(message), "imagedump: %ls dumped %lu bytes.", file, written);
	context->LogInfo(message);
}

static void DumpShadowImages(const D2RL::PluginContext* context) noexcept {
	wchar_t dir[MAX_PATH] {};
	const DWORD length = GetModuleFileNameW(g_self, dir, MAX_PATH);
	wchar_t* const lastSlash = length != 0 && length < MAX_PATH ? wcsrchr(dir, L'\\') : nullptr;
	if (lastSlash == nullptr) {
		context->LogError("imagedump: plugin path unavailable (shadow walk).");
		return;
	}
	*lastSlash = L'\0';

	SYSTEM_INFO si {};
	GetSystemInfo(&si);
	uintptr_t address = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
	const uintptr_t limit = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
	unsigned shadowCount = 0;
	unsigned regionCount = 0;
	char message[192] {};

	while (address < limit) {
		MEMORY_BASIC_INFORMATION mbi {};
		if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi)) == 0) {
			break;
		}
		const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
		const uintptr_t end  = base + mbi.RegionSize;
		if (mbi.State == MEM_COMMIT
			&& (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) != 0
			&& (mbi.Protect & PAGE_GUARD) == 0) {

			bool imageHeader = false;
			if (base + 0x1000 <= end) {
				const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
				if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 && dos->e_lfanew < 0x400) {
					const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
					if (nt->Signature == IMAGE_NT_SIGNATURE
						&& nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64
						&& nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC
						&& nt->OptionalHeader.SizeOfImage >= 0x1000 && nt->OptionalHeader.SizeOfImage <= 0x80000000) {
						imageHeader = true;

						HMODULE owner = nullptr;
						const bool knownModule = GetModuleHandleExW(
							GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
							reinterpret_cast<LPCWSTR>(base), &owner) && owner == reinterpret_cast<HMODULE>(base);

						if (knownModule) {
							std::snprintf(message, sizeof(message), "imagedump: module %#llx size %#x.", static_cast<unsigned long long>(base), nt->OptionalHeader.SizeOfImage);
							context->LogInfo(message);
						} else if (shadowCount < 12) {
							wchar_t path[MAX_PATH] {};
							std::swprintf(path, MAX_PATH, L"%s\\d2r-shadow-%u-%llx.dll", dir, shadowCount, static_cast<unsigned long long>(base));
							const HANDLE fh = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
							bool ok = false;
							if (fh != INVALID_HANDLE_VALUE) {
								DWORD written = 0;
								ok = WriteFile(fh, reinterpret_cast<const void*>(base), nt->OptionalHeader.SizeOfImage, &written, nullptr) && written == nt->OptionalHeader.SizeOfImage;
								CloseHandle(fh);
							}
							std::snprintf(message, sizeof(message), "imagedump: shadow image %#llx size %#x dump=%s.", static_cast<unsigned long long>(base), nt->OptionalHeader.SizeOfImage, ok ? "ok" : "FAILED");
							context->LogInfo(message);
							++shadowCount;
						}
					}
				}
			}

			if (!imageHeader && mbi.Type == MEM_PRIVATE
				&& (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) != 0
				&& mbi.RegionSize >= 0x40000 && mbi.RegionSize <= 0x40000000 && regionCount < 8) {
				wchar_t path[MAX_PATH] {};
				std::swprintf(path, MAX_PATH, L"%s\\d2r-code-%u-%llx.bin", dir, regionCount, static_cast<unsigned long long>(base));
				const HANDLE fh = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
				bool ok = false;
				if (fh != INVALID_HANDLE_VALUE) {
					DWORD written = 0;
					ok = WriteFile(fh, reinterpret_cast<const void*>(base), static_cast<DWORD>(mbi.RegionSize), &written, nullptr) && written == mbi.RegionSize;
					CloseHandle(fh);
				}
				std::snprintf(message, sizeof(message), "imagedump: private exec region %#llx size %#llx dump=%s.", static_cast<unsigned long long>(base), static_cast<unsigned long long>(mbi.RegionSize), ok ? "ok" : "FAILED");
				context->LogInfo(message);
				++regionCount;
			}
		}
		address = end;
	}
}

static void OnTablesLoaded(const D2RL::PluginContext* context, const D2RL::Lifecycle::DataTablesLoadedEvent*, void*) noexcept {
	if (g_dumped || context == nullptr) {
		return;
	}
	g_dumped = DumpGameImage(context);
	if (g_dumped) {
		DumpModuleImage(context, L"D2R_loader.dll", L"\\d2r-loader-dump.dll");
		DumpModuleImage(context, L"D2RCore.dll", L"\\d2rcore-runtime-dump.dll");
		DumpShadowImages(context);
	}
}

D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* {
	return &ImageDumpPluginInfo;
}

D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept -> bool {
	if (context == nullptr) {
		return false;
	}

	GetModuleHandleExW(
		GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&ImageDumpPluginInfo),
		&g_self);

	const D2RL::LifecycleService* lifecycle = nullptr;
	if (context->QueryService(&lifecycle) != D2RL::ServiceQueryResult::Success
		|| !D2RL::HasLifecycleServiceField(lifecycle, D2RL::LifecycleServiceRequiredSize)) {
		context->LogError("imagedump: LifecycleService unavailable.");
		return false;
	}

	const D2RL::Lifecycle::DataTablesLoadedListener listener {
		.structSize = D2RL::Lifecycle::DataTablesLoadedListenerSize,
		.flags      = 0,
		.callback   = OnTablesLoaded,
	};
	D2RL::Lifecycle::ListenerHandle handle = D2RL::Lifecycle::InvalidHandle;
	if (lifecycle->registerDataTablesLoadedListener(context, &listener, &handle) != D2RL::Lifecycle::Result::Success) {
		context->LogError("imagedump: table-load listener registration failed.");
		return false;
	}

	context->LogInfo("imagedump loaded. Waiting for the first table load.");
	return true;
}
