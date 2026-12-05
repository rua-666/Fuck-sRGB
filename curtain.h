// A full screen black window.
//
// An HDR switch finishes by lighting the panel again, and only after that does DWM report
// the change and learn that it has to restart. The few tens of milliseconds in between
// show the desktop, which makes one display switch read as two separate blanks. Raising
// this window for the length of the restart turns the pair back into the single blank the
// HDR switch already produced.
class Curtain {
public:
    Curtain() = default;
    Curtain(const Curtain&) = delete;
    Curtain& operator=(const Curtain&) = delete;

    void show() noexcept {
        if (!ensure()) return;
        const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        SetWindowPos(window_, HWND_TOPMOST, left, top, width, height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visible_ = true;
    }

    void hide() noexcept {
        if (!visible_) return;
        visible_ = false;
        ShowWindow(window_, SW_HIDE);
    }

    bool visible() const noexcept { return visible_; }

    void destroy() noexcept {
        visible_ = false;
        if (window_) {
            DestroyWindow(window_);
            window_ = nullptr;
        }
    }

private:
    static constexpr wchar_t className[] = L"Codex.SdrGamma.Curtain.1";

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        return DefWindowProcW(hwnd, message, wp, lp);
    }

    static bool registered() noexcept {
        static const bool once = [] {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = procedure;
            wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            wc.lpszClassName = className;
            return RegisterClassW(&wc) != 0;
        }();
        return once;
    }

    bool ensure() noexcept {
        if (window_) return true;
        if (!registered()) return false;
        window_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                  className, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
        return window_ != nullptr;
    }

    HWND window_{};
    bool visible_{};
};
