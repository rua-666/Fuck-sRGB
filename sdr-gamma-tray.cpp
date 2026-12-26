#include "edge-gamma-core.h"
#include "autostart.h"
#include "integrity.h"
#include "curtain.h"
#include "overlay-mode.h"
#include "trace.h"

constexpr wchar_t title[] = L"Fuck sRGB";
constexpr wchar_t versionText[] = L"Fuck sRGB 1.3.6";
constexpr wchar_t windowClass[] = L"Codex.SdrGamma.Tray.1";
constexpr UINT trayId = 1;
constexpr UINT iconMessage = WM_APP + 1;
constexpr UINT doneMessage = WM_APP + 2;
constexpr UINT firstMode = 100;
constexpr UINT exitCommand = 110;
constexpr UINT iconResource = 101;
constexpr UINT tickMilliseconds = 1500;
constexpr ULONGLONG settleRetry = 5000;
constexpr ULONGLONG successGuard = 1000;
constexpr unsigned settlePolls = 2;
constexpr unsigned automaticFailures = 2;
constexpr UINT autostartCommand = 111;
constexpr UINT overlayCommand = 112;
constexpr UINT fastTimer = 2;
constexpr UINT fastInterval = 40;
constexpr unsigned fastSettled = 2;
constexpr unsigned fastLimit = 50;
constexpr UINT curtainTimer = 3;
constexpr UINT curtainLimit = 10000;
constexpr const wchar_t* modes[] = {
    L"Native", L"Gamma2.2", L"Gamma2.4", L"Linear"
};
static_assert(ARRAYSIZE(modes) == selectableCount);

enum class HdrState { Unavailable, Inactive, Active };

HdrState detectHdr() noexcept {
    try {
        return anyActiveDisplayHdr() ? HdrState::Active : HdrState::Inactive;
    } catch (...) {
        return HdrState::Unavailable;
    }
}

std::wstring errorText(Failure failure) {
    wchar_t code[32];
    swprintf_s(code, L"\nError code 0x%08lX", failure.code);
    return std::wstring(failure.operation) + code;
}

