// Claude (2026-11-16): минимальный хост X11 для проверки окна плагина без DAW
// ЧТО делает: грузит .vst3, открывает окно редактора в X11-окне, крутит process() по таймеру
//   (чтобы эмулятор работал и дисплей оживал), через N секунд снимает скриншот (xwd/import снаружи).
// ПОЧЕМУ свой: editorhost из SDK в Xvfb без оконного менеджера падает на «Could not create window».
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/base/funknownimpl.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <poll.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>
#include <thread>

using namespace Steinberg;
using namespace Steinberg::Vst;

static uint64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

struct RunLoop : U::ImplementsNonDestroyable<U::Directly<Linux::IRunLoop>> {
    std::map<int, IPtr<Linux::IEventHandler>> fds;
    struct T { IPtr<Linux::ITimerHandler> h; uint64_t period, next; };
    std::vector<T> timers;
    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler *h, Linux::FileDescriptor fd) override { fds[fd] = h; return kResultTrue; }
    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler *h) override {
        for (auto it = fds.begin(); it != fds.end();) if (it->second.get() == h) it = fds.erase(it); else ++it; return kResultTrue; }
    tresult PLUGIN_API registerTimer(Linux::ITimerHandler *h, Linux::TimerInterval ms) override { timers.push_back({ h, ms, now_ms() + ms }); return kResultTrue; }
    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler *h) override {
        for (auto it = timers.begin(); it != timers.end();) if (it->h.get() == h) it = timers.erase(it); else ++it; return kResultTrue; }
    void step(int wait_ms) {
        std::vector<pollfd> p; std::vector<int> ids;
        for (auto &f : fds) { p.push_back({ f.first, POLLIN, 0 }); ids.push_back(f.first); }
        poll(p.data(), p.size(), wait_ms);
        for (size_t i = 0; i < p.size(); i++) if (p[i].revents && fds.count(ids[i])) fds[ids[i]]->onFDIsSet(ids[i]);
        uint64_t t = now_ms();
        for (size_t i = 0; i < timers.size(); i++) if (t >= timers[i].next) { timers[i].next = t + timers[i].period; timers[i].h->onTimer(); }
    }
};

struct Frame : U::ImplementsNonDestroyable<U::Directly<IPlugFrame>> {
    RunLoop *rl;
    tresult PLUGIN_API resizeView(IPlugView *, ViewRect *) override { return kResultTrue; }
    tresult PLUGIN_API queryInterface(const TUID iid, void **obj) override {
        if (FUnknownPrivate::iidEqual(iid, Linux::IRunLoop::iid)) { *obj = rl; return kResultOk; }
        if (FUnknownPrivate::iidEqual(iid, IPlugFrame::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) { *obj = this; return kResultOk; }
        *obj = nullptr; return kNoInterface;
    }
};

int main(int argc, char **argv) {
    if (argc < 3) { printf("x11host plugin.vst3 seconds\n"); return 1; }
    double seconds = atof(argv[2]);
    std::string err;
    auto mod = VST3::Hosting::Module::create(argv[1], err);
    if (!mod) { printf("load: %s\n", err.c_str()); return 1; }
    auto factory = mod->getFactory();
    // Claude: VSTGUI на Linux берёт цикл событий из «контекста хоста» фабрики (SDK 3.8) — без этого падает в xcb
    static RunLoop rl;
    factory.setHostContext(&rl);
    IPtr<IComponent> comp;
    for (auto &ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { comp = factory.createInstance<IComponent>(ci.ID()); break; }
    if (!comp) { printf("no component\n"); return 1; }
    HostApplication host;
    comp->initialize(&host);
    FUnknownPtr<IAudioProcessor> proc(comp);
    FUnknownPtr<IEditController> ctrl(comp);
    const double rate = 44100; const int block = 441;
    ProcessSetup setup{ kRealtime, kSample32, block, rate };
    proc->setupProcessing(setup);
    comp->activateBus(kAudio, kOutput, 0, true);
    comp->setActive(true);
    proc->setProcessing(true);
    HostProcessData pd; pd.prepare(*comp, block, kSample32); pd.numSamples = block;

    Display *dpy = XOpenDisplay(nullptr);
    if (!dpy) { printf("no X display\n"); return 1; }
    IPtr<IPlugView> view = owned(ctrl->createView(ViewType::kEditor));
    if (!view) { printf("no view\n"); return 1; }
    ViewRect vr; view->getSize(&vr);
    Window w = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, vr.getWidth(), vr.getHeight(), 0, 0, 0);
    XMapWindow(dpy, w); XFlush(dpy);
    Frame fr; fr.rl = &rl;
    view->setFrame(&fr);
    if (view->attached((void *)(uintptr_t)w, kPlatformTypeX11EmbedWindowID) != kResultTrue) { printf("attach failed\n"); return 1; }
    // Claude: настоящий хост шлёт XEMBED_EMBEDDED_NOTIFY, после чего VSTGUI показывает своё окно; мы просто показываем его сами
    { Window r_, p_, *k = nullptr; unsigned n = 0; XSync(dpy, False);
      if (XQueryTree(dpy, w, &r_, &p_, &k, &n)) for (unsigned i = 0; i < n; i++) XMapWindow(dpy, k[i]);
      if (k) XFree(k); XFlush(dpy); }
    uint64_t t0 = now_ms(), next_audio = t0;
    while (now_ms() - t0 < seconds * 1000) {
        rl.step(5);
        while (XPending(dpy)) { XEvent e; XNextEvent(dpy, &e); }
        if (now_ms() >= next_audio) { proc->process(pd); next_audio += 10; }   // 441 кадров = 10 мс
    }
    printf("ok %dx%d\n", vr.getWidth(), vr.getHeight());
    // Claude: снимок окна в PPM (X11HOST_SHOT=файл) — через XGetImage, без внешних утилит
    if (const char *shot = getenv("X11HOST_SHOT")) {
        XSync(dpy, False);
        // окно VSTGUI — дочернее и, возможно, другой глубины цвета: снимаем его самого
        Window src = w, root_r, parent_r, *kids = nullptr; unsigned nk = 0;
        if (XQueryTree(dpy, w, &root_r, &parent_r, &kids, &nk) && nk > 0) src = kids[nk - 1];
        if (kids) XFree(kids);
        XImage *img = XGetImage(dpy, src, 0, 0, vr.getWidth(), vr.getHeight(), AllPlanes, ZPixmap);
        if (img) {
            FILE *f = fopen(shot, "wb");
            fprintf(f, "P6\n%d %d\n255\n", img->width, img->height);
            for (int y = 0; y < img->height; y++) for (int x = 0; x < img->width; x++) {
                unsigned long px = XGetPixel(img, x, y);
                unsigned char rgb[3] = { (unsigned char)((px >> 16) & 255), (unsigned char)((px >> 8) & 255), (unsigned char)(px & 255) };
                fwrite(rgb, 1, 3, f);
            }
            fclose(f); XDestroyImage(img);
        }
    }
    fflush(stdout);
    // окно оставляем — скриншот делает внешняя команда, пока процесс спит
    if (getenv("X11HOST_HOLD")) { uint64_t t1 = now_ms(); while (now_ms() - t1 < 4000) { rl.step(5); if (now_ms() >= next_audio) { proc->process(pd); next_audio += 10; } } }
    view->removed();
    proc->setProcessing(false); comp->setActive(false); comp->terminate();
    _exit(0);
}
