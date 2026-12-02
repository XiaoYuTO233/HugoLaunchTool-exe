#include "FloatingBall.h"
#include <windowsx.h>
#include <algorithm>
#include <cstdlib>

namespace HugoLaunchTool {
	bool FloatingBall::Show(HWND notifyWindow, UINT activateMessage, UINT movedMessage, UINT exitMessage,
		const RECT& monitor, std::optional<POINT> savedPosition) {
		notifyWindow_ = notifyWindow;
		activateMessage_ = activateMessage;
		movedMessage_ = movedMessage;
		exitMessage_ = exitMessage;
		monitor_ = monitor;
		if (!window_) {
			WNDCLASSW klass{};
			klass.lpfnWndProc = WindowProc;
			klass.hInstance = GetModuleHandleW(nullptr);
			klass.hCursor = LoadCursorW(nullptr, IDC_HAND);
			klass.lpszClassName = kFloatingBallClass;
			if (!RegisterClassW(&klass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
			window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
				kFloatingBallClass, L"HugoLaunchTool 悬浮球", WS_POPUP,
				monitor.left, monitor.top, 48, 48, nullptr, nullptr, klass.hInstance, this);
			if (!window_) return false;
		}
		diameter_ = MulDiv(48, static_cast<int>(GetDpiForWindow(window_)), 96);
		SetWindowPos(window_, nullptr, 0, 0, diameter_, diameter_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		const int margin = MulDiv(16, static_cast<int>(GetDpiForWindow(window_)), 96);
		const POINT initial{ monitor.right - diameter_ - margin, monitor.top + (monitor.bottom - monitor.top - diameter_) / 2 };
		const POINT position = savedPosition.value_or(initial);
		ClampPosition(position.x, position.y);
		UpdateShape();
		SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
		return true;
	}

	void FloatingBall::Hide() { if (window_) ShowWindow(window_, SW_HIDE); }
	void FloatingBall::Destroy() {
		if (window_) DestroyWindow(window_);
		window_ = nullptr;
	}
	void FloatingBall::KeepOnTop() {
		if (window_ && IsWindowVisible(window_)) SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	}
	POINT FloatingBall::Position() const {
		RECT rect{};
		if (window_) GetWindowRect(window_, &rect);
		return { rect.left, rect.top };
	}
	void FloatingBall::ClampPosition(int x, int y) {
		x = (std::clamp)(x, static_cast<int>(monitor_.left), (std::max)(static_cast<int>(monitor_.left), static_cast<int>(monitor_.right) - diameter_));
		y = (std::clamp)(y, static_cast<int>(monitor_.top), (std::max)(static_cast<int>(monitor_.top), static_cast<int>(monitor_.bottom) - diameter_));
		SetWindowPos(window_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
	}
	void FloatingBall::UpdateShape() {
		const HRGN region = CreateEllipticRgn(0, 0, diameter_, diameter_);
		if (region && !SetWindowRgn(window_, region, TRUE)) DeleteObject(region);
		InvalidateRect(window_, nullptr, TRUE);
	}
	void FloatingBall::Paint() {
		PAINTSTRUCT paint{};
		const HDC dc = BeginPaint(window_, &paint);
		RECT rect{};
		GetClientRect(window_, &rect);
		const HBRUSH brush = CreateSolidBrush(RGB(35, 99, 208));
		FillRect(dc, &rect, brush);
		DeleteObject(brush);
		const HFONT font = CreateFontW(-MulDiv(23, static_cast<int>(GetDpiForWindow(window_)), 96),
			0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
			CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
		const HGDIOBJ previous = SelectObject(dc, font);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, RGB(255, 255, 255));
		DrawTextW(dc, L"H", 1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SelectObject(dc, previous);
		DeleteObject(font);
		EndPaint(window_, &paint);
	}

	LRESULT CALLBACK FloatingBall::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
		auto* ball = reinterpret_cast<FloatingBall*>(GetWindowLongPtrW(window, GWLP_USERDATA));
		if (message == WM_NCCREATE) {
			ball = static_cast<FloatingBall*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
			ball->window_ = window;
			SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ball));
		}
		return ball ? ball->HandleMessage(message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
	}
	LRESULT FloatingBall::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
		switch (message) {
		case WM_MOUSEACTIVATE: return MA_ACTIVATE;
		case WM_ERASEBKGND: return 1;
		case WM_PAINT: Paint(); return 0;
		case WM_LBUTTONDOWN:
			pressed_ = true; dragged_ = false;
			downCursor_ = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ClientToScreen(window_, &downCursor_);
			downWindow_ = Position();
			SetForegroundWindow(window_);
			SetCapture(window_);
			return 0;
		case WM_MOUSEMOVE:
			if (pressed_) {
				POINT cursor{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
				ClientToScreen(window_, &cursor);
				const int dx = cursor.x - downCursor_.x, dy = cursor.y - downCursor_.y;
				if (std::abs(dx) >= GetSystemMetrics(SM_CXDRAG) || std::abs(dy) >= GetSystemMetrics(SM_CYDRAG)) dragged_ = true;
				if (dragged_) ClampPosition(downWindow_.x + dx, downWindow_.y + dy);
			}
			return 0;
		case WM_LBUTTONUP:
			if (pressed_) {
				pressed_ = false;
				ReleaseCapture();
				PostMessageW(notifyWindow_, dragged_ ? movedMessage_ : activateMessage_, 0, 0);
			}
			return 0;
		case WM_CAPTURECHANGED: pressed_ = false; return 0;
		case WM_DPICHANGED:
			diameter_ = MulDiv(48, HIWORD(wParam), 96);
			SetWindowPos(window_, nullptr, 0, 0, diameter_, diameter_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			{ const auto position = Position(); ClampPosition(position.x, position.y); }
			UpdateShape(); return 0;
		case WM_CLOSE: PostMessageW(notifyWindow_, exitMessage_, 0, 0); return 0;
		}
		return DefWindowProcW(window_, message, wParam, lParam);
	}
}
