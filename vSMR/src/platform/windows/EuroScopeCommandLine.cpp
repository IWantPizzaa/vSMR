#include "platform/windows/PrecompiledHeader.hpp"
#include "integrations/NeoChatClient.hpp"
#include "platform/windows/EuroScopeCommandLine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <climits>
#include <vector>

namespace
{
	using VsmrEuroScopeCommandLine::Owner;
	using VsmrEuroScopeCommandLine::SubmissionStatus;

	struct PendingSubmission
	{
		Owner owner = Owner::Vsid;
		// Command edit, or our own message-only window when NeoChat submits
		HWND editControl = nullptr;
		bool viaNeoChat = false;
		bool neoChatDone = false;
		std::string command;
		std::chrono::steady_clock::time_point startedAt;
		VsmrEuroScopeCommandLine::ProgressCallback progress = nullptr;
	};

	PendingSubmission ActiveSubmission;
	bool SubmissionActive = false;
	constexpr UINT_PTR QuietCommandEnterSubclassId = 0x56534944U;
	constexpr UINT_PTR CommandProgressTimerId = 0x56534350U;
	constexpr UINT NeoChatDoneMessage = WM_APP + 1U;

	LRESULT CALLBACK QuietCommandEnterSubclass(
		HWND window,
		UINT message,
		WPARAM wParam,
		LPARAM lParam,
		UINT_PTR subclassId,
		DWORD_PTR referenceData)
	{
		(void)referenceData;
		if (message == WM_TIMER && wParam == CommandProgressTimerId)
		{
			if (SubmissionActive && ActiveSubmission.editControl == window && ActiveSubmission.progress)
			{
				// Use only the registered host refresh path. Invalidating all child
				// windows directly can repaint without rebuilding SDK screen objects.
				try { (void)ActiveSubmission.progress(); }
				catch (...)
				{
					VsmrEuroScopeCommandLine::Cancel(ActiveSubmission.owner);
				}
			}
			return 0;
		}
		if (message == NeoChatDoneMessage && SubmissionActive &&
			ActiveSubmission.viaNeoChat && ActiveSubmission.editControl == window)
		{
			ActiveSubmission.neoChatDone = true;
			return 0;
		}
		if (message == WM_CHAR && wParam == VK_RETURN &&
			SubmissionActive &&
			ActiveSubmission.editControl == window)
		{
			// EuroScope consumes the posted key-down. Do not pass the translated
			// Enter character to its single-line edit, which emits a system beep.
			return 0;
		}
		if (message == WM_NCDESTROY)
		{
			::KillTimer(window, CommandProgressTimerId);
			::RemoveWindowSubclass(window, QuietCommandEnterSubclass, subclassId);
		}
		return ::DefSubclassProc(window, message, wParam, lParam);
	}

	// EuroScope 3.2 main dialog: control ID of its command line Edit. NeoChat
	// hides the whole command bar (prompt, edit, status), but EuroScope still
	// runs commands entered in the hidden edit, as CoFrance relies on too.
	constexpr int EuroScopeCommandLineId = 1003;

	bool IsUsableEditControl(HWND window)
	{
		if (window == nullptr || !::IsWindow(window) || !::IsWindowEnabled(window))
			return false;

		char className[64] = {};
		if (::GetClassNameA(window, className, static_cast<int>(sizeof(className))) <= 0)
			return false;
		std::string classUpper(className);
		std::transform(classUpper.begin(), classUpper.end(), classUpper.begin(),
			[](unsigned char character) { return static_cast<char>(std::toupper(character)); });
		if (classUpper != "EDIT" && classUpper.find("RICHEDIT") == std::string::npos)
			return false;

		const LONG style = ::GetWindowLong(window, GWL_STYLE);
		return (style & ES_READONLY) == 0 && (style & ES_MULTILINE) == 0;
	}

	bool IsLikelyCommandEditControl(HWND window)
	{
		if (!IsUsableEditControl(window) || !::IsWindowVisible(window))
			return false;

		RECT rect = {};
		return ::GetWindowRect(window, &rect) &&
			rect.right - rect.left >= 120 && rect.bottom - rect.top >= 12;
	}

