#include "App.h"

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    // Keep window/display coordinates in physical pixels so SR output placement
    // and weaving remain correct under non-100% Windows display scaling.
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDPIAware();
    }

    App app;
    if (!app.Initialize(hInstance, nCmdShow)) {
        MessageBoxExW(nullptr, L"Failed to initialize the application.", L"Error",
                      MB_ICONERROR | MB_OK, 0);
        return -1;
    }
    return app.Run();
}
