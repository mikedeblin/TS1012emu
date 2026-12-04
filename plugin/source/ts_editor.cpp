// Claude (2026-11-16): окно плагина TS-10/TS-12 — дизайн по фото живой панели TS-12
//
// Дисплей: 14-сегментный VFD с наклоном. Какие сегменты горят у символа — таблица MAME
//   (esqvfd_font_vfx.bin, 96 символов по 16 бит). Порядок бит выведен по символам * + 0 N K X < > Y:
//   0 верх, 1 правый верх, 2 правый низ, 3 низ, 4 левый низ, 5 левый верх, 6 середина-лево,
//   7 середина-право, 8 центр верх, 9 центр низ, 10 диагональ лево-низ, 11 лево-верх,
//   12 право-верх, 13 право-низ, 14 точка, 15 подчёркивание.
//   Мигание как в MAME: если есть подчёркивание — мигает оно, иначе гаснет весь символ.
//   Погасшие сегменты рисуем тусклыми — на живом VFD их видно (фото Mike).
//
// Коды кнопок и лампочек найдены в эмуляторе (нажали — смотрим дисплей и команды лампочек):
//   банки 0..9 = 6 7 24 25 32 33 40 41 48 49, лампочки банков = 0 8 2 10 3 11 4 12 5 13;
//   софт-кнопки верх 30 38 46, низ 31 39 47; стрелки 22/23;
//   Seqs/Songs 14, Presets 15 (лампа 1), Sounds 16 (лампа 9), BankSet 17;
//   Replace Track Sound 57 (лампа 6, Sounds мигает), 1-6 = 5 (лампа 15), 7-12 = 9 (лампа 7).
// Claude (2026-11-17): коды секвенсора и Compare исправлены (как в v0.3.1, перенесено из записей — исходники 3.2
//   не нашлись): Edit Song 11, Record 13, Stop/Continue 21, Play 29, Compare 61 (лампа 14). До 16.11 было
//   перепутано: 11 считался Seqs, 61 — Record, 14 — Edit Song, 13 — Compare.
// Claude (2026-11-17): запись мышью — клик Record «взводит» его на 2 с (рисуется нажатым); клик Play или
//   Stop/Continue в это время шлёт Record↓ Play↓ Play↑ Record↑ (на железе — держать Record и жать Play).
// Claude (2026-11-17): слева внизу — дисковод (образы .img/.edt/.eft/.eda/.ede из ~/.local/share/TS10emu/disks: < > листают, Eject
//   вынимает, лампочка = мотор) и «Reset memory» (двойной клик — как вынуть батарейку).
// НЕ НАЙДЕНО: Data Entry слайдер не на АЦП OTTO (каналы 0/4/6 перебраны) — в окне он двигает значение
//   кнопками вверх/вниз; коды 0 и 1 ни на что видимое не влияют.
#include "ts_editor.h"
#if SMTG_OS_LINUX
#include "vstgui/lib/platform/platform_x11.h"
#include "vstgui/lib/platform/platformfactory.h"
#include "vstgui/lib/platform/linux/linuxfactory.h"
#if SMTG_OS_LINUX
// Арч (25.11.2026): нужен публичный VSTGUI::X11::RunLoop (init/exit) для «пина» соединения — см. Editor::open.
#include "vstgui/lib/platform/linux/x11platform.h"
#endif
#include "public.sdk/source/vst/vstgui_linux_runloop_support.h"
#endif
#include <chrono>
#include <functional>   // Арч 27.11: std::function для zoom_cb (ручка зума в углу панели)
#include <cstdlib>   // Арч 25.11: getenv для DISPLAY-гарда в пине X-соединения
#include <cmath>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>
#include <filesystem>
#include <thread>
#include "version.h"
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif
#include "vstgui/lib/cfileselector.h"

