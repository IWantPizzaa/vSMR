#pragma once

#include <string>
#include <vector>

// Optional NeoChat integration (lib/include/NeoChatApi.h). No link dependency:
// NeoChat.dll is looked up at runtime on every call, because it can be loaded
// after vSMR, or unloaded/reloaded at any time. EuroScope UI thread only.
namespace VsmrNeoChat
{
	bool AppendDraft(const std::string& text);
	// Sends one dot-command line (ANSI) through NeoChat (API version 4). True means
	// NeoChat queued it, to run right after the current plug-in callback: do not
	// send it another way. False when NeoChat is absent, too old or inactive.
	bool Submit(const std::string& command);

	// Every dot-command vSMR handles in OnCompileCommand, sub-commands included,
	// so NeoChat autocompletes them and never flags them as invalid.
	const std::vector<const char*>& Commands();

	// Registers Commands() once per NeoChat instance (refreshed every ~5 min in
	// case of a reload at the same address). Cheap: call from OnTimer.
	void RegisterCommandsIfNeeded();

	// Removes Commands() from NeoChat, if it is still loaded. Plug-in exit only.
	void UnregisterCommands();
}
