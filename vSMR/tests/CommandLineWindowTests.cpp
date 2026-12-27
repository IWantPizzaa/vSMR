#include "platform/windows/PrecompiledHeader.hpp"

// Provider tests mock command delivery. Compile the real Win32 adapter in a
// separate namespace as well, to exercise its subclass and actual message pump.
#define VsmrEuroScopeCommandLine VsmrCommandLineWindowTests
#include "platform/windows/EuroScopeCommandLine.hpp"
#undef VsmrEuroScopeCommandLine
#include "integrations/NeoChatClient.hpp"

#include <string>
#include <vector>

namespace
{
	namespace Adapter = VsmrCommandLineWindowTests;
	Adapter::Owner TestOwner = Adapter::Owner::Vsid;
	int Completed = 0;
	int EnterCount = 0;
	int Remaining = 0;
	bool FollowupFailed = false;

	// Fake NeoChat: like the real one, queues the line behind a posted message.
	constexpr UINT NeoChatFlushMessage = WM_APP + 40U;
	HWND NeoChatWindow = nullptr; // null = NeoChat absent or too old
	std::vector<std::string> NeoChatQueue;
	std::vector<std::string> NeoChatSent;
	bool ConfirmedBeforeSent = false;

	LRESULT CALLBACK FakeNeoChat(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
		UINT_PTR, DWORD_PTR)
	{
		if (message == NeoChatFlushMessage)
		{
			NeoChatSent.insert(NeoChatSent.end(), NeoChatQueue.begin(), NeoChatQueue.end());
			NeoChatQueue.clear();
			return 0;
		}
		return ::DefSubclassProc(window, message, wParam, lParam);
	}

	bool Progress()
	{
		const auto state = Adapter::Poll(TestOwner);
		if (state != Adapter::SubmissionStatus::Confirmed)
			return false;
		ConfirmedBeforeSent = ConfirmedBeforeSent || !NeoChatQueue.empty();
		++Completed;
		if (--Remaining > 0)
			FollowupFailed = !Adapter::Begin(TestOwner, ".test next", nullptr, Progress);
		return true;
	}

	LRESULT CALLBACK HostEdit(HWND window, UINT message, WPARAM key, LPARAM param,
		UINT_PTR, DWORD_PTR)
	{
		if (message == WM_KEYDOWN && key == VK_RETURN)
		{
			++EnterCount;
			::SetWindowTextA(window, "");
			return 0;
		}
		return ::DefSubclassProc(window, message, key, param);
	}

	void PumpFor(DWORD milliseconds)
	{
		const ULONGLONG end = ::GetTickCount64() + milliseconds;
		do
		{
			MSG message{};
			while (::PeekMessage(&message, nullptr, 0, 0, PM_REMOVE))
			{
				::TranslateMessage(&message);
				::DispatchMessage(&message);
			}
			::MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
		} while (::GetTickCount64() < end);
	}
}

static std::string draftInput;
bool VsmrNeoChat::AppendDraft(const std::string& text)
{
	if (!NeoChatWindow) return false;
	draftInput += text;
	return true;
}

bool VsmrNeoChat::Submit(const std::string& command)
{
	if (NeoChatWindow == nullptr)
		return false;
	NeoChatQueue.push_back(command);
	return ::PostMessageA(NeoChatWindow, NeoChatFlushMessage, 0, 0) != FALSE;
}