namespace Ts10Vst {

using namespace VSTGUI;

static uint32_t now_ms() {
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// таблица сегментов для символов 0x20..0x7F (MAME esqvfd_font_vfx.bin)
static const uint16_t kFont[96] = {
    0x0000, 0x543f, 0x0120, 0x4300, 0x03ed, 0x40db, 0x0000, 0x0800,
    0x40cf, 0x40e6, 0x3fc0, 0x03c0, 0x0000, 0x00c0, 0x4000, 0x1400,
    0x143f, 0x0300, 0x00db, 0x00cf, 0x00e6, 0x00ed, 0x00fd, 0x0007,
    0x00ff, 0x00ef, 0x0000, 0x40fd, 0x3000, 0x00c8, 0x0c00, 0x0000,
    0x025f, 0x00f7, 0x038f, 0x0039, 0x030f, 0x00f9, 0x00f1, 0x00bd,
    0x00f6, 0x0309, 0x001e, 0x3070, 0x0038, 0x1836, 0x2836, 0x003f,
    0x00f3, 0x203f, 0x20f3, 0x00ed, 0x0301, 0x003e, 0x1430, 0x2436,
    0x3c00, 0x1a00, 0x1409, 0x0039, 0x40ff, 0x000f, 0x2400, 0x0008,
    0x0800, 0x00f7, 0x038f, 0x0039, 0x030f, 0x00f9, 0x00f1, 0x00bd,
    0x00f6, 0x0309, 0x001e, 0x3070, 0x0038, 0x1836, 0x2836, 0x003f,
    0x00f3, 0x203f, 0x20f3, 0x00ed, 0x0301, 0x003e, 0x1430, 0x2436,
    0x3c00, 0x1a00, 0x1409, 0x0039, 0x0300, 0x000f, 0x2400, 0x0000,
};

// цвета
// Claude (2026-11-18): цвет ВЛИ #00D1D9 = #00F6FF на 85% яркости — вариант «B» из четырёх, Mike: больше всего похож
//   на оригинал. Отклонены: #00B1D4 (первая проба, синее), 100/70/55% от #00F6FF. Негорящие — очень тёмный тот же тон
static const CColor kPanel(17, 17, 18), kPanelHi(30, 30, 32), kText(208, 210, 212), kGreen(110, 200, 150),
                    kGuess(214, 196, 130), kVfdOn(0x00, 0xD1, 0xD9), kVfdGlow(0x00, 0xD1, 0xD9, 60), kVfdOff(6, 26, 32),
                    kGlass(4, 8, 9);

struct Btn {
    CRect r; int code; std::string label; int led = -1; CColor led_on; bool guess = false; bool small = false;
};

// Claude (2026-11-17): «виртуальные» кнопки окна (не панель TS) — отрицательные коды
// Claude (2026-11-18): оформление групп кнопок справа (выбирает Mike по скриншотам), см. layout()
static constexpr int kGroupStyle = 0;
// Claude (2026-11-18): высокие кнопки как на живой панели: нижний ряд справа (Replace…Compare) и банки/режимы
static constexpr double kBigH = 28;
static constexpr bool kBigBanks = true;    // вариант A2 (Mike)
enum { kDiskPrev = -1, kDiskNext = -2, kDiskEject = -3, kMemReset = -4, kHelp = -5, kSysex = -6 };

// образы дискет в папке: .img (800K/1.6M), .ede, .eda — по алфавиту
static std::vector<std::string> list_disks() {
    namespace fs = std::filesystem;
    std::vector<std::string> v;
    std::error_code ec;
    fs::create_directories(fs::u8path(TsEngine::disks_dir()), ec);   // чтобы папку было видно сразу
    for (auto &e : fs::directory_iterator(fs::u8path(TsEngine::disks_dir()), ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string x = e.path().extension().u8string();
        for (auto &c : x) c = (char)tolower((unsigned char)c);
        // Claude (2026-11-17): + .edt/.eft — гиблеровские образы TS-10/12 (TS10AQ.EDT: «TS-10 (HD) Disk», тип CC)
        if (x == ".img" || x == ".ede" || x == ".eda" || x == ".edt" || x == ".eft") v.push_back(e.path().u8string());
    }
    std::sort(v.begin(), v.end());
    return v;
}

class PanelView : public CView {
public:
    PanelView(const CRect &size, Plugin *p) : CView(size), plug(p) {
        // Claude (2026-11-18): на Windows DejaVu Sans обычно нет — Arial (есть везде; гротеск, как на панели Ensoniq)
#ifdef _WIN32
        const char *ui = "Arial";
#else
        const char *ui = "DejaVu Sans";
#endif
        lab = makeOwned<CFontDesc>(ui, 9);
        lab_b = makeOwned<CFontDesc>(ui, 10, kBoldFace);
        logo = makeOwned<CFontDesc>(ui, 44, kBoldFace | kItalicFace);
        sub = makeOwned<CFontDesc>(ui, 9, kItalicFace);
        layout();
    }

    void tick() {
        TsDisplay d; plug->engine().snapshot(d);
        bool blink_now = (now_ms() / 330) & 1;
        // Claude (2026-11-17): + дисковод, взвод Record, подтверждение сброса памяти, временное сообщение
        bool armed_now = rec_armed(), confirm_now = now_ms() < confirm_until, note_now = now_ms() < note_until;
        if (std::memcmp(d.text, disp.text, sizeof d.text) || std::memcmp(d.attr, disp.attr, sizeof d.attr) ||
            std::memcmp(d.lights, disp.lights, sizeof d.lights) || d.status != disp.status || d.model != disp.model ||
            d.disk != disp.disk || d.disk_motor != disp.disk_motor ||
            blink_now != blink || armed_now != armed_drawn || confirm_now != confirm_drawn || note_now != note_drawn) {
            disp = d; blink = blink_now; armed_drawn = armed_now; confirm_drawn = confirm_now; note_drawn = note_drawn;
            invalid();
        }
        if (!help_auto && disp.status.find("ROM not found") != std::string::npos) { help_auto = true; help_open = true; invalid(); }
        // Claude (2026-11-18): сообщения движка (SysEx отправлен/сохранён) — в окошко дисковода на 4 с
        std::string n = plug->engine().take_notice();
        if (!n.empty()) { note = n; note_until = now_ms() + 4000; }
    }

    void draw(CDrawContext *dc) override {
        dc->setDrawMode(kAntiAliasing | kNonIntegralMode);
        const CRect &b = getViewSize();
        dc->setFillColor(kPanel); dc->drawRect(b, kDrawFilled);
        dc->setFillColor(kPanelHi); dc->drawRect(CRect(b.left, b.top, b.right, b.top + 3), kDrawFilled);
        draw_logo(dc);
        draw_display(dc);
        draw_slider(dc, vol_r, plug->volume_value(), "Volume");
        draw_slider(dc, data_r, data_pos, "Data Entry");
        for (auto &t : texts) {
            dc->setFont(t.bold ? lab_b : lab); dc->setFontColor(t.green ? kGreen : kText);
            dc->drawString(t.s.c_str(), t.r, t.align);
        }
        for (auto &l : lines) { dc->setFrameColor(kText); dc->setLineWidth(1); dc->drawLine(l.first, l.second); }
        for (auto &l : dim_lines) { dc->setFrameColor(CColor(64, 66, 70)); dc->setLineWidth(1); dc->drawLine(l.first, l.second); }
        draw_disk(dc);
        for (size_t i = 0; i < btns.size(); i++) draw_button(dc, btns[i], (int)i == held || (btns[i].code == 13 && armed_drawn));
        if (help_open) draw_help(dc);
        // Арч (27.11.2026): штриховка «ручки» в правом нижнем углу — подсказка, что панель
        //   можно тянуть за угол (зеркально классическим resize-грипам Windows; рисуется в локальных
        //   координатах, зум масштабирует её сам).
        {
            const CRect &g = grip_rect();
            dc->setFrameColor(CColor(150, 152, 158, 210)); dc->setLineWidth(1);
            for (int i = 0; i < 3; i++) {
                double o = 4.0 + i * 4.0;
                dc->drawLine(CPoint(g.right - o, g.bottom - 3), CPoint(g.right - 3, g.bottom - o));
            }
        }
        setDirty(false);
    }

    CMouseEventResult onMouseDown(CPoint &where, const CButtonState &buttons) override {
        if (!(buttons & kLButton)) return kMouseEventNotHandled;
        // Арч (27.11.2026): ручка зума — приоритет над остальными зонами. Пока кнопка нажата,
        //   X11 grabPointer (x11frame.cpp:479) и Windows SetCapture (win32frame.cpp:891) продолжают
        //   отдавать движения ЗА пределами окна, а VSTGUI гонит move «зажатому» view даже вне его
        //   прямоугольника (CFrame::dispatchMouseMoveEvent, цикл pImpl->mouseViews) — тянуть можно
        //   за край окна. Координаты здесь — локальные (НЕ масштабированные): VSTGUI применяет
        //   обратную трансформацию зума сам.
        if (zoom_cb && getFrame() && grip_rect().pointInside(where)) {
            zoom_drag = 1;
            grab_offset = getFrame()->getWidth() - where.x * getFrame()->getZoom();
            return kMouseEventHandled;
        }
        if (help_open) {   // Claude (2026-11-18): клик по «Open folder» — открыть папку; любой другой — закрыть
            if (help_btn.pointInside(where)) open_folder(TsEngine::data_dir());
            else help_open = false;
            invalid(); return kMouseEventHandled;
        }
        if (logo_rect().pointInside(where)) { help_open = true; invalid(); return kMouseEventHandled; }   // Claude: клик по логотипу
        if (vol_r.pointInside(where)) { drag = 1; set_vol_from(where); return kMouseEventHandled; }
        if (data_r.pointInside(where)) { drag = 2; drag_y = where.y; return kMouseEventHandled; }
        // Арч (04.12.2026): клик по «щели» дисковода — системный выбор образа файла.
        //   WHAT: rect щели (disk_r) был чисто декоративным; теперь открывает open_disk().
        //   WHY: Mike — «при нажатии на щель открывалось окно выбора файла», образ можно брать
        //     откуда угодно, не перекладывая в папку disks; папка остаётся быстрым путём < >.
        //   Зоны не конфликтуют: щель T+272..292, кнопки < >/Eject — T+299..319.
        if (disk_r.pointInside(where)) { open_disk(); return kMouseEventHandled; }
        for (size_t i = 0; i < btns.size(); i++)
            if (btns[i].r.pointInside(where)) {
                const int code = btns[i].code;
                held = (int)i; held_sent = true;
                if (code < 0) { held_sent = false; window_button(code); }
                else if (code == 13) { rec_until = now_ms() + 2000; held_sent = false; }   // взвод Record
                else if ((code == 29 || code == 21) && rec_armed()) {
                    // Claude: Record держим «за пользователя»: Record↓ Play↓ Play↑ Record↑
                    auto &e = plug->engine();
                    e.press(13, true); e.press(code, true); e.press(code, false); e.press(13, false);
                    rec_until = 0; held_sent = false;
                } else plug->engine().press(code, true);
                invalid();
                return kMouseEventHandled;
            }
        return kMouseEventHandled;
    }
    CMouseEventResult onMouseMoved(CPoint &where, const CButtonState &) override {
        // Арч (27.11.2026): тянем угол: x курсора в оконных px = where.x * z (где.x — локальные,
        //   пересчитаны ТЕКУЩИМ зумом; после каждого применения зум меняется — формула живая).
        //   Новая ширина окна = grab_offset + wx; зум = ширина / база W.
        if (zoom_drag && zoom_cb && getFrame()) {
            double wx = where.x * getFrame()->getZoom();
            zoom_cb((grab_offset + wx) / (double)Editor::W);
            return kMouseEventHandled;
        }
        if (drag == 1) { set_vol_from(where); return kMouseEventHandled; }
        if (drag == 2) {
            // Claude: слайдер Data Entry шагает значение кнопками вверх/вниз: 6 точек = 1 шаг
            while (where.y <= drag_y - 6) { step(22); drag_y -= 6; data_pos = std::min(1.0, data_pos + 0.02); }
            while (where.y >= drag_y + 6) { step(23); drag_y += 6; data_pos = std::max(0.0, data_pos - 0.02); }
            invalid();
            return kMouseEventHandled;
        }
        return kMouseEventNotHandled;
    }
    CMouseEventResult onMouseUp(CPoint &, const CButtonState &) override {
        if (held >= 0) { if (held_sent) plug->engine().press(btns[held].code, false); held = -1; invalid(); }
        zoom_drag = 0;   // Арч 27.11: конец перетаскивания ручки зума
        drag = 0;
        return kMouseEventHandled;
    }
    bool onWheel(const CPoint &where, const CMouseWheelAxis &, const float &distance, const CButtonState &) override {
        if (data_r.pointInside(where) || disp_r.pointInside(where)) {   // колесо мыши над дисплеем — тоже ввод значения
            step(distance > 0 ? 22 : 23); return true;
        }
        return false;
    }

private:
    struct Txt { CRect r; std::string s; CHoriTxtAlign align = kCenterText; bool green = false; bool bold = false; };
    Plugin *plug;
    SharedPointer<CFontDesc> lab, lab_b, logo, sub;
    TsDisplay disp{};
    bool blink = false;
    std::vector<Btn> btns;
    std::vector<Txt> texts;
    std::vector<std::pair<CPoint, CPoint>> lines;
    std::vector<std::pair<CPoint, CPoint>> dim_lines;   // Claude (2026-11-18): тёмные линии — рамки/разделители групп
    CRect disp_r, glass_r, vol_r, data_r;
    int held = -1, drag = 0;
    bool held_sent = false;                         // Claude: нажатие ушло в TS — отпускание тоже надо слать
    uint32_t rec_until = 0, confirm_until = 0, note_until = 0;
    bool armed_drawn = false, confirm_drawn = false, note_drawn = false;
    std::string note;                               // временное сообщение в окошке дисковода
    CRect disk_r;
    bool rec_armed() const { return now_ms() < rec_until; }
    bool help_open = false, help_auto = false;      // Claude (2026-11-18): подсказка; сама открывается, если нет ROM

    // Claude (2026-11-17): кнопки окна — дисковод и сброс памяти
    void window_button(int code) {
        auto &e = plug->engine();
        if (code == kDiskEject) { e.eject_disk(); return; }
        if (code == kHelp) { help_open = true; return; }
        if (code == kSysex) { open_sysex(); return; }
        if (code == kMemReset) {
            if (now_ms() < confirm_until) { e.reset_memory(); confirm_until = 0; note = "Memory reset"; note_until = now_ms() + 2500; }
            else confirm_until = now_ms() + 2000;
            return;
        }
        auto v = list_disks();
        if (v.empty()) { note = "No disk images (click logo for folder)"; note_until = now_ms() + 4000; return; }
        int i = (int)(std::find(v.begin(), v.end(), disp.disk) - v.begin());
        if (i >= (int)v.size()) i = code == kDiskNext ? 0 : (int)v.size() - 1;
        else i = (i + (code == kDiskNext ? 1 : (int)v.size() - 1)) % (int)v.size();
        e.insert_disk(v[i]);
    }
    // Claude (2026-11-18): выбор .syx системным окном (Linux — zenity/kdialog, Windows — штатный диалог).
    //   ПОЧЕМУ окно, а не папка с < >: так выбрал Mike. Начинаем с папки sysex (создаём, если нет).
    //   Если ни zenity, ни kdialog нет — run() вернёт false, подсказываем в окошке.
    void open_sysex() {
        namespace fs = std::filesystem;
        std::error_code ec; fs::create_directories(fs::u8path(TsEngine::sysex_dir()), ec);
        auto *sel = CNewFileSelector::create(getFrame(), CNewFileSelector::kSelectFile);
        if (!sel) return;
        sel->setTitle("Send SysEx to TS");
        sel->setInitialDirectory(TsEngine::sysex_dir().c_str());
        sel->addFileExtension(CFileExtension("SysEx", "syx"));
        sel->setAllowMultiFileSelection(false);
        bool ok = sel->run([this](CNewFileSelector *s) {
            if (s->getNumSelectedFiles() == 0) return;
            std::string path = s->getSelectedFile(0), err;
            int n = plug->engine().send_sysex_file(path, err);
            note = n ? "SysEx: " + std::to_string(n) + " msg → TS" : err;
            note_until = now_ms() + 4000; invalid();
        });
        sel->forget();
        if (!ok) { note = "No file dialog (install zenity)"; note_until = now_ms() + 5000; invalid(); }
    }
    // Арч (04.12.2026): выбор образа дискеты системным окном (тот же механизм, что open_sysex:
    //   Linux — zenity/kdialog, Windows — штатный диалог). Монтируем существующим путём
    //   insert_disk — ровно как кнопки < >, только файл берётся откуда угодно.
    //   Фильтр = те же расширения, что у list_disks: Windows соберёт из них «All supported
    //   file types» + построчно; zenity/kdialog фильтры игнорируют (x11fileselector.cpp) — там
    //   видно всё, а движок примет только то, что умеет Fdc::load.
    //   Начальная папка — disks (создаём, если нет), как у листалки < >.
    void open_disk() {
        namespace fs = std::filesystem;
        std::error_code ec; fs::create_directories(fs::u8path(TsEngine::disks_dir()), ec);
        auto *sel = CNewFileSelector::create(getFrame(), CNewFileSelector::kSelectFile);
        if (!sel) return;
        sel->setTitle("Insert disk image");
        sel->setInitialDirectory(TsEngine::disks_dir().c_str());
        for (const char *x : { "img", "ede", "eda", "edt", "eft" })
            sel->addFileExtension(CFileExtension("TS-10 disk image", x));
        sel->setAllowMultiFileSelection(false);
        bool ok = sel->run([this](CNewFileSelector *s) {
            if (s->getNumSelectedFiles() == 0) return;
            std::string path = s->getSelectedFile(0);
            plug->engine().insert_disk(path);   // асинхронный запрос; результат виден в самом окошке
            note = "Insert: " + fs::u8path(path).filename().u8string();
            note_until = now_ms() + 4000; invalid();
        });
        sel->forget();
        if (!ok) { note = "No file dialog (install zenity)"; note_until = now_ms() + 5000; invalid(); }
    }
    double drag_y = 0, data_pos = 0.5;
public:
    // Арч (27.11.2026): ручка ЗУМА в правом нижнем углу (Майк: «потянул за угол — изменило размер»;
    //   вариант «автозум под разрешение» Майк отверг 27.11). zoom_cb выставляет Editor в open().
    std::function<void(double)> zoom_cb;
private:
    int zoom_drag = 0;        // 0 — нет, 1 — тянем угол
    double grab_offset = 0;   // ширина окна минус x курсора в Экранных(оконных) px, фиксируется при press
    CRect grip_rect() const { const CRect &b = getViewSize(); return CRect(b.right - 16, b.bottom - 16, b.right, b.bottom); }

    void step(int code) { plug->engine().press(code, true); plug->engine().press(code, false); }

    // кнопка с подписью над ней (подпись может быть в две строки через \n) и, если надо, лампочкой
    void add(double x, double y, int code, const char *label, int led = -1, CColor led_on = CColor(255, 176, 0),
             bool guess = false, double w = 46, double h = 20) {
        Btn b; b.r = CRect(x, y, x + w, y + h); b.code = code; b.label = label; b.led = led; b.led_on = led_on; b.guess = guess;
        btns.push_back(b);
    }
    void text(double x, double y, double w, const char *s, bool green = false, CHoriTxtAlign a = kCenterText, bool bold = false) {
        texts.push_back({ CRect(x, y, x + w, y + 12), s, a, green, bold });
    }

    void layout() {
        const double L = getViewSize().left, T = getViewSize().top;
        // слайдеры и стрелки слева
        vol_r = CRect(L + 26, T + 50, L + 66, T + 230);
        data_r = CRect(L + 134, T + 50, L + 174, T + 230);
        add(L + 80, T + 100, 22, "", -1, CColor(), false, 40, 24);    // вверх
        add(L + 80, T + 150, 23, "", -1, CColor(), false, 40, 24);    // вниз
        // Claude (2026-11-17): дисковод и сброс памяти — под слайдерами
        disk_r = CRect(L + 20, T + 272, L + 182, T + 292);
        // Claude (2026-11-18): в ряд к дисководу — SysEx… (окно выбора .syx), Eject стал уже
        add(L + 20, T + 299, kDiskPrev, "<", -1, CColor(), false, 28, 20);
        add(L + 52, T + 299, kDiskNext, ">", -1, CColor(), false, 28, 20);
        add(L + 84, T + 299, kDiskEject, "Eject", -1, CColor(), false, 46, 20);
        add(L + 134, T + 299, kSysex, "SysEx…", -1, CColor(), false, 48, 20);
        add(L + 20, T + 328, kMemReset, "Reset memory", -1, CColor(), false, 162, 18);
        // Claude (2026-11-18): подсказка открывается кликом по логотипу модели (просьба Mike), кнопку «?» убрали
        // дисплей
        disp_r = CRect(L + 196, T + 24, L + 196 + 640, T + 236);
        glass_r = CRect(disp_r.left + 14, disp_r.top + 42, disp_r.right - 14, disp_r.bottom - 42);
        static const int top[3] = { 30, 38, 46 }, bot[3] = { 31, 39, 47 };
        const double cw = glass_r.getWidth() / 40.0;
        for (int i = 0; i < 3; i++) {
            double cx = glass_r.left + cw * (6.5 + 13 * i);
            add(cx - 22, disp_r.top + 10, top[i], "", -1, CColor(), false, 44, 14);
            add(cx - 22, disp_r.bottom - 24, bot[i], "", -1, CColor(), false, 44, 14);
        }
        // режимы и банки под дисплеем
        const double by = T + 268, bkh = kBigBanks ? kBigH : 22;   // Claude: высота кнопок режимов/банков
        add(L + 196, by, 14, "Seqs\nSongs", -1, CColor(), false, 40, bkh);
        add(L + 240, by, 15, "Presets\n(Write)", 1, CColor(90, 230, 120), false, 40, bkh);
        add(L + 284, by, 16, "Sounds", 9, CColor(90, 230, 120), false, 40, bkh);
        add(L + 328, by, 17, "BankSet", -1, CColor(), false, 40, bkh);
        static const int bank[10] = { 6, 7, 24, 25, 32, 33, 40, 41, 48, 49 }, bank_led[10] = { 0, 8, 2, 10, 3, 11, 4, 12, 5, 13 };
        text(L + 340, by - 27, 40, "Bank —", false, kRightText);
        for (int i = 0; i < 10; i++) {
            char t[4]; snprintf(t, sizeof t, "%d", i);
            add(L + 386 + i * 45, by, bank[i], t, bank_led[i], CColor(255, 176, 0), false, 40, bkh);
        }
        lines.push_back({ CPoint(L + 386, by + bkh + 10), CPoint(L + 467, by + bkh + 10) });
        text(L + 386, by + bkh + 12, 81, "User RAM BankSets");
        lines.push_back({ CPoint(L + 476, by + bkh + 10), CPoint(L + 737, by + bkh + 10) });
        text(L + 476, by + bkh + 12, 261, "ROM BankSets");
        lines.push_back({ CPoint(L + 746, by + bkh + 10), CPoint(L + 827, by + bkh + 10) });
        text(L + 746, by + bkh + 12, 81, "Sampled Sound BankSets", true);

        // Claude (2026-11-18): три группы справа РАЗНЕСЕНЫ, как на живой панели (Mike: «в оригинале они по группам»).
        //   Было: сплошная сетка 10 колонок, шаг 62, между группами 2 px — группы не читались.
        //   Стало: шаг 50 (кнопки в группе прижаты, щель 4 px — Mike), между группами 30 px; блок сразу за дисплеем
        //   (+30 px), окно сужено до 1450. Отклонено: прижать блок к правому краю — пустое место у дисплея (Mike);
        //   заголовки с линиями по бокам, как на панели TS-12. Выбран вариант A (без рамок/разделителей).
        //   kGroupStyle: 0 — только заголовки с линиями, 1 — + рамки вокруг групп, 2 — + вертикальные разделители.
        const double gy[4] = { T + 52, T + 108, T + 164, T + 220 };
        const double cs = 50, G = 30, tx = L + 866, mx = tx + 3 * cs + G, px = mx + 3 * cs + G;
        auto header = [&](double x, double w, const char *t, double tw) {
            text(x, T + 10, w, t, false, kCenterText, true);
            const double y = T + 16, a = x + (w - tw) / 2 - 6, b = x + (w + tw) / 2 + 6;
            lines.push_back({ CPoint(x + 4, y), CPoint(a, y) });
            lines.push_back({ CPoint(b, y), CPoint(x + w - 4, y) });
        };
        header(tx - 4, cs * 3 + 8, "Track Parameters", 104);
        header(px, cs * 4, "Programming", 78);
        const double gtop = T + 4, gbot = gy[3] + kBigH + 20;
        if (kGroupStyle == 1)
            for (double gx : { tx, mx, px }) {
                const double w = (gx == px ? 4 : 3) * cs, x0 = gx - 6, x1 = gx + w + 6;
                dim_lines.push_back({ CPoint(x0, gtop), CPoint(x1, gtop) });
                dim_lines.push_back({ CPoint(x0, gbot), CPoint(x1, gbot) });
                dim_lines.push_back({ CPoint(x0, gtop), CPoint(x0, gbot) });
                dim_lines.push_back({ CPoint(x1, gtop), CPoint(x1, gbot) });
            }
        if (kGroupStyle == 2)
            for (double gx : { mx, px }) dim_lines.push_back({ CPoint(gx - G / 2, gtop + 18), CPoint(gx - G / 2, gbot) });
        struct B { int code; const char *t; int led; bool guess; };
        // Arch (30.11.2026): [1-6]/[7-12] fixed - codes AND LEDs were mirrored vs the OS.
        // WHAT: "1-6" now sends code 0x09 with LED 7; "7-12" sends 0x05 with LED 15.
        // WHY: user bug report + Mike's repro: the buttons opened the opposite track group
        //   while the LED looked correct (both tables had been calibrated swapped together,
        //   consistently compensating). Ground truth: rommix0 hardware sweep T16/T32 and
        //   their app panel layout: Tracks1to6=0x09/LED7, Tracks7to12=0x05/LED15, Compare
        //   stays LED 14 in both tables.
        // TRIED-REJECTED: swapping only the codes - that would leave the LEDs cross-lit,
        //   because LED bit 15 belongs to the physical 7-12 button, not to 1-6.
        const B track[4][3] = {
            { {54, "Mix\nPan", -1, 0}, {62, "Attack\nRelease", -1, 0}, {2, "Brightness\nTimbre", -1, 0} },
            { {55, "Key Zone\nVelocity", -1, 0}, {63, "Tuning", -1, 0}, {3, "Controllers\nOn/Off", -1, 0} },
            { {56, "Performance\nOptions", -1, 0}, {8, "Track\nMIDI", -1, 0}, {4, "Track\nEffects", -1, 0} },
            { {57, "Replace\nTrack Sound", 6, 0}, {9, "1-6", 7, 0}, {5, "7-12", 15, 0} } };
        const B mid[4][3] = {
            { {10, "System", -1, 0}, {18, "Storage\n(Disk)", -1, 0}, {26, "MIDI\nControl", -1, 0} },
            { {11, "Edit\nSong", -1, 0}, {19, "Edit\nSequence", -1, 0}, {27, "Edit\nTrack", -1, 0} },
            { {12, "Click", -1, 0}, {20, "Sequencer\nControl", -1, 0}, {28, "Locate", -1, 0} },
            { {13, "Record", -1, 0}, {21, "Stop\nContinue", -1, 0}, {29, "Play", -1, 0} } };
        const B prog[4][4] = {
            { {34, "LFO", -1, 0}, {42, "Env 1", -1, 0}, {50, "Env 2", -1, 0}, {58, "Env 3", -1, 0} },
            { {35, "Pitch", -1, 0}, {43, "Pitch\nMods", -1, 0}, {51, "Filters", -1, 0}, {59, "Output", -1, 0} },
            { {36, "Wave", -1, 0}, {44, "Mod\nMixer", -1, 0}, {52, "Program\nControl", -1, 0}, {60, "Program\nEffects", -1, 0} },
            { {37, "Select\nVoice", -1, 0}, {45, "Copy", -1, 0}, {53, "Write\nProgram", -1, 0}, {61, "Compare", 14, 0} } };
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++) {
                const B &t = track[r][c];
                const double bh = r == 3 ? kBigH : 20;   // Claude: нижний ряд — высокий, как банки
                add(tx + c * cs + 2, gy[r], t.code, t.t, t.led, r == 3 && c == 0 ? CColor(255, 176, 0) : CColor(90, 230, 120), t.guess, 46, bh);
                const B &m = mid[r][c];
                add(mx + c * cs + 2, gy[r], m.code, m.t, m.led, CColor(255, 60, 40), m.guess, 46, bh);
            }
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) {
                const B &p = prog[r][c];
                add(px + c * cs + 2, gy[r], p.code, p.t, p.led, CColor(), p.guess, 46, r == 3 ? kBigH : 20);
            }
        text(tx + cs, gy[3] + kBigH + 6, cs * 2, "Seq/Song Tracks", true);
        text(px + cs * 2, gy[3] + kBigH + 6, cs * 2, "Edit Sampled Sounds", true);
    }

    // ---------------------------------------------------------------- рисование
    // Claude (2026-11-18): область логотипа (имя модели + строка под ним) — по клику открывается подсказка/инфо.
    //   ПОЧЕМУ так: Mike — «проще по клику на логотип», туда же потом другая информация (версия и т.п.)
    CRect logo_rect() const { const CRect &b = getViewSize(); return CRect(b.right - 420, b.bottom - 84, b.right - 24, b.bottom - 14); }
    void draw_logo(CDrawContext *dc) {
        const CRect &b = getViewSize();
        dc->setFont(logo); dc->setFontColor(CColor(225, 227, 230));
        dc->drawString(disp.model.c_str(), CRect(b.right - 260, b.bottom - 84, b.right - 24, b.bottom - 34), kRightText);
        dc->setFont(sub); dc->setFontColor(CColor(160, 162, 166));
        dc->drawString("Performance/Composition Synthesizer  ·  emulator", CRect(b.right - 420, b.bottom - 30, b.right - 24, b.bottom - 16), kRightText);
    }

    void draw_button(CDrawContext *dc, const Btn &b, bool down) {
        // подпись над кнопкой (у кнопок окна — внутри, см. ниже)
        if (!b.label.empty() && b.r.getHeight() >= 20 && b.code >= 0) {
            dc->setFont(lab); dc->setFontColor(b.guess ? kGuess : kText);
            std::string s = b.label; size_t nl = s.find('\n');
            // Claude: как на живой панели: у банков цифра над лампочкой, у режимов (Seqs/Presets/Sounds/BankSet)
            //   подпись под кнопкой, у остальных — над кнопкой
            const bool is_bank = b.code == 6 || b.code == 7 || b.code == 24 || b.code == 25 || b.code == 32 ||
                                 b.code == 33 || b.code == 40 || b.code == 41 || b.code == 48 || b.code == 49;
            const bool is_mode = b.code == 14 || b.code == 15 || b.code == 16 || b.code == 17;
            if (is_mode) {
                if (nl == std::string::npos) dc->drawString(s.c_str(), CRect(b.r.left - 8, b.r.bottom + 3, b.r.right + 8, b.r.bottom + 14), kCenterText);
                else {
                    dc->drawString(s.substr(0, nl).c_str(), CRect(b.r.left - 10, b.r.bottom + 3, b.r.right + 10, b.r.bottom + 14), kCenterText);
                    dc->drawString(s.substr(nl + 1).c_str(), CRect(b.r.left - 10, b.r.bottom + 14, b.r.right + 10, b.r.bottom + 25), kCenterText);
                }
            } else if (!is_bank) {
                const double up = b.led >= 0 ? 8 : 0;   // у кнопок с лампочкой подпись выше, лампочка между ними
                if (nl == std::string::npos) dc->drawString(s.c_str(), CRect(b.r.left - 8, b.r.top - 13 - up, b.r.right + 8, b.r.top - 2 - up), kCenterText);
                else {
                    dc->drawString(s.substr(0, nl).c_str(), CRect(b.r.left - 10, b.r.top - 24 - up, b.r.right + 10, b.r.top - 13 - up), kCenterText);
                    dc->drawString(s.substr(nl + 1).c_str(), CRect(b.r.left - 10, b.r.top - 13 - up, b.r.right + 10, b.r.top - 2 - up), kCenterText);
                }
            } else {
                dc->drawString(s.c_str(), CRect(b.r.left, b.r.top - 27, b.r.right, b.r.top - 16), kCenterText);
            }
        }
        // лампочка над кнопкой (у банков и режимов)
        if (b.led >= 0 && b.led < 16) {
            uint8_t st = disp.lights[b.led];
            bool on = st == 2 || (st == 3 && blink);
            CRect l(b.r.getCenter().x - 5, b.r.top - 11, b.r.getCenter().x + 5, b.r.top - 6);
            if (b.code == 57 || b.code == 5 || b.code == 9 || b.code == 61) l.offset(0, 3);    // у трековых — сразу над кнопкой
            dc->setFillColor(on ? b.led_on : CColor(46, 30, 24));
            dc->drawRect(l, kDrawFilled);
        }
        // сама кнопка: резиновая, чуть светлее сверху (стрелки рисуем треугольником поверх)
        auto path = VSTGUI::owned(dc->createRoundRectGraphicsPath(b.r, 2.5));
        if (path) {
            auto g = VSTGUI::owned(CGradient::create(0, 1, down ? CColor(70, 72, 76) : CColor(56, 57, 61), down ? CColor(50, 52, 56) : CColor(30, 31, 34)));
            if (g) dc->fillLinearGradient(path, *g, CPoint(b.r.left, b.r.top), CPoint(b.r.left, b.r.bottom));
            dc->setFrameColor(CColor(6, 6, 7)); dc->setLineWidth(1);
            dc->drawGraphicsPath(path, CDrawContext::kPathStroked);
        }
        if (b.code < 0) {   // Claude (2026-11-17): кнопки окна — подпись внутри
            std::string s = b.code == kMemReset && confirm_drawn ? "Click again to reset" : b.label;
            dc->setFont(lab); dc->setFontColor(b.code == kMemReset && confirm_drawn ? CColor(255, 160, 120) : kText);
            dc->drawString(s.c_str(), b.r, kCenterText);
        }
        if (b.code == 22 || b.code == 23) {
            auto tri = VSTGUI::owned(dc->createGraphicsPath());
            if (tri) {
                CPoint c = b.r.getCenter(); double d = b.code == 22 ? -1 : 1;
                tri->beginSubpath(CPoint(c.x, c.y + d * 5)); tri->addLine(CPoint(c.x - 6, c.y - d * 4));
                tri->addLine(CPoint(c.x + 6, c.y - d * 4)); tri->closeSubpath();
                dc->setFillColor(kText); dc->drawGraphicsPath(tri, CDrawContext::kPathFilled);
            }
        }
    }

    // Claude (2026-11-18): подсказка «куда что класть» поверх дисплея; пути — настоящие, от TsEngine::data_dir()
    // Claude (2026-11-18): подсказка переделана под папку данных рядом с плагином: одна папка, внутри roms/disks/sysex
    //   и nvram.bin; кнопка «Open folder» открывает её в Проводнике/файловом менеджере. Внизу — версия плагина.
    void draw_help(CDrawContext *dc) {
#ifdef _WIN32
        const char *sep = "\\";
#else
        const char *sep = "/";
#endif
        const std::string base = TsEngine::data_dir(), S = sep;
        const std::string lines[] = {
            "WHERE TO PUT FILES                                                   (click anywhere to close)",
            "",
            "Data folder:  " + base,
            TsEngine::data_dir_is_fallback()
                ? "     next to the plugin it is read-only, so this folder is used instead"
                : "     the folder TS10emu next to TS10.vst3  (plugin updates do not touch it)",
            "roms" + S + "    OS:  ts10_305h.bin + ts10_305l.bin   (or ts10_310h/l, ts12_305h/l, ts12-v310-hig/low)",
            "            waves:  901401_u41.bin   901402_u45.bin   901302_u46.bin   901301_u43.bin",
            // Арч (04.12.2026): в подсказке добавлен клик по щели = выбор файла из любого места.
            "disks" + S + "   .img .edt .eft .eda .ede   < > choose, Eject, click slit = pick file",
            "sysex" + S + "   .syx for the SysEx… button;  dumps from TS are saved to  sysex" + S + "received   (TS: MIDI Control SYS-EX=ON)",
            "nvram.bin   synth memory (\"battery\"), shared by all instances;   Reset memory = double-click",
            "",
            // Арч (23.11.2026):Mike просил видеть в подсказке не только версию — имя берём из того же
            // источника, что и вендор VST3 (version.h), чтобы не разъезжалось при ребрендинге.
            std::string("TS-10 / TS-12 emulator  VST3  v") + FULL_VERSION_STR + "  by  " + stringCompanyName,
        };
        CRect r = disp_r; r.inset(4, 4);
        dc->setFillColor(CColor(12, 14, 16, 245)); dc->drawRect(r, kDrawFilled);
        dc->setFrameColor(kVfdOn); dc->setLineWidth(1); dc->drawRect(r, kDrawStroked);
        double y = r.top + 12;
        for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
            dc->setFont(i == 0 ? lab_b : lab);
            const bool dim = lines[i].rfind("     ", 0) == 0 || lines[i].rfind("            ", 0) == 0 || i == 10;
            dc->setFontColor(i == 0 ? kVfdOn : dim ? CColor(160, 162, 166) : kText);
            dc->drawString(lines[i].c_str(), CRect(r.left + 14, y, r.right - 10, y + 14), kLeftText);
            if (i == 2) help_btn = CRect(r.right - 112, y - 2, r.right - 14, y + 15);
            y += 16;
        }
        // кнопка «Open folder» справа от строки с папкой
        dc->setFillColor(CColor(38, 40, 44)); dc->drawRect(help_btn, kDrawFilled);
        dc->setFrameColor(kVfdOn); dc->drawRect(help_btn, kDrawStroked);
        dc->setFont(lab_b); dc->setFontColor(kVfdOn);
        dc->drawString("Open folder", help_btn, kCenterText);
    }
    CRect help_btn;

