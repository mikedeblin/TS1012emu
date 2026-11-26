// Claude (2026-11-18): winhost — открыть окно плагина под Windows/Wine без DAW и снять картинку в BMP.
//   winhost.exe plugin.vst3 out.bmp seconds
// ПОЧЕМУ: проверить, что редактор VSTGUI (Direct2D) открывается и не падает в сборке MinGW.
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include <windows.h>
#include <cstdio>
#include <string>
using namespace Steinberg;
using namespace Steinberg::Vst;

static void save_bmp(HWND w, const char *path) {
    RECT rc; GetClientRect(w, &rc);
    int W = rc.right, H = rc.bottom;
    HDC wdc = GetDC(w), mdc = CreateCompatibleDC(wdc);
    HBITMAP bm = CreateCompatibleBitmap(wdc, W, H);
    SelectObject(mdc, bm);
    PrintWindow(w, mdc, PW_CLIENTONLY);
    BITMAPINFOHEADER bi{}; bi.biSize = sizeof bi; bi.biWidth = W; bi.biHeight = -H; bi.biPlanes = 1; bi.biBitCount = 24;
    int stride = (W * 3 + 3) & ~3; std::string px(stride * H, 0);
    GetDIBits(mdc, bm, 0, H, px.data(), (BITMAPINFO *)&bi, DIB_RGB_COLORS);
    BITMAPFILEHEADER fh{}; fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof bi; fh.bfSize = fh.bfOffBits + px.size();
    FILE *f = fopen(path, "wb"); fwrite(&fh, sizeof fh, 1, f); fwrite(&bi, sizeof bi, 1, f); fwrite(px.data(), 1, px.size(), f); fclose(f);
    DeleteObject(bm); DeleteDC(mdc); ReleaseDC(w, wdc);
}

int main(int argc, char **argv) {
    if (argc < 4) { printf("winhost plugin.vst3 out.bmp seconds\n"); return 1; }
    std::string err;
    auto mod = VST3::Hosting::Module::create(argv[1], err);
    if (!mod) { printf("load: %s\n", err.c_str()); return 1; }
    auto factory = mod->getFactory();
    IPtr<IComponent> comp;
    for (auto &ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { comp = factory.createInstance<IComponent>(ci.ID()); break; }
    if (!comp) { printf("no component\n"); return 1; }
    static HostApplication host;
    comp->initialize(&host);
    FUnknownPtr<IEditController> ctl(comp);
    if (!ctl) { printf("no controller\n"); return 1; }
    IPtr<IPlugView> view = owned(ctl->createView(ViewType::kEditor));
    if (!view) { printf("no view\n"); return 1; }
    ViewRect vr; view->getSize(&vr);
    WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"tswin";
    RegisterClassW(&wc);
    RECT r{ 0, 0, vr.getWidth(), vr.getHeight() }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND w = CreateWindowW(L"tswin", L"TS10", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, r.right - r.left, r.bottom - r.top,
                           nullptr, nullptr, wc.hInstance, nullptr);
    tresult ar = view->attached(w, kPlatformTypeHWND);
    printf("view %dx%d attached=%d\n", vr.getWidth(), vr.getHeight(), (int)ar);
    DWORD t0 = GetTickCount();
    MSG m;
    while (GetTickCount() - t0 < (DWORD)(atof(argv[3]) * 1000)) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(10);
    }
    save_bmp(w, argv[2]);
    view->removed();
    view = nullptr;
    DestroyWindow(w);
    comp->terminate();
    printf("ok\n");
    return 0;
}
