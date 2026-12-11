#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

// An installed portable launcher never moves and only uses Windows system
// libraries. Updating consists of publishing a complete payload and changing
// the small pointer it reads, so an interrupted update can always be retried.
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    wchar_t path[32768];
    const DWORD count = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!count || count >= ARRAYSIZE(path)) return 1;
    std::wstring base(path, count);
    base.resize(base.find_last_of(L'\\') + 1);
    const auto pointer = CreateFileW((base + L"frame-portable.ini").c_str(), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    char id[33] = {};
    DWORD length = 0;
    if (pointer != INVALID_HANDLE_VALUE) {
        if (!ReadFile(pointer, id, sizeof(id), &length, nullptr)) length = 0;
        CloseHandle(pointer);
    }
    std::wstring generation;
    if (length == 32) {
        for (DWORD i = 0; i < length; ++i) {
            if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) break;
            generation.push_back(static_cast<wchar_t>(id[i]));
        }
    }
    if (generation.size() == 32) {
        const auto player = base + L"frame-versions\\" + generation + L"\\frame.exe";
        std::wstring arguments(GetCommandLineW());
        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process = {};
        if (CreateProcessW(player.c_str(), arguments.data(), nullptr, nullptr, TRUE, 0,
                           nullptr, nullptr, &startup, &process)) {
            CloseHandle(process.hThread);
            WaitForSingleObject(process.hProcess, INFINITE);
            DWORD result = 1;
            GetExitCodeProcess(process.hProcess, &result);
            CloseHandle(process.hProcess);
            return static_cast<int>(result);
        }
    }
    MessageBoxW(nullptr, L"Frame could not open its portable files. Extract the complete ZIP to a folder and try again.",
                L"Frame", MB_OK | MB_ICONERROR);
    return 1;
}
