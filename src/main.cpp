#include "app.h"

#include <objbase.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    // Per-monitor DPI awareness (the manifest also declares it; this covers older hosts).
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        auto setCtx = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setCtx) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4
            if (!setCtx(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) SetProcessDPIAware();
        } else {
            SetProcessDPIAware();
        }
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    int exitCode = 0;
    {
        App app(instance);
        if (!app.create(showCommand)) {
            MessageBoxW(nullptr, L"Could not start TinyASR.\nMake sure the models folder is next to the application.",
                        L"TinyASR", MB_OK | MB_ICONERROR);
            exitCode = 1;
        } else {
            exitCode = app.run();
        }
    }

    if (SUCCEEDED(hr)) CoUninitialize();
    return exitCode;
}
