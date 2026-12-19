#pragma once

#include <vector>

// Optional NeoChat integration (lib/include/NeoChatApi.h). No link dependency:
// NeoChat.dll is looked up at runtime on every call, because it can be loaded
// after vSMR, or unloaded/reloaded at any time. EuroScope UI thread only.
namespace VsmrNeoChat
{
	// Every dot-command vSMR handles in OnCompileCommand, sub-commands included,
	// so NeoChat autocompletes them and never flags them as invalid.
	const std::vector<const char*>& Commands();

	// Registers Commands() once per NeoChat instance (refreshed every ~5 min in
	// case of a reload at the same address). Cheap: call from OnTimer.
	void RegisterCommandsIfNeeded();

	// Removes Commands() from NeoChat, if it is still loaded. Plug-in exit only.
	void UnregisterCommands();
}
