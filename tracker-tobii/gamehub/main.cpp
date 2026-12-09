#include "settings.hpp"
#include <QCoreApplication>
#include <QLockFile>
#include <QProcess>
#include <iterator>
#include <windows.h>
#include <setupapi.h>
#include <tlhelp32.h>
#include <cstdio>

namespace {
// Stream Engine has no HT1 endpoint until Game Hub starts. Check the
// connected USB device instead of relying on a past installation.
bool tracker6_connected()
{
    const auto devices = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE)
        return false;
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    bool found = false;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &info); ++i)
    {
        wchar_t id[512];
        if (SetupDiGetDeviceInstanceIdW(devices, &info, id, DWORD(std::size(id)), nullptr) &&
            QString::fromWCharArray(id).startsWith("USB\\VID_2104&PID_0410\\", Qt::CaseInsensitive))
        {
            found = true;
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(devices);
    return found;
}

struct hub_process
{
    QString exe;
    HANDLE handle = nullptr;

    explicit hub_process(const QDir& root)
        : exe(root.filePath("TobiiGameHub/current/TobiiGameHub.exe")) {}
    ~hub_process() { if (handle) CloseHandle(handle); }

    QString find(bool restarting)
    {
        DWORD session;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &session))
            return "Cannot identify the current Windows session.";
        const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return "Cannot list Game Hub processes.";
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        DWORD pid = 0;
        for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
        {
            DWORD other;
            if (_wcsicmp(entry.szExeFile, L"TobiiGameHub.exe") != 0 ||
                !ProcessIdToSessionId(entry.th32ProcessID, &other) || session != other)
                continue;
            if (pid)
            {
                CloseHandle(snapshot);
                return "Multiple Game Hub processes are running. Wait for Game Hub to finish starting.";
            }
            pid = entry.th32ProcessID;
        }
        CloseHandle(snapshot);
        if (!pid)
            return {};

        handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | (restarting ? PROCESS_TERMINATE : 0) | SYNCHRONIZE, FALSE, pid);
        wchar_t path[32768];
        DWORD size = DWORD(std::size(path));
        if (!handle || !QueryFullProcessImageNameW(handle, 0, path, &size))
            return "Cannot restart Game Hub. Run Game Hub without administrator privileges and retry.";
        if (QFileInfo(QString::fromWCharArray(path, int(size))) != QFileInfo(exe))
            return "Unexpected Game Hub executable. Refusing to restart it.";
        return {};
    }

    QString launch_or_restart()
    {
        // Closing the window only minimizes Game Hub to the tray. Stop
        // only the process whose path and session we verified above.
        if (handle && WaitForSingleObject(handle, 0) != WAIT_OBJECT_0 &&
            (!TerminateProcess(handle, 0) || WaitForSingleObject(handle, 5000) != WAIT_OBJECT_0))
            return "Settings saved, but Game Hub could not be stopped. Restart it manually.";

        QProcess hub;
        hub.setStandardInputFile(QProcess::nullDevice());
        hub.setStandardOutputFile(QProcess::nullDevice());
        hub.setStandardErrorFile(QProcess::nullDevice());
        hub.setProgram(exe);
        hub.setWorkingDirectory(QFileInfo(exe).absolutePath());
        hub.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
            args->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
            args->startupInfo->wShowWindow = SW_SHOWMINNOACTIVE;
        });
        qint64 pid = 0;
        if (!hub.startDetached(&pid))
            return "Could not launch Game Hub. Please start it manually.";
        // WPF can override the startup show state after creating its window.
        // Keep that window out of the way of the game.
        for (int i = 0; i < 40; ++i)
        {
            HWND window = FindWindowW(nullptr, L"Tobii Game Hub");
            DWORD owner = 0;
            if (window && GetWindowThreadProcessId(window, &owner) && owner == DWORD(pid) &&
                IsWindowVisible(window))
            {
                ShowWindowAsync(window, SW_SHOWMINNOACTIVE);
                break;
            }
            Sleep(100);
        }
        return {};
    }
};

int report(const QString& message)
{
    const auto text = message.toUtf8();
    std::fprintf(stdout, "%s\n", text.constData());
    std::fflush(stdout);
    return 1;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments().mid(1);
    const bool ensure = args == QStringList{"--ensure-running"};
    const bool enable = args == QStringList{"--enable-all"};
    if (!ensure && !enable && args != QStringList{"--disable-all"})
        return 1;
    if (ensure && !tracker6_connected())
        return report("No connected Tobii Tracker 6 found.");

    const QDir root(qEnvironmentVariable("LOCALAPPDATA"));
    const QDir data(root.filePath("TobiiGameHubData"));
    if (!root.isAbsolute() || !data.exists())
        return report("Game Hub data directory is missing.");
    QLockFile lock(data.filePath("opentrack-session.lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock())
        return report("Game Hub settings are busy. Try again in a moment.");

    hub_process hub(root);
    if (auto err = hub.find(!ensure); !err.isEmpty())
        return report(err);
    if (!QFileInfo(hub.exe).isFile())
        return report("Install Tobii Game Hub first.");
    if (ensure && hub.handle)
        return 0;

    // Tracking only requests startup. Only explicit dialog actions write settings.
    if (!ensure)
    {
        gamehub_settings settings(data);
        if (auto error = settings.set_all(enable); !error.isEmpty())
            return report(error);
    }
    if (auto error = hub.launch_or_restart(); !error.isEmpty())
        return report(error);
    return 0;
}
