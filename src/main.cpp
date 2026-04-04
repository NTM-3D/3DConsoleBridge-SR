#include "App.h"

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    App app;
    if (!app.Initialize(hInstance, nCmdShow)) {
        MessageBoxExW(nullptr, L"Failed to initialize the application.", L"Error",
                      MB_ICONERROR | MB_OK, 0);
        return -1;
    }
    return app.Run();
}
