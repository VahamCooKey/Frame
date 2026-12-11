#include "core/PortablePackage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <windows.h>

namespace {
void showError(const QString &message)
{
    MessageBoxW(nullptr, reinterpret_cast<const wchar_t *>(message.utf16()), L"Frame portable update",
                MB_OK | MB_ICONERROR);
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 3) return 2;
    bool valid = false;
    const DWORD parentPid = args.at(1).toUInt(&valid);
    if (!valid || !parentPid || !QDir::isAbsolutePath(args.at(2))) return 2;
    // The parent opens this helper only after an explicit installation choice.
    // If it has already exited, no executable mapping remains to wait for.
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
    if (parent) {
        const DWORD result = WaitForSingleObject(parent, 60000);
        CloseHandle(parent);
        if (result != WAIT_OBJECT_0) {
            showError(QStringLiteral("Frame is still running. The portable update was postponed.")); return 3;
        }
    } else if (GetLastError() != ERROR_INVALID_PARAMETER) {
        showError(QStringLiteral("Could not verify that Frame has closed.")); return 3;
    }
    QString error;
    const QDir target(args.at(2));
    const bool applied = applyPortablePackage(app.applicationDirPath(), target.absolutePath(), error);
    if (!applied) showError(error);
    if (QFileInfo::exists(target.filePath(QStringLiteral("frame.exe"))))
        QProcess::startDetached(target.filePath(QStringLiteral("frame.exe")), {QStringLiteral("--resume-update-open")}, target.absolutePath());
    return applied ? 0 : 4;
}
