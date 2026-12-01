#pragma once

// Windows honours the mandatory integrity label of an executable image when Task Scheduler
// starts a logon task: a copy stored in a folder that carries a low label comes up at low
// integrity even though the task asks for the highest privileges. Such a process cannot enable
// SeDebugPrivilege, so it never patches DWM, and Shell_NotifyIcon is refused, so no tray icon
// appears either; the logon task looks broken without saying why. Both the running token and the
// label of the file on disk are needed to catch that case.

#include <aclapi.h>

inline DWORD currentIntegrityLevel() noexcept {
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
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
    CloseHandle(token);
    return level;
}

// Returns the mandatory integrity level of a file, or 0 when it carries no label.
inline DWORD fileIntegrityLevel(const wchar_t* path) noexcept {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, nullptr, nullptr,
                              nullptr, nullptr, &descriptor) != ERROR_SUCCESS)
        return 0;
    DWORD level = 0;
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL sacl = nullptr;
    if (descriptor &&
        GetSecurityDescriptorSacl(descriptor, &present, &sacl, &defaulted) && present && sacl) {
        ACL_SIZE_INFORMATION info{};
        if (GetAclInformation(sacl, &info, sizeof(info), AclSizeInformation)) {
            for (DWORD index = 0; index < info.AceCount && level == 0; ++index) {
                LPVOID raw = nullptr;
                if (!GetAce(sacl, index, &raw) || !raw) continue;
                if (static_cast<ACE_HEADER*>(raw)->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                    continue;
                auto* label = static_cast<SYSTEM_MANDATORY_LABEL_ACE*>(raw);
                PSID sid = reinterpret_cast<PSID>(&label->SidStart);
                if (!IsValidSid(sid)) continue;
                level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
            }
        }
    }
    if (descriptor) LocalFree(descriptor);
    return level;
}