    // Claude (2026-11-18): открыть папку данных системным файловым менеджером.
    //   Linux — xdg-open (отдельным процессом, ждём его в фоне, чтобы не оставить зомби); Windows — ShellExecuteW.
    static void open_folder(const std::string &dir) {
        namespace fs = std::filesystem;
        std::error_code ec; fs::create_directories(fs::u8path(dir), ec);
#ifdef _WIN32
        ShellExecuteW(nullptr, L"open", fs::u8path(dir).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
        std::thread([dir] {
            pid_t pid;
            char *argv[] = { (char *)"xdg-open", (char *)dir.c_str(), nullptr };
            if (posix_spawnp(&pid, "xdg-open", nullptr, nullptr, argv, environ) == 0) { int st; waitpid(pid, &st, 0); }
        }).detach();
#endif
    }

    // Claude (2026-11-17): окошко дисковода: имя образа (или подсказка), лампочка мотора справа
    void draw_disk(CDrawContext *dc) {
        dc->setFont(lab); dc->setFontColor(kText);
        dc->drawString("Disk", CRect(disk_r.left, disk_r.top - 14, disk_r.right, disk_r.top - 2), kLeftText);
        dc->setFillColor(CColor(5, 5, 6)); dc->drawRect(disk_r, kDrawFilled);
        dc->setFrameColor(CColor(60, 62, 66)); dc->setLineWidth(1); dc->drawRect(disk_r, kDrawStroked);
        std::string s;
        if (note_drawn) s = note;
        else if (disp.disk.empty()) s = "- no disk -";
        else s = std::filesystem::u8path(disp.disk).filename().u8string();
        CRect tr = disk_r; tr.left += 6; tr.right -= 18;
        dc->setFontColor(note_drawn ? CColor(255, 160, 120) : disp.disk.empty() ? CColor(120, 122, 126) : kVfdOn);
        dc->drawString(s.c_str(), tr, kLeftText, true);
        CRect led(disk_r.right - 13, disk_r.getCenter().y - 3, disk_r.right - 5, disk_r.getCenter().y + 3);
        dc->setFillColor(disp.disk_motor ? CColor(90, 230, 120) : CColor(30, 46, 34));
        dc->drawRect(led, kDrawFilled);
    }

    void draw_slider(CDrawContext *dc, const CRect &r, double v, const char *name) {
        dc->setFillColor(CColor(5, 5, 6));
        dc->drawRect(CRect(r.getCenter().x - 4, r.top, r.getCenter().x + 4, r.bottom), kDrawFilled);
        double y = r.bottom - v * r.getHeight();
        CRect k(r.left + 4, y - 11, r.right - 4, y + 11);
        auto path = VSTGUI::owned(dc->createRoundRectGraphicsPath(k, 2));
        if (path) {
            auto g = VSTGUI::owned(CGradient::create(0, 1, CColor(78, 80, 84), CColor(26, 27, 29)));
            if (g) dc->fillLinearGradient(path, *g, CPoint(k.left, k.top), CPoint(k.left, k.bottom));
        }
        dc->setFrameColor(CColor(200, 202, 206)); dc->setLineWidth(1.5);
        dc->drawLine(CPoint(k.left + 2, y), CPoint(k.right - 2, y));
        dc->setFont(lab); dc->setFontColor(kText);
        dc->drawString(name, CRect(r.left - 14, r.bottom + 8, r.right + 14, r.bottom + 20), kCenterText);
    }

    // один символ VFD: сегменты в координатах 12x22, потом наклон и масштаб в ячейку
    void draw_cell(CDrawContext *dc, double x0, double y0, double cw, double ch, uint16_t segs) {
        // Claude (2026-11-17): наклон 0.13 -> 0.09 и символ уже (сегменты 2.0..9.0 вместо 1.5..9.5 из 12):
        //   с прежней геометрией верх наклонной буквы залезал в соседнюю ячейку, слова «слипались» (замечание Mike)
        const double sx = cw / 12.0, sy = ch / 22.0, slant = 0.09;
        auto P = [&](double u, double v) { return CPoint(x0 + (u + (18 - v) * slant) * sx, y0 + v * sy); };
        auto poly = [&](std::initializer_list<std::pair<double, double>> pts, bool on) {
            auto p = VSTGUI::owned(dc->createGraphicsPath());
            if (!p) return;
            bool first = true;
            for (auto &q : pts) { if (first) p->beginSubpath(P(q.first, q.second)); else p->addLine(P(q.first, q.second)); first = false; }
            p->closeSubpath();
            if (on) {   // мягкое свечение вокруг горящего сегмента
                dc->setFrameColor(kVfdGlow); dc->setLineWidth(2.2);
                dc->drawGraphicsPath(p, CDrawContext::kPathStroked);
            }
            dc->setFillColor(on ? kVfdOn : kVfdOff);
            dc->drawGraphicsPath(p, CDrawContext::kPathFilled);
        };
        const double t = 0.75, g = 0.35, xl = 2.0, xr = 9.0, xc = 5.5, yt = 2.0, ym = 9.5, yb = 17.0;
        auto h = [&](int bit, double a, double b, double y) {
            poly({ {a, y}, {a + t, y - t}, {b - t, y - t}, {b, y}, {b - t, y + t}, {a + t, y + t} }, segs >> bit & 1);
        };
        auto v = [&](int bit, double x, double a, double b) {
            poly({ {x, a}, {x + t, a + t}, {x + t, b - t}, {x, b}, {x - t, b - t}, {x - t, a + t} }, segs >> bit & 1);
        };
        auto d = [&](int bit, double ax, double ay, double bx, double by) {
            double dx = bx - ax, dy = by - ay, len = std::sqrt(dx * dx + dy * dy), nx = -dy / len * 0.55, ny = dx / len * 0.55;
            poly({ {ax + nx, ay + ny}, {bx + nx, by + ny}, {bx - nx, by - ny}, {ax - nx, ay - ny} }, segs >> bit & 1);
        };
        h(0, xl + g, xr - g, yt);            // верх
        v(1, xr, yt + g, ym - g);            // правый верх
        v(2, xr, ym + g, yb - g);            // правый низ
        h(3, xl + g, xr - g, yb);            // низ
        v(4, xl, ym + g, yb - g);            // левый низ
        v(5, xl, yt + g, ym - g);            // левый верх
        h(6, xl + g, xc - g, ym);            // середина слева
        h(7, xc + g, xr - g, ym);            // середина справа
        v(8, xc, yt + g, ym - g);            // центр верх
        v(9, xc, ym + g, yb - g);            // центр низ
        d(10, xl + 1.4, yb - 1.4, xc - 0.9, ym + 1.1);   // диагональ лево-низ
        d(11, xl + 1.4, yt + 1.4, xc - 0.9, ym - 1.1);   // лево-верх
        d(12, xr - 1.4, yt + 1.4, xc + 0.9, ym - 1.1);   // право-верх
        d(13, xr - 1.4, yb - 1.4, xc + 0.9, ym + 1.1);   // право-низ
        // точка и подчёркивание
        CPoint dp = P(xr + 1.3, yb);
        dc->setFillColor(segs >> 14 & 1 ? kVfdOn : kVfdOff);
        dc->drawEllipse(CRect(dp.x - 0.8 * sx, dp.y - 0.8 * sx, dp.x + 0.8 * sx, dp.y + 0.8 * sx), kDrawFilled);
        poly({ {xl - 0.6, 19.6}, {xr + 0.6, 19.6}, {xr + 0.6, 20.6}, {xl - 0.6, 20.6} }, segs >> 15 & 1);
    }

    void draw_display(CDrawContext *dc) {
        // рамка и стекло
        auto frame = VSTGUI::owned(dc->createRoundRectGraphicsPath(disp_r, 6));
        if (frame) { dc->setFillColor(CColor(10, 10, 11)); dc->drawGraphicsPath(frame, CDrawContext::kPathFilled); }
        auto glass = VSTGUI::owned(dc->createRoundRectGraphicsPath(glass_r, 3));
        if (glass) { dc->setFillColor(kGlass); dc->drawGraphicsPath(glass, CDrawContext::kPathFilled); }
        // Claude (2026-11-17): высота символа 50 -> 40, зазор строк 6 -> 14 (как было в 3.1, те исходники потерялись)
        // Claude (2026-11-18): высота символа 40→22, зазор строк 14→10 — Mike: «символы слишком высокие».
        //   По фото живого TS высота ≈ 1,2–1,3 шага символа; было ≈ 2,8, стало ≈ 1,55 (чуть выше — читаемость)
        const double cw = (glass_r.getWidth() - 16) / 40.0, ch = 22, gap = 10;
        const double y0 = glass_r.top + (glass_r.getHeight() - 2 * ch - gap) / 2;
        for (int row = 0; row < 2; row++)
            for (int c = 0; c < 40; c++) {
                unsigned char chr = (unsigned char)disp.text[row][c];
                uint16_t s = (chr >= 0x20 && chr < 0x80) ? kFont[chr - 0x20] : 0;
                uint8_t a = disp.attr[row][c];
                if (a & 1) s |= 0x8000;
                if ((a & 2) && blink) s = (a & 1) ? (s & 0x7fff) : 0;   // мигание как в MAME
                draw_cell(dc, glass_r.left + 8 + c * cw, y0 + row * (ch + gap), cw, ch, s);
            }
        if (!disp.status.empty()) {
            dc->setFont(lab); dc->setFontColor(CColor(255, 160, 120));
            dc->drawString(disp.status.c_str(), CRect(disp_r.left, disp_r.bottom - 40, disp_r.right, disp_r.bottom - 28), kCenterText);
        }
    }

    void set_vol_from(const CPoint &p) {
        double v = (vol_r.bottom - p.y) / vol_r.getHeight();
        plug->edit_volume(v); invalid();
    }
};

Editor::Editor(Plugin *p) : VSTGUIEditor(p), plug(p) {
    ViewRect r(0, 0, W, H); setRect(r);
}

// Арч (27.11.2026): РУЧНОЙ МАСШТАБ ПАНЕЛИ. Майк: «сделай масштаб, чтобы потянул за угол оно
//   изменило размер»; вариант «автозум под разрешение» (был собран утром 27.11) Майк отверг —
//   убран полностью, включая XRandR/EnumDisplayMonitors. База — панель W×H при z=1.0 (как в
//   релизе 1.0.0.0); CFrame::setZoom масштабирует холст и сам ресайзит окно; панель рисуется
//   вектором, поэтому при зуме шрифты перерисовываются крупнее, а не растягиваются битмапом
//   (замерено 27.11: Sobel-резкость 1.33-зума на уровне 1×). Два пути изменения размера:
//   1) ручка-грип в правом нижнем углу панели (PanelView::onMouseDown/onMouseMoved);
//   2) рамка окна хоста: canResize→kCanResize, хост зовёт onSize, ширина превращается в зум.
//   Коридор 0.6..3.0. Запоминание размера — ПО ПРОЕКТУ (Mike 27.11 «вариант 1»): apply_zoom пишет
//   значение в экземпляр (Plugin::ui_zoom), getState уносит его в state v5 — у проекта свой размер,
//   переехал в другой DAW — приехал с ним. Повторное открытие окна в той же сессии берёт значение
//   экземпляра. TS10_ZOOM — стартовый рубильник (стены приёмки), важнее проекта.
//   Пробовали/отклонили: автозум «под разрешение» (Mike: «очень тупая идея»), глобальный файл
//   настроек (свяжет проекты одним размером), слайдер зума в UI (не просили).
static double clamp_zoom(double z) {
    if (z < 0.6) z = 0.6;
    if (z > 3.0) z = 3.0;
    return z;
}
// Начальный зум нового окна: рубильник > проект (было setState) > нет данных = 1.0.
static double start_zoom(Plugin *plug) {
    if (const char* e = getenv("TS10_ZOOM")) {
        double v = atof(e);
        if (v >= 0.5 && v <= 4.0) return clamp_zoom(v);
    }
    double s = plug->ui_zoom();
    return s > 0 ? clamp_zoom(s) : 1.0;
}

bool PLUGIN_API Editor::open(void *parent, const PlatformType &type) {
    if (frame) return false;
    CRect size(0, 0, W, H);
    frame = new CFrame(size, this);
#if SMTG_OS_LINUX
    // Арч (25.11.2026): ПИН X-СОЕДИНЕНИЯ. VSTGUI при закрытии последнего окна плагина делает
    //   xcb_disconnect (x11platform.cpp useCount→0), при следующем открытии — новый xcb_connect.
    //   libcairo кэширует «экран» по указателю соединения: новый указатель садится в ту же память,
    //   cairo берёт из кэша чужой экран и валит хост assert'ом !"reached" (cairo-xcb-screen.c:219,
    //   SIGABRT — три вылета Reaper 25.11 и 100% повтор на 2-й итерации в Xvfb-стенде).
    //   Приём: поднимаем счётчик VSTGUI на 1 навсегда (exit() никогда не вызываем) —
    //   соединение живёт до выгрузки плагина, disconnect'а нет, кэшу протухать нечему.
    //   Пробовали/отклонили: патчить vendored VSTGUI (не переживает чистый FetchContent-клон)
    //   и трогать системный cairo (запрет Майка на системные правки). DISPLAY отсутствует — не лезем.
    static const bool xconn_pin = [] {
        if (getenv("DISPLAY")) X11::RunLoop::init();
        return true;
    }();
    (void)xconn_pin;
    // Claude: на Linux VSTGUI нужен цикл событий хоста, иначе падение в xcb (проверено в Xvfb).
    //   SDK 3.8 берёт его из контекста фабрики; если хост его не дал — пробуем из IPlugFrame.
    //   И обязательно передаём X11::FrameConfig: без него VSTGUI не открывает соединение с X.
    auto lf = getPlatformFactory().asLinuxFactory();
    if (lf && !lf->getRunLoop() && plugFrame) Steinberg::Linux::setupVSTGUIRunloop(plugFrame);
    X11::FrameConfig cfg;
    if (lf) cfg.runLoop = lf->getRunLoop();
    frame->open(parent, type, &cfg);
#else
    frame->open(parent, type);
#endif
    panel = new PanelView(size, plug);
    frame->addView(panel);
    // Арч (27.11.2026): ручной зум — панель через zoom_cb сообщает новый зум (перетаскивание угла);
    //   начальный зум = start_zoom (рубильник TS10_ZOOM > проект). setZoom сам ресайзит окно; SDK после возврата
    //   из open() читает frame->getWidth()/getHeight() и сам сообщает хосту размер (resizeView,
    //   vstguieditor.cpp:172-175). Координаты мыши VSTGUI пересчитывает обратной трансформацией.
    panel->zoom_cb = [this](double z) { apply_zoom(z, true); };
    if (double z0 = start_zoom(plug); z0 != 1.0)
        apply_zoom(z0, false);
    // Арч (27.11.2026): хост мог загрузить пресет/проект со зумом на ЖИВОМ окне (setState — поток
    //   хоста, VSTGUI трогать нельзя) — запрос лежит в экземпляре, применяем здесь, на GUI-потоке.
    //   notify_host=true: окно меняет размер «не от пользователя», рамку хоста надо подтянуть.
    timer = makeOwned<CVSTGUITimer>([this](CVSTGUITimer *) {
        if (double z = plug->take_state_zoom(); z > 0) apply_zoom(z, true);
        if (panel) panel->tick();
    }, 40, true);
    return true;
}

void PLUGIN_API Editor::close() {
    timer = nullptr;
    panel = nullptr;
    if (frame) { frame->forget(); frame = nullptr; }
}

// Арч (27.11.2026): применить зум; notify_host — сказать ли хосту про фактический размер.
//   notify_host=false при open() (SDK сам доложит размер после open) и в onSize (там хост
//   в процессе своего ресайза; отвечаем resizeView'ом, чтобы окно «прилипло» к кратному
//   пропорции — иначе хост оставит рамку растянутую по высоте).
void Editor::apply_zoom(double z, bool notify_host) {
    z = clamp_zoom(z);
    if (!frame) return;
    if (frame->getZoom() != z && !frame->setZoom(z)) return;   // setZoom может отказать — остаёмся на старом
    double zz = frame->getZoom();
    plug->set_ui_zoom(zz);   // Арч (27.11.2026): запомнить экземпляру — уйдёт в проект (getState v5)
                             //   и повторное открытие окна в этой сессии возьмёт это же значение
    ViewRect r(0, 0, (int32)(W * zz + 0.5), (int32)(H * zz + 0.5));
    setRect(r);
    if (notify_host && plugFrame) plugFrame->resizeView(this, &r);
}

Steinberg::tresult PLUGIN_API Editor::onSize(Steinberg::ViewRect *newSize) {
    // Хост ресайзнул окно (тянул рамку окна): в зум уходит ШИРИНА, высота игнорируется —
    //   зум пропорциональный, панель не должен «растягивать» по вертикали.
    if (!newSize) return Steinberg::kResultFalse;
    apply_zoom((double)newSize->getWidth() / (double)W, true);
    return Steinberg::kResultTrue;
}

Steinberg::tresult PLUGIN_API Editor::checkSizeConstraint(Steinberg::ViewRect *rect) {
    // Чтобы хост при ресайзе «знал» коридор 0.6..3.0 и пропорции (вызывается до onSize).
    if (!rect) return Steinberg::kResultFalse;
    double z = clamp_zoom((double)rect->getWidth() / (double)W);
    rect->right = rect->left + (int32)(W * z + 0.5);    // Арч 27.11: у ViewRect нет setWidth — поля открыты
    rect->bottom = rect->top + (int32)(H * z + 0.5);
    return Steinberg::kResultTrue;
}

} // namespace Ts10Vst
