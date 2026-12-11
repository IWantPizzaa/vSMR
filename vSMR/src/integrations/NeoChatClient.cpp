#include "platform/windows/PrecompiledHeader.hpp"
#include "integrations/NeoChatClient.hpp"

#include <NeoChatApi.h>

namespace
{
	// Resolved on every use, never cached: NeoChat may be unloaded at any time,
	// which would leave a cached pointer aiming at freed memory.
	template <typename Fn>
	Fn Resolve(const char* name)
	{
		const HMODULE neochat = ::GetModuleHandleA("NeoChat.dll");
		if (neochat == nullptr)
			return nullptr;
		const auto version = reinterpret_cast<NeoChat_GetApiVersion_t>(
			::GetProcAddress(neochat, "NeoChat_GetApiVersion"));
		if (version == nullptr || version() < 1)
			return nullptr;
		return reinterpret_cast<Fn>(::GetProcAddress(neochat, name));
	}

	HMODULE RegisteredWith = nullptr;
	int CallsSinceRegister = 0;
}

const std::vector<const char*>& VsmrNeoChat::Commands()
{
	// Keep in sync with VsmrPluginCommandHandler::Handle.
	static const std::vector<const char*> commands = {
		".smr",
		".smr editor",
		".smr reload",
		".smr insets",
		".smr diagnostics",
		".smr diag",
		".smr rdf on",
		".smr rdf off",
		".smr log",
		".smr log normal",
		".smr log verbose",
		".smr log off",
		".smr log status",
	};
	return commands;
}

void VsmrNeoChat::RegisterCommandsIfNeeded()
{
	const HMODULE neochat = ::GetModuleHandleA("NeoChat.dll");
	if (neochat == nullptr)
	{
		RegisteredWith = nullptr;
		return;
	}
	if (neochat == RegisteredWith && ++CallsSinceRegister < 300)
		return;

	const auto reg = Resolve<NeoChat_RegisterCommand_t>("NeoChat_RegisterCommand");
	if (reg == nullptr)
		return; // not ready yet: retry on the next call
	for (const char* command : Commands())
		reg(command);
	RegisteredWith = neochat;
	CallsSinceRegister = 0;
}

void VsmrNeoChat::UnregisterCommands()
{
	RegisteredWith = nullptr;
	CallsSinceRegister = 0;
	const auto unreg = Resolve<NeoChat_UnregisterCommand_t>("NeoChat_UnregisterCommand");
	if (unreg == nullptr)
		return;
	for (const char* command : Commands())
		unreg(command);
}
