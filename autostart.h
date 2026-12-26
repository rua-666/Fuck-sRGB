#pragma once

#include <taskschd.h>

// The shader patch only works from an elevated process, and a Run key entry would raise a
// UAC prompt on every sign-in. A logon task with the highest run level starts the tray
// silently instead, and switching the option off removes that task again.

class Autostart {
public:
    static constexpr const wchar_t* taskName = L"Fuck-sRGB";

    bool enabled() const noexcept {
        DWORD flag = 0;
        return readDword(enabledValue, flag) && flag == 1;
    }

    bool registered() const noexcept { return exists(); }

    // Re-registers the task when the executable moved, so a rebuilt or relocated copy is
    // the one that starts with the desktop.
    void adopt() noexcept {
        if (!enabled()) return;
        const std::wstring exe = imagePath();
        if (exe.empty()) return;
        std::wstring stored;
        if (readText(pathValue, stored) && stored == exe && exists()) return;
        if (registerTask(exe)) writeText(pathValue, exe);
    }

    bool enable() noexcept {
        const std::wstring exe = imagePath();
        if (exe.empty() || !registerTask(exe)) return false;
        writeText(pathValue, exe);
        writeDword(enabledValue, 1);
        return true;
    }

    bool disable() noexcept {
        removeTask();
        writeDword(enabledValue, 0);
        return !exists();
    }

private:
    static constexpr const wchar_t* key = L"Software\\Fuck-sRGB";
    static constexpr const wchar_t* enabledValue = L"StartWithWindows";
    static constexpr const wchar_t* pathValue = L"StartWithWindowsPath";

    template <typename T>
    struct Com {
        T* value{};
        Com() = default;
        Com(const Com&) = delete;
        Com& operator=(const Com&) = delete;
        ~Com() { reset(); }
        void reset() noexcept {
            if (value) value->Release();
            value = nullptr;
        }
        T** out() { return &value; }
        T* operator->() const { return value; }
    };

    struct Bstr {
        BSTR value{};
        explicit Bstr(const wchar_t* text) : value(SysAllocString(text)) {}
        Bstr(const Bstr&) = delete;
        Bstr& operator=(const Bstr&) = delete;
        ~Bstr() { SysFreeString(value); }
        operator BSTR() const { return value; }
    };

