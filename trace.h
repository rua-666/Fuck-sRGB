#pragma once

// The tray can be started by Task Scheduler at logon, where a message box in a corner tells
// nobody what went wrong, so rare events are also appended to a UTF-8 log beside the user's
// profile (%LOCALAPPDATA%\\Fuck-sRGB\\tray.log). If that folder is not writable the log
// falls back to the folder holding the executable.
inline std::wstring hexCode(DWORD code) noexcept {
    wchar_t text[16];
    swprintf_s(text, L"0x%08lX", code);
    return text;
}

inline std::string narrow(const wchar_t* text) noexcept {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(static_cast<std::size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    return out;
}

inline HANDLE appendLog(const std::wstring& folder) noexcept {
    CreateDirectoryW(folder.c_str(), nullptr);
    const std::wstring path = folder + L"\\tray.log";
    return CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}

inline void trace(const wchar_t* text) noexcept {
    std::wstring folders;
    wchar_t base[MAX_PATH];
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (length && length < MAX_PATH) folders = std::wstring(base) + L"\\Fuck-sRGB";
    wchar_t module[MAX_PATH];
    if (GetModuleFileNameW(nullptr, module, MAX_PATH)) {
        std::wstring own(module);
        const auto slash = own.find_last_of(L"\\");
        if (slash != std::wstring::npos) {
            if (!folders.empty()) folders += L"|";
            folders += own.substr(0, slash);
        }
    }
    if (folders.empty()) return;

    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t line[1600];
    const int count = swprintf_s(line, L"%04u-%02u-%02u %02u:%02u:%02u %ls\r\n", now.wYear,
                                 now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, text);
    if (count <= 0) return;
    const std::string bytes = narrow(line);
    if (bytes.empty()) return;

    std::size_t start = 0;
    while (start <= folders.size()) {
        auto end = folders.find(L'|', start);
        const std::wstring folder = folders.substr(start, end == std::wstring::npos
                                                              ? std::wstring::npos
                                                              : end - start);
        const HANDLE file = appendLog(folder);
        if (file != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER size{};
            const bool empty = GetFileSizeEx(file, &size) && size.QuadPart == 0;
            DWORD written = 0;
            if (empty) WriteFile(file, "\xEF\xBB\xBF", 3, &written, nullptr);
            WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
            CloseHandle(file);
            return;
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
}

// The tray also logs the security context it was started with: a logon task is expected to
// hand over an elevated token, and a silent fall back to the standard user is otherwise
// nearly impossible to spot from the log alone.
inline std::wstring tokenContext() noexcept {
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return L"token unavailable (" + hexCode(GetLastError()) + L")";
    }
    DWORD size = 0;
    DWORD returned = 0;
    DWORD level = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    std::vector<BYTE> buffer(size ? size : sizeof(DWORD));
    if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(),
                            static_cast<DWORD>(buffer.size()), &returned)) {
        auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data());
        level = *GetSidSubAuthority(label->Label.Sid,
                                    *GetSidSubAuthorityCount(label->Label.Sid) - 1);
    }
    DWORD session = 0;
    GetTokenInformation(token, TokenSessionId, &session, sizeof(session), &returned);
    BOOL elevated = FALSE;
    GetTokenInformation(token, TokenElevation, &elevated, sizeof(elevated), &returned);
    DWORD restricted = 0;
    if (!GetTokenInformation(token, TokenRestrictedSids, nullptr, 0, &size) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        std::vector<BYTE> groups(size);
        if (GetTokenInformation(token, TokenRestrictedSids, groups.data(), size, &returned))
            restricted = reinterpret_cast<TOKEN_GROUPS*>(groups.data())->GroupCount;
    }
    bool holdsDebug = false;
    if (!GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        std::vector<BYTE> privileges(size);
        if (GetTokenInformation(token, TokenPrivileges, privileges.data(), size, &returned)) {
            LUID debug{};
            if (LookupPrivilegeValueW(nullptr, L"SeDebugPrivilege", &debug)) {
                auto* list = reinterpret_cast<TOKEN_PRIVILEGES*>(privileges.data());
                for (DWORD i = 0; i < list->PrivilegeCount; ++i) {
                    if (list->Privileges[i].Luid.LowPart == debug.LowPart &&
                        list->Privileges[i].Luid.HighPart == debug.HighPart)
                        holdsDebug = true;
                }
            }
        }
    }
    CloseHandle(token);
    wchar_t text[192];
    swprintf_s(text, L"context integrity=%ls session=%lu elevated=%d debug=%ls restricted=%lu",
               level == SECURITY_MANDATORY_HIGH_RID ? L"high"
               : level == SECURITY_MANDATORY_MEDIUM_RID ? L"medium"
               : level == SECURITY_MANDATORY_SYSTEM_RID ? L"system"
               : level == SECURITY_MANDATORY_LOW_RID ? L"low" : L"other",
               static_cast<unsigned long>(session), elevated ? 1 : 0,
               holdsDebug ? L"yes" : L"no", static_cast<unsigned long>(restricted));
    return text;
}

inline void trace(const std::wstring& text) noexcept { trace(text.c_str()); }