	struct MainWindowSearch
	{
		DWORD processId = 0;
		HWND bestWindow = nullptr;
		LONG bestArea = 0;
	};

	BOOL CALLBACK FindMainWindow(HWND window, LPARAM parameter)
	{
		MainWindowSearch* search = reinterpret_cast<MainWindowSearch*>(parameter);
		if (search == nullptr)
			return TRUE;
		DWORD processId = 0;
		const DWORD thread = ::GetWindowThreadProcessId(window, &processId);
		if (processId != search->processId || thread != ::GetCurrentThreadId() || !::IsWindowVisible(window) ||
			::GetWindow(window, GW_OWNER) != nullptr)
		{
			return TRUE;
		}

		RECT rect = {};
		if (!::GetWindowRect(window, &rect))
			return TRUE;
		const LONG width = (std::max)(0L, rect.right - rect.left);
		const LONG height = (std::max)(0L, rect.bottom - rect.top);
		const LONG area = width * height;
		if (area > search->bestArea)
		{
			search->bestArea = area;
			search->bestWindow = window;
		}
		return TRUE;
	}

	struct EditControlSearch
	{
		RECT mainRect = {};
		HWND bestEdit = nullptr;
		LONG bestScore = LONG_MIN;
	};

	BOOL CALLBACK FindCommandEdit(HWND window, LPARAM parameter)
	{
		EditControlSearch* search = reinterpret_cast<EditControlSearch*>(parameter);
		if (search == nullptr || !IsLikelyCommandEditControl(window))
			return TRUE;

		RECT rect = {};
		if (!::GetWindowRect(window, &rect) ||
			rect.left < search->mainRect.left || rect.right > search->mainRect.right ||
			rect.bottom < search->mainRect.bottom - 120 || rect.bottom > search->mainRect.bottom)
		{
			return TRUE;
		}

		const LONG style = ::GetWindowLong(window, GWL_STYLE);
		LONG score = rect.top + ((rect.right - rect.left) / 4);
		if ((style & WS_TABSTOP) != 0) score += 1000;
		if ((style & ES_AUTOHSCROLL) != 0) score += 500;
		if (rect.bottom >= search->mainRect.bottom - 80) score += 2000;
		if (score > search->bestScore)
		{
			search->bestScore = score;
			search->bestEdit = window;
		}
		return TRUE;
	}

	HWND ResolveCommandEdit()
	{
		MainWindowSearch mainSearch;
		mainSearch.processId = ::GetCurrentProcessId();
		::EnumWindows(FindMainWindow, reinterpret_cast<LPARAM>(&mainSearch));
		if (mainSearch.bestWindow == nullptr)
			return nullptr;

		// Prefer the host's command line even when NeoChat hides it. Another
		// plug-in may have a perfectly plausible edit in the bottom strip.
		// If the real control is disabled, never redirect its input elsewhere.
		const HWND hostEdit = ::GetDlgItem(mainSearch.bestWindow, EuroScopeCommandLineId);
		if (hostEdit != nullptr)
			return IsUsableEditControl(hostEdit) ? hostEdit : nullptr;

		EditControlSearch editSearch;
		if (!::GetWindowRect(mainSearch.bestWindow, &editSearch.mainRect))
			return nullptr;
		::EnumChildWindows(mainSearch.bestWindow, FindCommandEdit,
			reinterpret_cast<LPARAM>(&editSearch));
		return editSearch.bestEdit;
	}

	bool ReadWindowText(HWND window, std::string& outText)
	{
		outText.clear();
		if (window == nullptr || !::IsWindow(window))
			return false;

		constexpr int MaximumCommandCharacters = 64 * 1024;
		const int length = ::GetWindowTextLengthA(window);
		if (length < 0 || length > MaximumCommandCharacters)
			return false;
		std::vector<char> buffer(static_cast<std::size_t>(length) + 1U, '\0');
		if (length > 0 && ::GetWindowTextA(
			window, buffer.data(), static_cast<int>(buffer.size())) != length)
		{
			return false;
		}
		outText.assign(buffer.data(), static_cast<std::size_t>(length));
		return true;
	}