void RunCommandLineWindowTests(std::vector<std::string>& failures)
{
	const auto check = [&](bool condition, const char* text) {
		if (!condition) failures.emplace_back(text);
	};
	// Off-screen but visible: discovery is confined to this test process, never
	// to the user's running EuroScope window. No focus or keyboard input injection.
	HWND host = ::CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "STATIC",
		"vSMR command adapter test", WS_POPUP, -20000, -20000, 800, 600,
		nullptr, nullptr, ::GetModuleHandle(nullptr), nullptr);
	HWND edit = ::CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
		10, 560, 700, 24, host, nullptr, ::GetModuleHandle(nullptr), nullptr);
	check(host && edit, "create isolated command-line test window");
	if (!host || !edit) { if (host) ::DestroyWindow(host); return; }
	::SetWindowSubclass(edit, HostEdit, 1, 0);
	::ShowWindow(host, SW_SHOWNOACTIVATE);
	for (int click = 0; click < 3; ++click)
	{
		Completed = 0;
		EnterCount = 0;
		Remaining = click == 1 ? 3 : 1;
		const int expected = Remaining;
		FollowupFailed = false;
		check(Adapter::Begin(Adapter::Owner::Vsid, ".test first", nullptr, Progress),
			"real command adapter accepts repeated button clicks");
		PumpFor(600);
		check(Completed == expected && EnterCount == expected && !FollowupFailed,
			"native progress timer completes every command in order without duplicates");
		check(!Adapter::IsBusy(), "real command adapter unlocks after completion");
	}
	TestOwner = Adapter::Owner::Cdm;
	Completed = 0; Remaining = 1; EnterCount = 0;
	check(Adapter::Begin(Adapter::Owner::Cdm, ".test cdm", nullptr, Progress), "CDM uses the shared command adapter");
	check(Adapter::Poll(Adapter::Owner::Vsid) == Adapter::SubmissionStatus::Idle, "vSID cannot consume CDM command completion");
	Adapter::Cancel(Adapter::Owner::Vsid);
	check(Adapter::IsBusy(), "vSID cancellation leaves a pending CDM command intact");
	PumpFor(300);
	check(Completed == 1 && EnterCount == 1 && !Adapter::IsBusy(), "CDM gets the same fast timer completion without duplicate Enter");
	TestOwner = Adapter::Owner::Vsid;
	check(Adapter::Begin(Adapter::Owner::Vsid, ".test cancel", nullptr, Progress), "start cancellation test");
	Adapter::Cancel(Adapter::Owner::Vsid);
	const int completedBeforeCancel = Completed;
	PumpFor(100);
	check(!Adapter::IsBusy() && Completed == completedBeforeCancel, "cancellation removes the native progress timer");

	// NeoChat hides EuroScope's command bar: the hidden command edit (ID 1003)
	// still receives the command, and a pending mirrored command is never replaced.
	// Leave the other edit visible in the bottom strip, as a competing
	// input from another plug-in. It must not be used in place of ID 1003.
	::SetWindowTextA(edit, "unrelated draft");
	HWND hiddenEdit = ::CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
		10, 560, 700, 24, host, reinterpret_cast<HMENU>(static_cast<INT_PTR>(1003)),
		::GetModuleHandle(nullptr), nullptr);
	check(hiddenEdit != nullptr, "create hidden EuroScope command edit");
	if (hiddenEdit != nullptr)
	{
		::SetWindowSubclass(hiddenEdit, HostEdit, 1, 0);
		check(!Adapter::Draft("Taxi via F"), "No invisible taxi draft");
		::ShowWindow(hiddenEdit, SW_SHOWNOACTIVATE);
		EnterCount = 0;
		check(Adapter::Draft("Taxi via F") && !Adapter::Draft("Taxi via G"), "Only draft into empty command line");
		PumpFor(60);
		char draft[64]{};
		::GetWindowTextA(hiddenEdit, draft, sizeof(draft));
		check(!EnterCount && std::string(draft) == "Taxi via F", "Draft neither submits nor overwrites");
		::SetWindowTextA(hiddenEdit, "");
		::ShowWindow(hiddenEdit, SW_HIDE);
		Completed = 0; Remaining = 1; EnterCount = 0;
		check(Adapter::Begin(Adapter::Owner::Cdm, ".test hidden", nullptr, Progress),
			"command adapter uses the command edit hidden by NeoChat");
		TestOwner = Adapter::Owner::Cdm;
		PumpFor(300);
		check(Completed == 1 && EnterCount == 1 && !Adapter::IsBusy(),
			"hidden command edit runs the command once");
		char text[32] = {};
		::GetWindowTextA(edit, text, static_cast<int>(sizeof(text)));
		check(std::string(text) == "unrelated draft", "other visible inputs keep their text");
		::SetWindowTextA(edit, "");
		check(Adapter::Begin(Adapter::Owner::Vsid, ".vsid area LFPG OFF", nullptr, Progress),
			"begin interrupted LFPG command");
		::SetWindowTextA(hiddenEdit, ".different");
		check(Adapter::Poll(Adapter::Owner::Vsid) == Adapter::SubmissionStatus::Ambiguous && !Adapter::IsBusy(),
			"replaced command is not confirmed or left busy");
		::GetWindowTextA(hiddenEdit, text, static_cast<int>(sizeof(text)));
		check(std::string(text) == ".different", "uncertain delivery leaves the replacement text intact");
		::SetWindowTextA(hiddenEdit, "");
		PumpFor(50);
		::EnableWindow(hiddenEdit, FALSE);
		check(!Adapter::Begin(Adapter::Owner::Vsid, ".vsid area LFPG OFF", nullptr, Progress),
			"disabled host command line cannot redirect vSID commands to a different edit");
		::EnableWindow(hiddenEdit, TRUE);
		::SetWindowTextA(hiddenEdit, ".contactme");
		std::string error;
		check(!Adapter::Begin(Adapter::Owner::Cdm, ".test hidden", &error, Progress) &&
			error.find("NeoChat") != std::string::npos,
			"pending NeoChat mirrored command is never overwritten");
		::GetWindowTextA(hiddenEdit, text, static_cast<int>(sizeof(text)));
		check(std::string(text) == ".contactme", "mirrored command left untouched");

		// NeoChat API version 4 submits the commands: same completion and ordering,
		// without touching the command edit, even with a pending command there.
		::SetWindowSubclass(host, FakeNeoChat, 2, 0);
		NeoChatWindow = host;
		draftInput.clear();
		check(Adapter::Draft("Taxi via F") && draftInput == "Taxi via F" && NeoChatQueue.empty(), "NeoChat draft is never submitted");
		TestOwner = Adapter::Owner::Vsid;
		Completed = 0; Remaining = 3; EnterCount = 0; FollowupFailed = false;
		check(Adapter::Begin(Adapter::Owner::Vsid, ".test first", nullptr, Progress),
			"NeoChat submits despite a pending mirrored command");
		check(Adapter::Poll(Adapter::Owner::Vsid) == Adapter::SubmissionStatus::Pending,
			"queued NeoChat command is not confirmed early");
		check(!Adapter::Begin(Adapter::Owner::Cdm, ".test busy", nullptr, Progress),
			"one NeoChat submission at a time");
		PumpFor(600);
		check(Completed == 3 && !FollowupFailed && !ConfirmedBeforeSent && !Adapter::IsBusy() &&
			NeoChatSent == std::vector<std::string>({ ".test first", ".test next", ".test next" }),
			"NeoChat command sequence completes in order without duplicates");
		::GetWindowTextA(hiddenEdit, text, static_cast<int>(sizeof(text)));
		check(EnterCount == 0 && std::string(text) == ".contactme",
			"NeoChat submission leaves the command edit untouched");

		check(Adapter::Begin(Adapter::Owner::Vsid, ".test cancel", nullptr, Progress),
			"start NeoChat cancellation test");
		Adapter::Cancel(Adapter::Owner::Vsid);
		PumpFor(100);
		check(Completed == 3 && !Adapter::IsBusy(), "cancelled NeoChat submission reports nothing");
		NeoChatWindow = nullptr;
		::RemoveWindowSubclass(host, FakeNeoChat, 2);
		TestOwner = Adapter::Owner::Vsid;
	}
	::DestroyWindow(host);
}
