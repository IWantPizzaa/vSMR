#pragma once

#include "platform/windows/ResourceIds.h"

#include <atomic>
#include <memory>
#include <string>
#include <thread>

class CSMRRadar;
class VsmrControlCenterBridge;

class CVsmrControlCenterDialog : public CDialogEx
{
	DECLARE_DYNAMIC(CVsmrControlCenterDialog)

public:
	enum class Page
	{
		Display,
		Aviso,
		Alerts,
		Groups,
		Modes,
		Profiles,
		Settings
	};

	explicit CVsmrControlCenterDialog(CSMRRadar* owner, CWnd* parent = nullptr);
	virtual ~CVsmrControlCenterDialog();

	enum { IDD = IDD_VSMR_CONTROL_CENTER_DIALOG };

	void SetOwner(CSMRRadar* owner);
	void ShowPage(Page page);
	void ShowLastPage();
	void SyncFromRadar(const std::string& reason = "runtime");
	void RestoreWindowPlacementOrDefault(const CRect& fallback);
	void ConstrainToEuroScopeWindow();

protected:
	virtual void DoDataExchange(CDataExchange* pDX) override;
	virtual BOOL OnInitDialog() override;
	virtual void OnCancel() override;
	virtual void OnOK() override;

	afx_msg void OnClose();
	afx_msg void OnDestroy();
	afx_msg void OnSize(UINT nType, int cx, int cy);
	afx_msg void OnMove(int x, int y);
	afx_msg void OnMoving(UINT fwSide, LPRECT pRect);
	afx_msg void OnTimer(UINT_PTR nIDEvent);
	afx_msg void OnGetMinMaxInfo(MINMAXINFO* lpMMI);
	afx_msg LRESULT OnGithubDownloadComplete(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnWebViewMessageReceived(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnWebViewFallback(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnWebViewReady(WPARAM wParam, LPARAM lParam);

	DECLARE_MESSAGE_MAP()

private:
	struct WebViewHostState;
	struct GithubDownloadResult;
	static constexpr UINT kGithubDownloadCompleteMessage = WM_APP + 0x552;

	void InitializeWebView();
	void WebViewThreadMain();
	void WebViewThreadMainImpl();
	bool AcquireWebViewHostWindowClass();
	void ReleaseWebViewHostWindowClass();
	static LRESULT CALLBACK WebViewThreadWindowProc(
		HWND window,
		UINT message,
		WPARAM wParam,
		LPARAM lParam);
	HRESULT OnWebViewEnvironmentCreated(HRESULT result, IUnknown* environment);
	HRESULT OnWebViewControllerCreated(HRESULT result, IUnknown* controller);
	void ConfigureWebView();
	void ResizeWebView();
	void ResizeWebViewOnStaThread();
	void NotifyWebViewParentMovedOnStaThread();
	void SendQueuedJsonOnStaThread();
	void ShowRequestedPageOnStaThread();
	void CompleteWebViewPageReadyOnStaThread();
	void MaybeStopWebViewThreadOnStaThread();
	void StopWebViewThread();
	void ShutdownWebView();
	void ShowFallback(const std::string& message);
	bool QueueWebMessageForDialog(std::string json);
	void LogRejectedWebMessage(const char* reason) noexcept;
	void LogOutboundQueueIssue(const char* reason) noexcept;
	void ReportWebViewCallbackFailure(
		const char* callback,
		const char* detail = nullptr) noexcept;
	void SendJsonToWebView(const std::string& json) noexcept;
	void BeginNativeWindowDrag();
	void RequestComputerResource(
		const std::string& resource,
		const std::string& requestId,
		const std::string& path = {});
	void RequestResetDefaults(const std::string& requestId);
	void RequestGithubResource(
		const std::string& resource,
		const std::string& url,
		const std::string& requestId);
	void StopGithubDownload();
	void SaveWindowPlacement();
	std::wstring ResolveWebResourceFolder() const;
	std::wstring WebViewUserDataFolder() const;
	std::wstring WindowPlacementPath() const;
	std::string PageName(Page page) const;

	CSMRRadar* Owner = nullptr;
	Page CurrentPage = Page::Display;
	bool Closing = false;
	bool CloseAcknowledged = false;
	bool WindowPlacementDirty = false;
	std::atomic<bool> WebViewReady{ false };

	CStatic FallbackLabel;
	std::unique_ptr<WebViewHostState> WebHost;
	std::unique_ptr<VsmrControlCenterBridge> Bridge;
	std::shared_ptr<std::atomic<bool>> LifetimeToken;
	std::thread WebViewThread;
	std::thread GithubDownloadThread;
	std::atomic<bool> GithubDownloadInProgress{ false };
	std::atomic<bool> GithubDownloadCancellationRequested{ false };
};
