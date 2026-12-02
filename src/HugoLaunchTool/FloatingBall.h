#pragma once
#include <windows.h>
#include <optional>

namespace HugoLaunchTool {
	inline constexpr wchar_t kFloatingBallClass[] = L"HugoLaunchTool.FloatingBall";

	class FloatingBall {
	public:
		~FloatingBall() { Destroy(); }
		FloatingBall() = default;
		FloatingBall(const FloatingBall&) = delete;
		FloatingBall& operator=(const FloatingBall&) = delete;
		bool Show(HWND notifyWindow, UINT activateMessage, UINT movedMessage, UINT exitMessage,
			const RECT& monitor, std::optional<POINT> savedPosition);
		void Hide();
		void Destroy();
		void KeepOnTop();
		POINT Position() const;
	private:
		static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
		LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
		void Paint();
		void UpdateShape();
		void ClampPosition(int x, int y);
		HWND window_ = nullptr;
		HWND notifyWindow_ = nullptr;
		UINT activateMessage_ = 0, movedMessage_ = 0, exitMessage_ = 0;
		RECT monitor_{};
		POINT downCursor_{}, downWindow_{};
		bool pressed_ = false, dragged_ = false;
		int diameter_ = 48;
	};
}
