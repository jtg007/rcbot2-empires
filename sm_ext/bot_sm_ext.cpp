// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++, C#, and Java: http://www.viva64.com
#include "bot_sm_ext.h"
#include "bot_sm_natives.h"

//SourceMod::IBinTools *sm_bintools = nullptr;
SourceMod::ISDKTools *sm_sdktools = nullptr;
//SourceMod::ISDKHooks *sm_sdkhooks = nullptr;

using namespace SourceMod;

RCBotSourceModExt g_RCBotSourceMod;

bool RCBotSourceModExt::OnExtensionLoad(IExtension *me, IShareSys *sys, char *error,
		const std::size_t maxlength, bool late) {
	sharesys = sys;
	myself = me;

	/* Get the default interfaces from our configured SDK header */
	if (!SM_AcquireInterfaces(error, maxlength)) {
		sm_sdktools = nullptr;
		SM_UnsetInterfaces();
		return false;
	}

	sharesys->RegisterLibrary(myself, "RCBot2");
	sharesys->AddNatives(myself, g_RCBotNatives);
	return true;
}

void RCBotSourceModExt::OnExtensionUnload() {
	sm_sdktools = nullptr;
	SM_UnsetInterfaces();
}

void RCBotSourceModExt::OnExtensionsAllLoaded() {
}

void RCBotSourceModExt::OnExtensionPauseChange(bool pause) {
	
}

bool RCBotSourceModExt::QueryRunning(char *error, std::size_t maxlength) {
	return true;
}

bool RCBotSourceModExt::IsMetamodExtension() {
	return false;
}

const char *RCBotSourceModExt::GetExtensionName() {
	return g_RCBotPluginMeta.GetName();
}
const char *RCBotSourceModExt::GetExtensionURL() {
	return g_RCBotPluginMeta.GetURL();
}
const char *RCBotSourceModExt::GetExtensionTag() {
	return g_RCBotPluginMeta.GetLogTag();
}
const char *RCBotSourceModExt::GetExtensionAuthor() {
	return g_RCBotPluginMeta.GetAuthor();
}
const char *RCBotSourceModExt::GetExtensionVerString() {
	return g_RCBotPluginMeta.GetVersion();
}
const char *RCBotSourceModExt::GetExtensionDescription() {
	return g_RCBotPluginMeta.GetDescription();
}
const char *RCBotSourceModExt::GetExtensionDateString() {
	return g_RCBotPluginMeta.GetDate();
}

bool SM_LoadExtension(char *error, const std::size_t maxlength) {
	// BindToSourcemod may be called more than once when SourceMod announces
	// that its interfaces are attachable. Do not register a second extension.
	if (smexts != nullptr || myself != nullptr) {
		if (smexts != nullptr && myself != nullptr) {
			return true;
		}
		SM_UnsetInterfaces();
	}

	if ((smexts = static_cast<IExtensionManager*>(g_SMAPI->
		MetaFactory(SOURCEMOD_INTERFACE_EXTENSIONS, nullptr, nullptr))) == nullptr)
	{
		if (error && maxlength) {
			snprintf(error, maxlength, SOURCEMOD_INTERFACE_EXTENSIONS " interface not found");
		}
		return false;
	}

	/* This could be more dynamic */
	char path[256];
	g_SMAPI->PathFormat(path, sizeof(path), "addons/rcbot2/bin/%srcbot.2.sdk2013%s",
#if defined(_WIN64) || defined(__x86_64__) || defined(__amd64__)
		"x64/",
#else
		"",
#endif
#ifdef __linux__
		".so"
#elif defined(__APPLE__)
		".dylib"
#else
		".dll"
#endif
	);

	if ((myself = smexts->LoadExternal(&g_RCBotSourceMod, path, "rcbot2.ext", error, maxlength))
			== nullptr) {
		SM_UnsetInterfaces();
		return false;
	}
	return true;
}

void SM_UnloadExtension() {
	sm_sdktools = nullptr;
	if (smexts == nullptr || myself == nullptr) {
		SM_UnsetInterfaces();
		return;
	}

	if (smexts->UnloadExtension(myself)) {
		SM_UnsetInterfaces();
	}
}
