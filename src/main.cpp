#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include "app_window.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    bool selfTest = false;
    bool verifyFeatures = false;
    std::wstring selfTestOut;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (wcscmp(argv[i], L"--self-test") == 0) {
                selfTest = true;
                if (i + 1 < argc) {
                    selfTestOut = argv[++i];
                }
            } else if (wcscmp(argv[i], L"--verify-features") == 0) {
                verifyFeatures = true;
            }
        }
        LocalFree(argv);
    }

    int exitCode = 1;
    {
        AppWindow app;
        if (app.Create(hInstance, nCmdShow, selfTest, selfTestOut, verifyFeatures)) {
            exitCode = app.RunMessageLoop();
        }
    }

    CoUninitialize();
    return exitCode;
}
