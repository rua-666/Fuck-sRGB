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

    // Reads the live setting instead of a flag kept in this process: DWM only reads it
    // when it starts, so the two can disagree until the restart happens.
    bool active() const noexcept {
        DWORD value = 0;
        return read(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, value) && value == disabled;
    }

    void ensureDisabled() {
        if (!written_) {
            bool had = false;
            DWORD previous = 0;
            // The first run that ever touched this setting owns the record. Re-reading
            // the live value after a restore would see the disabling value written by
            // this tool, record it as the original, and then put it back on exit, which
            // left the overlay planes disabled for good.
            if (!loadRecord(had, previous)) {
                DWORD value = 0;
                had = read(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, value);
                previous = had ? value : 0;
                try {
                    // Recorded before the live value is touched, so a crash here still
                    // leaves the original restorable.
                    saveRecord(had, previous);
                } catch (...) {
                    // The record only helps a crashed run; carry on without it.
                }
            }
            had_ = had;
            previous_ = previous;
            written_ = true;
        }
        DWORD value = 0;
        if (!read(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, value) || value != disabled)
            write(HKEY_LOCAL_MACHINE, dwmKey, dwmValue, disabled);
        try { write(HKEY_CURRENT_USER, backupKey, markerValue, 1); } catch (...) {}
    }

    void restore() noexcept {
        if (!written_) {
            bool had = false;
            DWORD previous = 0;
            if (!loadRecord(had, previous)) return;
            had_ = had;
            previous_ = previous;
        }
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

    // A record left by an earlier run outlives that run, so the original value stays
    // restorable instead of being lost with the process that recorded it.
    static bool loadRecord(bool& had, DWORD& previous) {
        DWORD wasSet = 0;
        if (!read(HKEY_CURRENT_USER, backupKey, hadValue, wasSet)) return false;
        had = wasSet != 0;
        previous = 0;
        if (had) read(HKEY_CURRENT_USER, backupKey, previousValue, previous);
        return true;
    }

    static void saveRecord(bool had, DWORD previous) {
        write(HKEY_CURRENT_USER, backupKey, hadValue, had ? 1u : 0u);
        if (had) write(HKEY_CURRENT_USER, backupKey, previousValue, previous);
    }
};