    class Scheduler {
    public:
        Scheduler() {
            const HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            owns_ = SUCCEEDED(status);
            if (FAILED(status) && status != RPC_E_CHANGED_MODE) return;
            VARIANT empty;
            VariantInit(&empty);
            if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_ITaskService,
                                        reinterpret_cast<void**>(service_.out()))))
                return;
            connected_ = SUCCEEDED(service_->Connect(empty, empty, empty, empty));
        }
        ~Scheduler() {
            service_.reset();
            if (owns_) CoUninitialize();
        }
        Scheduler(const Scheduler&) = delete;
        Scheduler& operator=(const Scheduler&) = delete;
        ITaskService* service() const { return connected_ ? service_.value : nullptr; }

    private:
        bool owns_{};
        bool connected_{};
        Com<ITaskService> service_;
    };

    static std::wstring imagePath() {
        std::wstring path(MAX_PATH, L'\0');
        for (;;) {
            const DWORD written = GetModuleFileNameW(nullptr, path.data(),
                                                     static_cast<DWORD>(path.size()));
            if (!written) return {};
            if (written < path.size()) {
                path.resize(written);
                return path;
            }
            if (path.size() >= 32768) return {};
            path.resize(path.size() * 2);
        }
    }

    static bool registerTask(const std::wstring& exe) noexcept {
        Scheduler scheduler;
        if (!scheduler.service()) return false;
        Bstr root(L"\\");
        Com<ITaskFolder> folder;
        if (FAILED(scheduler.service()->GetFolder(root, folder.out()))) return false;

        Com<ITaskDefinition> definition;
        if (FAILED(scheduler.service()->NewTask(0, definition.out()))) return false;

        Com<ITaskSettings> settings;
        if (FAILED(definition->get_Settings(settings.out()))) return false;
        settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        settings->put_StartWhenAvailable(VARIANT_TRUE);
        settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        settings->put_ExecutionTimeLimit(Bstr(L"PT0S"));
        settings->put_Enabled(VARIANT_TRUE);

        Com<IPrincipal> principal;
        if (FAILED(definition->get_Principal(principal.out()))) return false;
        principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
        principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST);

        Com<ITriggerCollection> triggers;
        Com<ITrigger> trigger;
        if (FAILED(definition->get_Triggers(triggers.out()))) return false;
        if (FAILED(triggers->Create(TASK_TRIGGER_LOGON, trigger.out()))) return false;
        trigger->put_Enabled(VARIANT_TRUE);
        Com<ILogonTrigger> logon;
        if (SUCCEEDED(trigger->QueryInterface(IID_ILogonTrigger, reinterpret_cast<void**>(logon.out())))) {
            wchar_t domain[256]{}, user[256]{};
            GetEnvironmentVariableW(L"USERDOMAIN", domain, ARRAYSIZE(domain));
            GetEnvironmentVariableW(L"USERNAME", user, ARRAYSIZE(user));
            const std::wstring fullUser = (domain[0] && user[0])
                ? (std::wstring(domain) + L"\\" + user)
                : std::wstring(user);
            if (!fullUser.empty()) logon->put_UserId(Bstr(fullUser.c_str()));
        }

        Com<IActionCollection> actions;
        Com<IAction> action;
        Com<IExecAction> exec;
        if (FAILED(definition->get_Actions(actions.out()))) return false;
        if (FAILED(actions->Create(TASK_ACTION_EXEC, action.out()))) return false;
        if (FAILED(action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(exec.out()))))
            return false;
        Bstr command(exe.c_str());
        if (!command.value || FAILED(exec->put_Path(command))) return false;
        const auto slash = exe.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            const std::wstring dir = exe.substr(0, slash);
            Bstr workDir(dir.c_str());
            if (workDir.value) exec->put_WorkingDirectory(workDir);
        }

        Com<IRegisteredTask> task;
        Bstr name(taskName);
        VARIANT empty;
        VariantInit(&empty);
        return !name.value ? false
             : SUCCEEDED(folder->RegisterTaskDefinition(name, definition.value,
                                                        TASK_CREATE_OR_UPDATE, empty, empty,
                                                        TASK_LOGON_INTERACTIVE_TOKEN, empty,
                                                        task.out()));
    }

    static bool exists() noexcept {
        Scheduler scheduler;
        if (!scheduler.service()) return false;
        Bstr root(L"\\");
        Com<ITaskFolder> folder;
        if (FAILED(scheduler.service()->GetFolder(root, folder.out()))) return false;
        Com<IRegisteredTask> task;
        Bstr name(taskName);
        return name.value && SUCCEEDED(folder->GetTask(name, task.out()));
    }

    static void removeTask() noexcept {
        Scheduler scheduler;
        if (!scheduler.service()) return;
        Bstr root(L"\\");
        Com<ITaskFolder> folder;
        if (FAILED(scheduler.service()->GetFolder(root, folder.out()))) return;
        Bstr name(taskName);
        if (name.value) folder->DeleteTask(name, 0);
    }

    static bool readDword(const wchar_t* name, DWORD& value) noexcept {
        HKEY handle{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE, &handle) != ERROR_SUCCESS)
            return false;
        DWORD type = 0, size = sizeof(DWORD), data = 0;
        const LONG status = RegQueryValueExW(handle, name, nullptr, &type,
                                             reinterpret_cast<BYTE*>(&data), &size);
        RegCloseKey(handle);
        if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(DWORD)) return false;
        value = data;
        return true;
    }

    static void writeDword(const wchar_t* name, DWORD value) noexcept {
        HKEY handle{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                            &handle, nullptr) != ERROR_SUCCESS)
            return;
        RegSetValueExW(handle, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                       sizeof(value));
        RegCloseKey(handle);
    }

    static bool readText(const wchar_t* name, std::wstring& value) noexcept {
        HKEY handle{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE, &handle) != ERROR_SUCCESS)
            return false;
        DWORD type = 0, size = 0;
        LONG status = RegQueryValueExW(handle, name, nullptr, &type, nullptr, &size);
        if (status != ERROR_SUCCESS || type != REG_SZ || size < sizeof(wchar_t) ||
            size > 65536) {
            RegCloseKey(handle);
            return false;
        }
        std::wstring text(size / sizeof(wchar_t), L'\0');
        status = RegQueryValueExW(handle, name, nullptr, &type,
                                  reinterpret_cast<BYTE*>(text.data()), &size);
        RegCloseKey(handle);
        if (status != ERROR_SUCCESS) return false;
        text.resize(wcslen(text.c_str()));
        value = text;
        return true;
    }

    static void writeText(const wchar_t* name, const std::wstring& value) noexcept {
        HKEY handle{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                            &handle, nullptr) != ERROR_SUCCESS)
            return;
        RegSetValueExW(handle, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(handle);
    }
};