	void ClearActiveSubmission(bool removeInsertedText) noexcept
	{
		if (SubmissionActive && ActiveSubmission.viaNeoChat)
		{
			const HWND window = ActiveSubmission.editControl;
			ActiveSubmission = {};
			SubmissionActive = false;
			::DestroyWindow(window); // also drops its timer and subclass
			return;
		}
		if (SubmissionActive &&
			ActiveSubmission.editControl != nullptr &&
			::IsWindow(ActiveSubmission.editControl))
		{
			::KillTimer(ActiveSubmission.editControl, CommandProgressTimerId);
			::RemoveWindowSubclass(
				ActiveSubmission.editControl,
				QuietCommandEnterSubclass,
				QuietCommandEnterSubclassId);
		}
		if (removeInsertedText && SubmissionActive &&
			ActiveSubmission.editControl != nullptr && ::IsWindow(ActiveSubmission.editControl))
		{
			std::string currentText;
			if (ReadWindowText(ActiveSubmission.editControl, currentText) &&
				currentText == ActiveSubmission.command)
			{
				::SetWindowTextA(ActiveSubmission.editControl, "");
			}
		}
		ActiveSubmission = {};
		SubmissionActive = false;
	}

	// NeoChat only reports that it queued the line, as a message posted to this
	// thread. Posted messages are delivered in order, so one posted to our own
	// window right after it arrives once NeoChat has processed the line.
	bool BeginViaNeoChat(
		Owner owner,
		const std::string& command,
		VsmrEuroScopeCommandLine::ProgressCallback progress)
	{
		const HWND window = ::CreateWindowExA(0, "STATIC", "", 0, 0, 0, 0, 0,
			HWND_MESSAGE, nullptr, ::GetModuleHandleA(nullptr), nullptr);
		if (window == nullptr)
			return false;
		if (!::SetWindowSubclass(
				window, QuietCommandEnterSubclass, QuietCommandEnterSubclassId, 0U) ||
			!VsmrNeoChat::Submit(command))
		{
			::DestroyWindow(window);
			return false;
		}

		ActiveSubmission.owner = owner;
		ActiveSubmission.editControl = window;
		ActiveSubmission.viaNeoChat = true;
		ActiveSubmission.command = command;
		ActiveSubmission.startedAt = std::chrono::steady_clock::now();
		ActiveSubmission.progress = progress;
		SubmissionActive = true;
		if (progress != nullptr)
			::SetTimer(window, CommandProgressTimerId, 50U, nullptr);
		// If this fails, the submission ends as Ambiguous: the line is already queued.
		(void)::PostMessageA(window, NeoChatDoneMessage, 0, 0);
		return true;
	}
}

bool VsmrEuroScopeCommandLine::Draft(const std::string& text)
{
	if (IsBusy() || text.empty() || text.find_first_of("\r\n") != std::string::npos) return false;
	if (VsmrNeoChat::AppendDraft(text)) return true;
	const HWND edit = ResolveCommandEdit();
	std::string existing;
	if (!edit || !::IsWindowVisible(edit) || ::GetDlgCtrlID(edit) != EuroScopeCommandLineId ||
		!ReadWindowText(edit, existing) || !existing.empty()) return false;
	const CA2W wide(text.c_str(), CP_UTF8);
	if (!::SetWindowTextW(edit, wide)) return false;
	if (::GetForegroundWindow() == ::GetAncestor(edit, GA_ROOT)) ::SetFocus(edit);
	const int end = ::GetWindowTextLengthW(edit);
	::SendMessage(edit, EM_SETSEL, static_cast<WPARAM>(end), end);
	return true;
}

