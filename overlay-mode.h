#pragma once

// DWM promotes eligible windows to hardware overlay planes (multiplane overlay /
// independent flip) whenever it can. Those planes are scanned out directly and never
// run the SDR composition shader this tool rewrites, so a promoted window keeps the
// untouched sRGB curve while a composed window shows the replacement gamma. Switching
// focus then flips a window between both paths, which looks like the gamma jumping for
// a frame. OverlayTestMode=5 keeps everything on the composed path while the native
// shaders are replaced, and the previous value is put back as soon as they are not.

class OverlayMode {
public:
    static constexpr DWORD disabled = 5;
    bool active() const noexcept { return written_; }

    void ensureDisabled() {
        if (!written_ && !adopt()) {
            DWORD value = 0;
            had_ = read(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, value);
            previous_ = had_ ? value : 0;
            written_ = true;
            try {
                write(HKEY_CURRENT_USER, backupKey, hadValue, had_ ? 1u : 0u);
                if (had_) write(HKEY_CURRENT_USER, backupKey, previousValue, previous_);
                write(HKEY_CURRENT_USER, backupKey, markerValue, 1);
            } catch (...) {
                // The backup only helps a crashed run; carry on without it.
            }
        }
        DWORD value = 0;
        if (!read(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, value) || value != disabled)
            write(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, disabled);
    }

    void restore() noexcept {
        if (!written_ && !adopt()) return;
        try {
            if (had_) write(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, previous_);
            else remove(HKEY_LOCAL_MACHINE, dwmKey, dwmValue);
        } catch (...) {
            return;
        }
        written_ = false;
        try { write(HKEY_CURRENT_USER, backupKey, markerValue, 0); } catch (...) {}
    }

private:
    static constexpr const wchar_t* dwmKey = L"SOFTWARE\\Microsoft\\Windows\\Dwm";
    static constexpr const wchar_t* dwmValue = L"OverlayTestMode";
    static constexpr const wchar_t* backupKey = L"Software\\Fuck-sRGB";
    static constexpr const wchar_t* hadValue = L"OverlayTestModeWasSet";
    static constexpr const wchar_t* previousValue = L"OverlayTestModeOriginal";
    static constexpr const wchar_t* markerValue = L"OverlayTestModeManaged";

    bool written_{};
    bool had_{};
    DWORD previous_{};

    static bool read(HKEY root, const wchar_t* path, const wchar_t* name, DWORD& value) {
        HKEY key{};
        if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
        DWORD type = 0, size = sizeof(DWORD), data = 0;
        const LONG status = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&data), &size);
        RegCloseKey(key);
        if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(DWORD)) return false;
        value = data;
        return true;
    }

    static void write(HKEY root, const wchar_t* path, const wchar_t* name, DWORD value) {
        HKEY key{};
        if (RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
            fail(L"Open the DWM registry key");
        const LONG status = RegSetValueExW(key, name, 0, REG_DWORD,
                                           reinterpret_cast<const BYTE*>(&value), sizeof(value));
        RegCloseKey(key);
        if (status != ERROR_SUCCESS) fail(L"Write the DWM overlay setting", static_cast<DWORD>(status));
    }

    static void remove(HKEY root, const wchar_t* path, const wchar_t* name) {
        HKEY key{};
        if (RegOpenKeyExW(root, path, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return;
        RegDeleteValueW(key, name);
        RegCloseKey(key);
    }

    // Continues a run that left the overlay planes disabled, so the original value is
    // still restorable instead of being lost with that process.
    bool adopt() {
        DWORD managed = 0;
        if (!read(HKEY_CURRENT_USER, backupKey, markerValue, managed) || managed != 1) return false;
        DWORD had = 0;
        read(HKEY_CURRENT_USER, backupKey, hadValue, had);
        had_ = had != 0;
        previous_ = 0;
        if (had_) read(HKEY_CURRENT_USER, backupKey, previousValue, previous_);
        written_ = true;
        return true;
    }
};
