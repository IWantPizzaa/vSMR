#pragma once

#include <string>

namespace VsmrEuroScopeCommandLine
{
	enum class Owner
	{
		Vsid,
		Cdm
	};

	enum class SubmissionStatus
	{
		Idle,
		Pending,
		Confirmed,
		Ambiguous
	};

	// EuroScope does not expose command dispatch through its plug-in API. This
	// adapter targets only the empty command edit in the main bottom strip and
	// allows one pending submission at a time across all vSMR features. When
	// NeoChat hides EuroScope's command bar, the hidden command edit is used.
	// With NeoChat API version 4 or later, NeoChat submits the command instead:
	// the command edit is not touched, so a command pending there does not matter.
	// Confirmed then means that NeoChat has processed the line. A command handed
	// to NeoChat can no longer be withdrawn by Cancel.
	// Optional UI-thread progress pump, called every 50 ms only while pending.
	// The callback requests any host refresh itself and returns whether state
	// changed. Never called inline; no raw window invalidation is performed here.
	using ProgressCallback = bool (*)();
	bool Draft(const std::string& text);
	bool Begin(Owner owner, const std::string& command, std::string* outError = nullptr,
		ProgressCallback progress = nullptr);
	SubmissionStatus Poll(Owner owner);
	bool IsBusy() noexcept;
	bool HasPending(Owner owner) noexcept;
	void Cancel(Owner owner) noexcept;
}