bool VsmrEuroScopeCommandLine::Begin(
	Owner owner,
	const std::string& command,
	std::string* outError,
	ProgressCallback progress)
{
	auto fail = [&](const char* message)
	{
		if (outError != nullptr)
			*outError = message;
		return false;
	};
	if (outError != nullptr)
		outError->clear();
	if (SubmissionActive)
		return fail("EuroScope is still processing another vSMR command.");
	if (command.empty() || command.size() > 4096U || command.front() != '.' ||
		command.find_first_of("\r\n") != std::string::npos ||
		std::find(command.begin(), command.end(), '\0') != command.end())
	{
		return fail("The generated EuroScope command is invalid.");
	}

	if (BeginViaNeoChat(owner, command, progress))
		return true;

	HWND editControl = ResolveCommandEdit();
	std::string existingText;
	if (editControl == nullptr || !ReadWindowText(editControl, existingText))
		return fail("EuroScope's command line is unavailable.");
	if (!existingText.empty())
	{
		// A hidden command line only holds text while NeoChat mirrors a pending
		// dot-command there: replacing it would make NeoChat show ours instead.
		return fail(::IsWindowVisible(editControl)
			? "Clear EuroScope's command line before using this button."
			: "Clear the pending command in NeoChat before using this button.");
	}
	if (!::SetWindowTextA(editControl, command.c_str()))
		return fail("EuroScope's command line could not be updated.");
	if (!::SetWindowSubclass(
		editControl,
		QuietCommandEnterSubclass,
		QuietCommandEnterSubclassId,
		0U))
	{
		::SetWindowTextA(editControl, "");
		return fail("EuroScope's command line could not be prepared.");
	}

	ActiveSubmission.owner = owner;
	ActiveSubmission.editControl = editControl;
	ActiveSubmission.command = command;
	ActiveSubmission.startedAt = std::chrono::steady_clock::now();
	ActiveSubmission.progress = progress;
	SubmissionActive = true;
	// If Windows cannot create the timer, the regular EuroScope timer remains
	// the fallback. No worker thread or callback survives cancellation/unload.
	if (progress != nullptr)
		::SetTimer(editControl, CommandProgressTimerId, 50U, nullptr);

	const bool keyDownPosted =
		::PostMessageA(editControl, WM_KEYDOWN, VK_RETURN, 0) != FALSE;
	const bool keyUpPosted =
		::PostMessageA(editControl, WM_KEYUP, VK_RETURN, 0) != FALSE;
	if (!keyDownPosted)
	{
		ClearActiveSubmission(true);
		return fail("EuroScope did not accept the command.");
	}
	(void)keyUpPosted;
	return true;
}

VsmrEuroScopeCommandLine::SubmissionStatus
VsmrEuroScopeCommandLine::Poll(Owner owner)
{
	if (!SubmissionActive || ActiveSubmission.owner != owner)
		return SubmissionStatus::Idle;

	if (ActiveSubmission.viaNeoChat)
	{
		if (ActiveSubmission.neoChatDone)
		{
			ClearActiveSubmission(false);
			return SubmissionStatus::Confirmed;
		}
		if (std::chrono::steady_clock::now() - ActiveSubmission.startedAt <
			std::chrono::seconds(4))
		{
			return SubmissionStatus::Pending;
		}
		ClearActiveSubmission(false);
		return SubmissionStatus::Ambiguous;
	}

	std::string currentText;
	if (!ReadWindowText(ActiveSubmission.editControl, currentText))
	{
		ClearActiveSubmission(false);
		return SubmissionStatus::Ambiguous;
	}
	if (currentText != ActiveSubmission.command)
	{
		ClearActiveSubmission(false);
		// Replaced text is not an acknowledgement. In particular it must
		// never advance an LFPG area toggle sequence.
		return currentText.empty() ? SubmissionStatus::Confirmed : SubmissionStatus::Ambiguous;
	}
	if (std::chrono::steady_clock::now() - ActiveSubmission.startedAt <
		std::chrono::seconds(4))
	{
		return SubmissionStatus::Pending;
	}

	ClearActiveSubmission(true);
	return SubmissionStatus::Ambiguous;
}

bool VsmrEuroScopeCommandLine::HasPending(Owner owner) noexcept
{
	return SubmissionActive && ActiveSubmission.owner == owner;
}

bool VsmrEuroScopeCommandLine::IsBusy() noexcept
{
	return SubmissionActive;
}

void VsmrEuroScopeCommandLine::Cancel(Owner owner) noexcept
{
	if (SubmissionActive && ActiveSubmission.owner == owner)
		ClearActiveSubmission(true);
}
