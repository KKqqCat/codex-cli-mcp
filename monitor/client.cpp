#include "hub.h"
#include <windows.h>
#include <tlhelp32.h>

QString cleanClientName(const QString &name) {
    static const QRegularExpression valid(R"(^\p{L}(?:[ ._-]?[\p{L}\p{Nd}])*\z)");
    if (name.isEmpty() || name.size()>32 || name=="全部来源" || name=="未知来源" ||
        !valid.match(name).hasMatch()) return {};
    return name;
}

QString clientLabel(const QString &name, int pid) {
    const QString label=name.isEmpty() ? QString("未知来源") : name;
    return pid>0 ? label+"  ·  PID "+QString::number(pid) : label;
}

QString clientFromImage(const QString &image) {
    const auto path=QDir::fromNativeSeparators(image).toLower();
    const auto exe=path.section('/',-1);
    if (exe=="antigravity.exe") return "Antigravity";
    if (exe=="cursor.exe") return "Cursor";
    if (exe=="windsurf.exe") return "Windsurf";
    if (exe=="code.exe" || exe=="code - insiders.exe") return "VS Code";
    if (exe=="language_server.exe" || exe=="language_server_windows_x64.exe" ||
        exe=="language_server_windows_arm64.exe") {
        if (path.contains("/antigravity/")) return "Antigravity";
        if (path.contains("/windsurf/")) return "Windsurf";
    }
    return {};
}

// Only inspect the direct parent of a verified live pipe peer. Never try to
// resolve a historical PID, or keep the path, arguments or process list.
QString parentClient(int pid) {
    const auto child=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(pid));
    if (!child) return {};
    const auto closeChild=qScopeGuard([&]{ CloseHandle(child); });
    DWORD parentId=0;
    {
        const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
        if (snapshot==INVALID_HANDLE_VALUE) return {};
        const auto closeSnapshot=qScopeGuard([&]{ CloseHandle(snapshot); });
        PROCESSENTRY32W entry{};
        entry.dwSize=sizeof(entry);
        if (Process32FirstW(snapshot,&entry)) {
            do {
                if (entry.th32ProcessID==DWORD(pid)) {
                    parentId=entry.th32ParentProcessID;
                    break;
                }
            } while (Process32NextW(snapshot,&entry));
        }
    }
    if (!parentId) return {};
    const auto parent=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,parentId);
    if (!parent) return {};
    const auto closeParent=qScopeGuard([&]{ CloseHandle(parent); });
    FILETIME childBorn{}, parentBorn{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(child,&childBorn,&exited,&kernel,&user) ||
        !GetProcessTimes(parent,&parentBorn,&exited,&kernel,&user) ||
        CompareFileTime(&parentBorn,&childBorn)>0) return {}; // PID reused
    std::wstring path(32768,L'\0');
    DWORD size=DWORD(path.size());
    if (!QueryFullProcessImageNameW(parent,0,path.data(),&size)) return {};
    return clientFromImage(QString::fromWCharArray(path.data(),size));
}