// The chosen mode survives a restart, so turning HDR back on restores it without the
// user having to pick it again.
Mode loadDesired() noexcept {
    HKEY key{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Fuck-sRGB", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return Mode::Srgb;
    DWORD value = 0, type = 0, size = sizeof(value);
    const LONG status = RegQueryValueExW(key, L"Mode", nullptr, &type,
                                         reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(value) ||
        value >= selectableCount)
        return Mode::Srgb;
    return static_cast<Mode>(value);
}

// Overlay planes stay available by default: they save power, so the planes are only
// given up when the user asks for it.
bool loadOverlayDisabled() noexcept {
    HKEY key{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Fuck-sRGB", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return false;
    DWORD value = 0, type = 0, size = sizeof(value);
    const LONG status = RegQueryValueExW(key, L"DisableOverlay", nullptr, &type,
                                         reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(value) && value != 0;
}

void saveOverlayDisabled(bool disabled) noexcept {
    HKEY key{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Fuck-sRGB", 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    const DWORD value = disabled ? 1u : 0u;
    RegSetValueExW(key, L"DisableOverlay", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
}

void saveDesired(Mode mode) noexcept {
    HKEY key{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Fuck-sRGB", 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    const DWORD value = index(mode);
    RegSetValueExW(key, L"Mode", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
}

class Tray {
public:
    explicit Tray(HINSTANCE instance) : icon_(LoadIconW(instance, MAKEINTRESOURCEW(iconResource))) {
        if (!icon_) fail(L"Load tray icon");
    }

    int run(HINSTANCE instance) {
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        if (!taskbarCreated_) fail(L"Register taskbar message");

        WNDCLASSW wc{};
        wc.hInstance = instance;
        wc.lpfnWndProc = procedure;
        wc.lpszClassName = windowClass;
        wc.hIcon = icon_;
        if (!RegisterClassW(&wc)) fail(L"Register tray window class");
        hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass, title, WS_POPUP,
                                0, 0, 0, 0, nullptr, nullptr, instance, this);
        if (!hwnd_) fail(L"Create tray window");

        // A logon start can reach this code before the taskbar is ready to answer, which is
        // not a reason to give up: only the taskbar messages are lost, and the icon is added
        // again by the timer as soon as the shell accepts it.
        if (!ChangeWindowMessageFilterEx(hwnd_, iconMessage, MSGFLT_ALLOW, nullptr) ||
            !ChangeWindowMessageFilterEx(hwnd_, taskbarCreated_, MSGFLT_ALLOW, nullptr))
            trace(std::wstring(L"message filter not set (") + hexCode(GetLastError()) + L")");
        hdr_ = detectHdr();
        settled_ = hdr_;
        if (!refresh() && hdr_ == HdrState::Active)
            MessageBoxW(nullptr, error_.c_str(), title, MB_OK | MB_ICONWARNING);
        addIcon();
        autostart_.adopt();
        if (!SetTimer(hwnd_, 1, tickMilliseconds, nullptr)) fail(L"Start display monitoring");
        trace(L"tray running");
        startWork(current_.mode, false, false);

        MSG msg{};
        int status;
        while ((status = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (status < 0) fail(L"Read window messages");
        trace(L"tray stopped");
        return 0;
    }

    ~Tray() {
        if (worker_.joinable()) worker_.join();
        if (hwnd_ && IsWindow(hwnd_)) DestroyWindow(hwnd_);
    }

private:
    HWND hwnd_{};
    HICON icon_{};
    UINT taskbarCreated_{};
    Patcher patcher_;
    EdgeSync edge_{patcher_.session};
    Current current_{};
    Current result_{};
    HdrState hdr_ = HdrState::Unavailable;
    HdrState settled_ = HdrState::Unavailable;
    Mode desired_ = loadDesired();
    bool overlayDisabled_ = loadOverlayDisabled();
    OverlayMode overlay_;
    Curtain curtain_;
    Autostart autostart_;
    HdrState fastPrev_ = HdrState::Unavailable;
    unsigned fastPolls_ = 0;
    unsigned fastTicks_ = 0;
    bool iconAdded_ = false;
    bool busy_ = false;
    bool switching_ = false;
    bool exiting_ = false;
    bool reverted_ = false;
    bool endingSession_ = false;
    unsigned failures_ = 0;
    unsigned settlePolls_ = 0;
    ULONGLONG retryAfter_ = 0;
    EdgeSyncStatus edgeStatus_{};
    EdgeSyncStatus edgeResult_{};
    bool edgeError_ = false, edgeResultError_ = false;
    std::wstring error_, workerError_;
    std::thread worker_;

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_NCCREATE) {
            const auto creation = reinterpret_cast<CREATESTRUCTW*>(lp);
            auto* tray = static_cast<Tray*>(creation->lpCreateParams);
            tray->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(tray));
        }
        auto* tray = reinterpret_cast<Tray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        return tray ? tray->onMessage(message, wp, lp) : DefWindowProcW(hwnd, message, wp, lp);
    }

    NOTIFYICONDATAW data() const {
        NOTIFYICONDATAW info{};
        info.cbSize = sizeof(info);
        info.hWnd = hwnd_;
        info.uID = trayId;
        return info;
    }

    void tooltip(NOTIFYICONDATAW& info) const {
        const wchar_t* status = L"Checking DWM";
        if (hdr_ == HdrState::Unavailable) status = L"HDR status unavailable";
        else if (hdr_ == HdrState::Inactive) status = desired_ == Mode::Srgb ? L"HDR inactive" : L"HDR off · gamma held";
        else if (switching_) status = L"Applying gamma";
        else if (!error_.empty()) status = failures_ >= automaticFailures ? L"Gamma change failed" : L"DWM verification failed";
        else if (index(current_.mode) < selectableCount) status = modes[index(current_.mode)];
        else if (current_.mode == Mode::LegacyGamma26) status = L"Legacy gamma active";
        else status = L"Unsupported DWM build";
        const wchar_t* edge = L"";
        if (hdr_ == HdrState::Active) {
            if (edgeError_ || edgeStatus_.skipped) edge = L" | Edge sync incomplete";
            else if (edgeStatus_.synced) edge = L" | Edge synced";
            else if (edgeStatus_.waiting) edge = L" | Waiting for Edge GPU";
        }
        swprintf_s(info.szTip, L"%ls · %ls%ls", title, status, edge);
    }

    bool addIcon() {
        if (iconAdded_) return true;
        auto info = data();
        info.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        info.uCallbackMessage = iconMessage;
        info.hIcon = icon_;
        tooltip(info);
        if (!Shell_NotifyIconW(NIM_ADD, &info)) {
            trace(std::wstring(L"tray icon not added (") + hexCode(GetLastError()) + L")");
            return false;
        }
        iconAdded_ = true;
        info.uVersion = NOTIFYICON_VERSION_4;
        if (!Shell_NotifyIconW(NIM_SETVERSION, &info))
            trace(std::wstring(L"tray icon version not set (") + hexCode(GetLastError()) + L")");
        return true;
    }

    void updateTooltip() {
        if (!iconAdded_) {
            if (addIcon()) trace(L"tray icon added");
            return;
        }
        auto info = data();
        info.uFlags = NIF_TIP | NIF_SHOWTIP;
        tooltip(info);
        Shell_NotifyIconW(NIM_MODIFY, &info);
    }

    // A display change makes HDR detection flap for a moment, so the state that drives
    // the shaders only follows a reading that stayed stable over several polls.
    void refreshHdr() {
        const auto state = detectHdr();
        if (hdr_ != state) {
            hdr_ = state;
            settlePolls_ = 0;
            updateTooltip();
            return;
        }
        if (settled_ == state) return;
        if (++settlePolls_ < settlePolls) return;
        settlePolls_ = 0;
        settled_ = state;
        updateTooltip();
    }

    bool refresh() {
        try {
            current_ = patcher_.inspect();
            error_.clear();
            if (current_.mode == Mode::Unknown)
                error_ = L"DWM shaders do not match a supported gamma mode.";
        } catch (const Failure& error) {
            current_ = {};
            error_ = errorText(error);
        } catch (...) {
            current_ = {};
            error_ = L"Could not read DWM state.";
        }
        if (!error_.empty()) trace(std::wstring(L"state unavailable: ") + error_);
        return error_.empty();
    }

    Mode target() const {
        if (settled_ == HdrState::Inactive) return Mode::Srgb;
        if (settled_ == HdrState::Active) return desired_;
        return current_.mode;
    }

    void menu(POINT where) {
        refreshHdr();
        const bool usable = !busy_ && current_.mode != Mode::Unknown;
        if (usable && currentDwm(patcher_.session) != current_.pid) { refresh(); updateTooltip(); }
        HMENU popup = CreatePopupMenu();
        if (!popup) return;
        AppendMenuW(popup, MF_STRING | MF_GRAYED, 0, versionText);
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        UINT flags = MF_STRING;
        if (!usable) flags |= MF_GRAYED;
        for (UINT i = 0; i < selectableCount; ++i) AppendMenuW(popup, flags, firstMode + i, modes[i]);
        if (index(desired_) < selectableCount)
            CheckMenuRadioItem(popup, firstMode, firstMode + selectableCount - 1,
                               firstMode + index(desired_), MF_BYCOMMAND);
        if (hdr_ == HdrState::Inactive && desired_ != Mode::Srgb) {
            AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(popup, MF_STRING | MF_GRAYED, 0, L"HDR is off: the choice is applied when HDR returns");
        } else if (!error_.empty() || failures_ >= automaticFailures) {
            AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(popup, MF_STRING | MF_GRAYED, 0, busy_ ? L"Updating..." :
                        !error_.empty() ? error_.c_str() : L"Automatic retry paused");
        }
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(popup, MF_STRING | (overlayDisabled_ ? MF_CHECKED : 0),
                    overlayCommand, L"Disable overlay planes (no flicker, more power)");
        AppendMenuW(popup, MF_STRING | (autostart_.enabled() ? MF_CHECKED : 0),
                    autostartCommand, L"Start with Windows");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(popup, MF_STRING, exitCommand, L"Exit");
        SetForegroundWindow(hwnd_);
        auto command = TrackPopupMenuEx(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                        where.x, where.y, hwnd_, nullptr);
        DestroyMenu(popup);
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        if (command) PostMessageW(hwnd_, WM_COMMAND, command, 0);
    }

    // The DWM restart that makes new shaders take effect takes about a second, and the
    // panel can already be lit when it starts. Covering that second keeps one display
    // switch reading as one blank instead of two.
    void showCurtain() {
        if (exiting_) return;
        if (!SetTimer(hwnd_, curtainTimer, curtainLimit, nullptr)) return;
        if (curtain_.visible()) return;
        curtain_.show();
        trace(L"curtain shown");
    }

    void hideCurtain() {
        KillTimer(hwnd_, curtainTimer);
        if (!curtain_.visible()) return;
        curtain_.hide();
        trace(L"curtain hidden");
    }

    // A display change notification can arrive before the new HDR reading is readable, so
    // the curtain is only raised here when a restart is sure to follow; otherwise the
    // evaluation a few milliseconds later raises it.
    void curtainForDisplayChange() {
        if (current_.mode == Mode::Srgb && desired_ == Mode::Srgb && !overlayPending()) return;
        const auto state = detectHdr();
        if (state == HdrState::Unavailable || state == settled_) return;
        showCurtain();
    }

    void startWork(Mode mode, bool changeDwm, bool automatic, bool forceRestart = false) {
        if (busy_) return;
        if (changeDwm) showCurtain();
        const auto before = current_;
        busy_ = true;
        switching_ = changeDwm;
        workerError_.clear();
        if (changeDwm) updateTooltip();
        try {
            worker_ = std::thread([this, mode, before, changeDwm, automatic, forceRestart] {
                result_ = before;
                edgeResult_ = {};
                edgeResultError_ = false;
                if (changeDwm) {
                    // Refuse to add gamma where no HDR composition exists.
                    const Mode requested = mode != Mode::Srgb && detectHdr() != HdrState::Active
                                         ? Mode::Srgb : mode;
                    try {
                        // The registry value only takes effect when DWM starts, so it has to
                        // be written before the restart that set() performs.
                        if (requested == Mode::Srgb || !overlayDisabled_) overlay_.restore();
                        else overlay_.ensureDisabled();
                        result_ = patcher_.set(requested, forceRestart);
                    } catch (const Failure& error) {
                        workerError_ = errorText(error);
                        if (requested != Mode::Srgb) overlay_.restore();
                    } catch (...) {
                        workerError_ = L"Could not apply the gamma mode.";
                        if (requested != Mode::Srgb) overlay_.restore();
                    }
                }
                if (workerError_.empty()) {
                    try {
                        edgeResult_ = edge_.sync(detectHdr() == HdrState::Active ? result_.mode : Mode::Srgb);
                    } catch (...) {
                        edgeResultError_ = true;
                    }
                }
                PostMessageW(hwnd_, doneMessage, 0, 0);
                (void)automatic;
            });
        } catch (...) {
            busy_ = switching_ = false;
            updateTooltip();
            hideCurtain();
            if (changeDwm) MessageBoxW(nullptr, L"Could not start the gamma change.", title, MB_OK | MB_ICONERROR);
        }
    }

    // The overlay setting is read when DWM starts, so changing it while the replaced
    // shaders are live means restarting DWM as well. evaluate() notices the mismatch
    // between the setting and the planes and performs that restart.
    void toggleOverlay() {
        overlayDisabled_ = !overlayDisabled_;
        saveOverlayDisabled(overlayDisabled_);
        failures_ = 0;
        retryAfter_ = 0;
        updateTooltip();
        evaluate();
    }

    void toggleAutostart() {
        const bool wanted = !autostart_.enabled();
        if (!(wanted ? autostart_.enable() : autostart_.disable())) {
            MessageBoxW(nullptr, L"Windows did not accept the logon task.", title,
                        MB_OK | MB_ICONWARNING);
            return;
        }
        if (!wanted) return;
        wchar_t module[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, module, MAX_PATH) &&
            fileIntegrityLevel(module) == SECURITY_MANDATORY_LOW_RID)
            MessageBoxW(nullptr,
                        L"Start with Windows is on, but this copy lives in a folder that carries a "
                        L"low integrity label.\n\n"
                        L"Windows applies that label to the login task, so the tray would start "
                        L"without the rights it needs and would neither patch DWM nor show its "
                        L"icon.\n\n"
                        L"Move the program to an ordinary folder such as "
                        L"C:\\Program Files\\Fuck-sRGB, run it there, and turn this option on "
                        L"again.",
                        title, MB_OK | MB_ICONWARNING);
    }

    void select(Mode mode) {
        if (index(mode) >= selectableCount) return;
        refreshHdr();
        desired_ = mode;
        saveDesired(mode);
        failures_ = 0;
        retryAfter_ = 0;
        updateTooltip();
        if (current_.mode == Mode::Unknown) refresh();
        if (settled_ != HdrState::Active || mode == current_.mode) return;
        startWork(mode, true, false);
    }

    // Every exit path has to leave the native shaders behind: DWM keeps the replaced
    // ones for the rest of the session, and with HDR off they are plainly wrong.
    void revertForExit() noexcept {
        if (endingSession_ || reverted_) return;
        reverted_ = true;
        Current state{};
        try {
            state = patcher_.inspect();
        } catch (...) {
            overlay_.restore();
            return;
        }
        overlay_.restore();
        if (index(state.mode) >= selectableCount || state.mode == Mode::Srgb) return;
        try {
            patcher_.set(Mode::Srgb);
        } catch (const Failure& error) {
            MessageBoxW(nullptr, (L"Native gamma was not restored.\n" + errorText(error)).c_str(),
                        title, MB_OK | MB_ICONWARNING);
        } catch (...) {
        }
    }

    void requestExit() {
        if (busy_ && worker_.joinable()) {
            worker_.join();
            busy_ = switching_ = false;
        }
        exiting_ = true;
        hideCurtain();
        revertForExit();
        DestroyWindow(hwnd_);
    }

    // DWM only reads the overlay setting when it starts, so the user's choice and the
    // live planes can disagree until the next restart.
    bool overlayPending() const {
        const bool wanted = overlayDisabled_ && current_.mode != Mode::Srgb &&
                            index(current_.mode) < selectableCount;
        return wanted != overlay_.active();
    }

    void evaluate() {
        evaluateWork();
        // Nothing was scheduled, so the curtain raised for this display change is not needed.
        if (!busy_) hideCurtain();
    }

    void evaluateWork() {
        if (exiting_ || busy_) return;
        if (currentDwm(patcher_.session) != current_.pid) { refresh(); updateTooltip(); }
        if (current_.mode == Mode::Srgb && overlay_.active()) overlay_.restore();
        if (index(current_.mode) >= selectableCount) {
            startWork(current_.mode, false, false);
            return;
        }
        if (overlayPending()) {
            if (failures_ >= automaticFailures || GetTickCount64() < retryAfter_) return;
            startWork(current_.mode, true, true, true);
            return;
        }
        const Mode want = target();
        if (want == current_.mode) {
            startWork(current_.mode, false, false);
            return;
        }
        if (failures_ >= automaticFailures || GetTickCount64() < retryAfter_) return;
        startWork(want, true, true);
    }

    void tick() {
        if (!iconAdded_) updateTooltip();
        refreshHdr();
        evaluate();
    }

    // An HDR switch already blanks the display while the new mode is applied. Watching the
    // reading at 40 ms after the display change lets the DWM restart the new gamma needs
    // happen while the display is still switching, instead of as a second visible flash up
    // to two seconds later.
    void beginSettle() {
        fastPrev_ = HdrState::Unavailable;
        fastPolls_ = 0;
        fastTicks_ = 0;
        SetTimer(hwnd_, fastTimer, fastInterval, nullptr);
        fastStep();
    }

    void endSettle() {
        KillTimer(hwnd_, fastTimer);
    }

    void fastStep() {
        if (exiting_) {
            endSettle();
            return;
        }
        const auto state = detectHdr();
        ++fastTicks_;
        if (state != HdrState::Unavailable && state != fastPrev_) {
            fastPrev_ = state;
            fastPolls_ = 1;
        } else if (state != HdrState::Unavailable) {
            ++fastPolls_;
        }
        if (fastTicks_ < fastLimit && (state == HdrState::Unavailable || fastPolls_ < fastSettled))
            return;
        endSettle();
        if (state == HdrState::Unavailable) return;
        const bool changed = state != settled_;
        hdr_ = state;
        settled_ = state;
        settlePolls_ = 0;
        updateTooltip();
        if (changed) evaluate();
    }

    LRESULT onMessage(UINT message, WPARAM wp, LPARAM lp) {
        if (message == taskbarCreated_ && taskbarCreated_) {
            // Explorer restarted and took the icon it hosted with it, while this process and
            // its window kept running. The new taskbar broadcasts the registered message but
            // has an empty icon table, so drop the stale flag before adding the icon again;
            // the timer keeps retrying while a taskbar that is still starting refuses it.
            iconAdded_ = false;
            trace(L"taskbar restarted");
            if (addIcon()) trace(L"tray icon added");
            return 0;
        }
        switch (message) {
        case iconMessage:
            if (LOWORD(lp) == WM_CONTEXTMENU && HIWORD(lp) == trayId) {
                POINT where{GET_X_LPARAM(wp), GET_Y_LPARAM(wp)};
                menu(where);
            }
            return 0;
        case WM_COMMAND: {
            const auto command = LOWORD(wp);
            if (command >= firstMode && command < firstMode + selectableCount)
                select(static_cast<Mode>(command - firstMode));
            else if (command == overlayCommand)
                toggleOverlay();
            else if (command == autostartCommand)
                toggleAutostart();
            else if (command == exitCommand)
                requestExit();
            return 0;
        }
        case doneMessage: {
            if (!worker_.joinable()) return 0;
            worker_.join();
            hideCurtain();
            const bool changed = switching_;
            busy_ = switching_ = false;
            edgeStatus_ = edgeResult_;
            edgeError_ = edgeResultError_;
            if (workerError_.empty()) {
                if (changed) {
                    current_ = result_;
                    if (current_.mode != Mode::Unknown) error_.clear();
                    retryAfter_ = GetTickCount64() + successGuard;
                }
                failures_ = 0;
                if (changed && index(current_.mode) < modeCount)
                    trace(std::wstring(L"mode ") + modes[index(current_.mode)] + L" on DWM " +
                          std::to_wstring(current_.pid));
                updateTooltip();
            } else {
                if (changed) ++failures_;
                retryAfter_ = GetTickCount64() + settleRetry * 3;
                refresh();
                updateTooltip();
                trace(std::wstring(L"change failed: ") + workerError_);
                if (!changed || failures_ == 1) {
                    if (!changed) ; // Edge-only work failing stays silent
                    else MessageBoxW(nullptr, workerError_.c_str(), title, MB_OK | MB_ICONERROR);
                }
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == fastTimer) fastStep();
            else if (wp == curtainTimer) hideCurtain();
            else tick();
            return 0;
        case WM_DISPLAYCHANGE:
            curtainForDisplayChange();
            beginSettle();
            return 0;
        case WM_QUERYENDSESSION:
            endingSession_ = true;
            return TRUE;
        case WM_ENDSESSION:
            if (wp) endingSession_ = true;
            return 0;
        case WM_CLOSE:
            requestExit();
            return 0;
        case WM_DESTROY: {
            KillTimer(hwnd_, 1);
            hideCurtain();
            curtain_.destroy();
            revertForExit();
            auto info = data();
            Shell_NotifyIconW(NIM_DELETE, &info);
            PostQuitMessage(0);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd_, message, wp, lp);
        }
    }
};

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t module[MAX_PATH]{};
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    trace(std::wstring(L"start ") + module);
    trace(tokenContext());
    if (currentIntegrityLevel() == SECURITY_MANDATORY_LOW_RID) {
        trace(L"low integrity start, the logon task cannot patch DWM");
        MessageBoxW(nullptr,
                    L"Fuck sRGB started with low integrity, so it cannot patch DWM or add its "
                    L"tray icon.\n\n"
                    L"Windows applies the integrity label of the executable file to a login task. "
                    L"This copy lives in a folder that carries a low label, which is common for "
                    L"folders managed by a sandbox.\n\n"
                    L"Move the program to an ordinary folder such as "
                    L"C:\\Program Files\\Fuck-sRGB, run it there, and turn Start with Windows on "
                    L"again.",
                    title, MB_OK | MB_ICONERROR);
        return 1;
    }
    try {
        Handle singleton(CreateMutexW(nullptr, FALSE, L"Local\\Codex.SdrGamma.Tray.1"));
        if (!singleton.value) fail(L"Create tray instance lock");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            trace(L"already running");
            return 0;
        }
        Tray tray(instance);
        return tray.run(instance);
    } catch (const Failure& error) {
        trace(std::wstring(L"failed: ") + error.operation + L" (" + hexCode(error.code) + L")");
        MessageBoxW(nullptr, errorText(error).c_str(), title, MB_OK | MB_ICONERROR);
    } catch (...) {
        trace(L"failed: unexpected error");
        MessageBoxW(nullptr, L"Could not start the tray application.", title, MB_OK | MB_ICONERROR);
    }
    return 1;
}