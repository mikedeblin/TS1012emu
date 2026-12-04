// Claude (2026-11-16): двигатель плагина TS-10, см. ts_engine.h
#include "ts_engine.h"
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <dlfcn.h>
#endif
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <ctime>
#include <thread>
#include <algorithm>
#include <iterator>

std::atomic<int> TsEngine::instances{0};

// Claude (2026-11-17): частота выхода OTTO теперь берётся у машины (ts->sample_rate(): кварц 30,47618 МГц / 2 / 512 = 29 762 Гц),
//   было 31 250 (16 МГц, как в MAME) — эмулятор играл на ~1 полутон выше

TsEngine::TsEngine() {
    // Claude (2026-11-18): экземпляров может быть сколько угодно — у каждой машины свой контекст 68000
    //   (CpuScope в ts10.cpp). Раньше работал только первый: ядро Musashi одно на процесс.
    instances.fetch_add(1);
    owner = true;
    std::memset(disp.attr, 0, sizeof disp.attr);
    std::memset(disp.lights, 0, sizeof disp.lights);
    for (auto &row : disp.text) { std::memset(row, ' ', 40); row[40] = 0; }
    // Арч (25.11.2026): заморозка тихих машин и реакция на bypass (смысл — у set_bypass в ts_engine.h).
    //   TS10_FREEZE=0 выключает сон: офлайн-рендерам и смоукам нужен полный ход машины (побитовый эталон).
    const char *fz = std::getenv("TS10_FREEZE");
    freeze_enabled = !(fz && fz[0] == '0');
}

static int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

TsEngine::~TsEngine() {
    // Claude (2026-11-18): сначала остановить фоновый прогон машины
    idle_stop = true;
    if (idle.joinable()) idle.join();
    { std::lock_guard<std::mutex> g(rxmx); sx_got_ms = 0; }   // Claude: недописанный приём SysEx — сохранить сейчас
    flush_received();
    // Claude (2026-11-17): батарейка — финальная запись; дискета — дописать изменения в файл образа.
    //   Аудиопоток к этому моменту остановлен хостом, машину трогать можно.
    if (battery.joinable()) {
        { std::lock_guard<std::mutex> g(bmx); bstop = true; }
        bcv.notify_all();
        battery.join();
    }
    if (ts && running) {
        battery_write(ts->save_nvram());
        if (ts->fdc.has_disk()) ts->fdc.save();
    }
    delete ts;
    instances.fetch_sub(1);
}

// Claude (2026-11-18): путь к самому плагину. Linux — dladdr, Windows — GetModuleFileNameW (UTF-8 через fs::path)
std::string TsEngine::module_path() {
    namespace fs = std::filesystem;
#ifdef _WIN32
    HMODULE m = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(void *)&TsEngine::module_path, &m)) {
        static wchar_t buf[32768];
        DWORD n = GetModuleFileNameW(m, buf, 32768);
        if (n > 0 && n < 32768) return fs::path(std::wstring(buf, n)).u8string();
    }
#else
    Dl_info info;
    if (dladdr((void *)&TsEngine::module_path, &info) && info.dli_fname) return info.dli_fname;
#endif
    return {};
}

// Claude (2026-11-18): можно ли писать в папку (создать её и пробный файл). ПОЧЕМУ проверяем делом, а не по
//   правам: на Windows права в Program Files и на сетевых дисках по флагам не угадать
static bool writable_dir(const std::filesystem::path &d) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(d, ec);
    if (!fs::is_directory(d, ec)) return false;
    const fs::path t = d / ".ts10emu_write_test";
    { std::ofstream f(t, std::ios::binary); if (!f) return false; f << "ok"; if (!f) return false; }
    fs::remove(t, ec);
    return true;
}

// Claude (2026-11-18): папка рядом с плагином: <где лежит TS10.vst3>/TS10emu. В бандле файл модуля лежит в
//   TS10.vst3/Contents/<arch>/ — поднимаемся на три уровня; одиночный .vst3-файл (старый вид на Windows) — рядом.
//   ОТКЛОНЕНО: внутри TS10.vst3 — при обновлении плагин заменяют целиком, ROM/дискеты/батарейка пропали бы.
static std::filesystem::path beside_plugin_dir() {
    namespace fs = std::filesystem;
    const std::string m = TsEngine::module_path();
    if (m.empty()) return {};
    fs::path p = fs::u8path(m).parent_path();
    if (p.parent_path().filename() == "Contents") p = p.parent_path().parent_path().parent_path();
    return p / "TS10emu";
}

struct DataDirChoice { std::string dir; bool fallback = false; };
static const DataDirChoice &data_dir_choice() {
    // вычисляется один раз за жизнь процесса (static — потокобезопасно)
    static const DataDirChoice c = [] {
        namespace fs = std::filesystem;
        DataDirChoice r;
        const fs::path b = beside_plugin_dir();
        if (!b.empty() && writable_dir(b)) r.dir = b.u8string();
        else { r.dir = TsEngine::legacy_dir(); r.fallback = true; }
        // подпапки сразу — чтобы было видно, куда что класть; и короткая памятка внутри
        std::error_code ec;
        for (const char *s : { "roms", "disks", "sysex" }) fs::create_directories(fs::u8path(r.dir) / s, ec);
        const fs::path readme = fs::u8path(r.dir) / "README.txt";
        if (!fs::exists(readme, ec)) {
            std::ofstream f(readme, std::ios::binary);
#ifdef _WIN32
            const std::string S = "\\", NL = "\r\n";
#else
            const std::string S = "/", NL = "\n";
#endif
            f << "TS-10/TS-12 emulator data folder" << NL
              << "roms" << S << "   OS: ts10_305h.bin + ts10_305l.bin (or ts10_310h/l, ts12_305h/l, ts12-v310-hig/low)" << NL
              << "        waves: 901401_u41.bin 901402_u45.bin 901302_u46.bin 901301_u43.bin" << NL
              << "disks" << S << "  disk images .img .edt .eft .eda .ede" << NL
              << "sysex" << S << "  .syx files to send; dumps from TS are saved to sysex" << S << "received" << NL
              << "nvram.bin  synth memory (\"battery\"), shared by all plugin instances" << NL;
        }
        return r;
    }();
    return c;
}
std::string TsEngine::data_dir() { return data_dir_choice().dir; }
bool TsEngine::data_dir_is_fallback() { return data_dir_choice().fallback; }

// Claude (2026-11-17): старое место данных. ПОЧЕМУ ~/.local/share/TS10emu: там уже лежали roms/
// Claude (2026-11-18): Windows — %APPDATA%\TS10emu (берём у системы, SHGetKnownFolderPath). ВСЕ пути внутри
//   плагина — строки UTF-8; в файловые функции идут только через fs::u8path. ПОЧЕМУ: на Windows узкие пути —
//   в кодировке ANSI, и папка пользователя с кириллицей («C:\Users\Михаил») иначе не открылась бы.
//   ЧТО ОТКЛОНИЛИ: getenv("APPDATA") — тоже ANSI, кириллица теряется.
//   С 0.6.1 это запасное место: пишем сюда, только если рядом с плагином нельзя; читаем ROM и батарейку
//   отсюда, если в новой папке их ещё нет (чтобы после обновления всё работало без переноса файлов).
std::string TsEngine::legacy_dir() {
    namespace fs = std::filesystem;
#ifdef _WIN32
    PWSTR w = nullptr;
    fs::path base = L".";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &w)) && w) base = w;
    if (w) CoTaskMemFree(w);
    return (base / "TS10emu").u8string();
#else
    const char *h = getenv("HOME");
    return (fs::path(h ? h : ".") / ".local/share/TS10emu").u8string();
#endif
}
std::string TsEngine::disks_dir() { return (std::filesystem::u8path(data_dir()) / "disks").u8string(); }
std::string TsEngine::sysex_dir() { return (std::filesystem::u8path(data_dir()) / "sysex").u8string(); }
std::string TsEngine::battery_path() { return (std::filesystem::u8path(data_dir()) / "nvram.bin").u8string(); }

// Claude (2026-11-18): замена файла поверх старого. На Windows std::rename/_wrename не перезаписывает
//   существующий файл — берём MoveFileExW(REPLACE_EXISTING); на Linux rename и так атомарный.
static bool replace_file(const std::filesystem::path &from, const std::filesystem::path &to) {
#ifdef _WIN32
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec; std::filesystem::rename(from, to, ec); return !ec;
#endif
}

// Claude (2026-11-17): запись батарейки — во временный файл и переименование, чтобы при падении DAW
//   посередине записи не остаться с обрезанным файлом
void TsEngine::battery_write(const std::vector<uint8_t> &nv) {
    namespace fs = std::filesystem;
    if (nv.empty() || nv == battery_saved) return;
    std::error_code ec;
    fs::create_directories(fs::u8path(data_dir()), ec);
    const fs::path dst = fs::u8path(battery_path()), tmp = fs::u8path(battery_path() + ".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        f.write((const char *)nv.data(), (std::streamsize)nv.size());
        if (!f) return;
    }
    if (replace_file(tmp, dst)) battery_saved = nv;
}

// раз в 30 с: берём последнюю копию NVRAM (её снимает аудиопоток раз в ~0,5 с) и пишем, если изменилась
void TsEngine::battery_loop() {
    std::unique_lock<std::mutex> lk(bmx);
    while (!bstop) {
        bcv.wait_for(lk, std::chrono::seconds(30), [this] { return bstop; });
        if (bstop) break;
        lk.unlock();
        std::vector<uint8_t> nv;
        { std::lock_guard<std::mutex> g(mx); nv = last_nvram; }
        battery_write(nv);
        lk.lock();
    }
}

void TsEngine::insert_disk(const std::string &path) {
    std::lock_guard<std::mutex> g(mx);
    disk_req = 1; disk_req_path = path;
    last_gui_ms = now_ms();   // Арч (25.11.2026): все запросы GUI будят машину (снам нельзя есть очереди вслепую)
}
void TsEngine::eject_disk() {
    std::lock_guard<std::mutex> g(mx);
    disk_req = 2;
    last_gui_ms = now_ms();
}
void TsEngine::reset_memory() {
    std::lock_guard<std::mutex> g(mx);
    mem_reset_req = true;
    last_gui_ms = now_ms();
}

bool TsEngine::boot(const std::vector<std::string> &rom_dirs) {
    namespace fs = std::filesystem;
    // Claude (2026-11-17): хост может вызвать initialize повторно (валидатор: Terminate/Initialize) —
    //   машина уже работает, второй раз не грузим (раньше тут терялась память и падал поток батарейки)
    if (running) return true;
    // Claude: имена файлов ОС — как в MAME и в дампе; первая найденная пара выигрывает
    static const char *pairs[][2] = {
        { "ts10_305h.bin", "ts10_305l.bin" }, { "ts10_310h.bin", "ts10_310l.bin" },
        { "ts12_305h.bin", "ts12_305l.bin" }, { "ts12-v310-hig.bin", "ts12-v310-low.bin" },
    };
    for (auto &dir : rom_dirs) {
        for (auto &p : pairs) {
            fs::path h = fs::u8path(dir) / p[0], l = fs::u8path(dir) / p[1];
            if (!fs::exists(h) || !fs::exists(l)) continue;
            ts = new Ts10();
            // Арч (30.11.2026): модель по имени ОС-пары — банки S8/S9 = RAM (TS-10) или ROM (TS-12).
            // Тот же признак, что ниже рисует disp.model. См. sample_word в ts10.cpp (T4).
            ts->ts12 = std::string(p[0]).rfind("ts12", 0) == 0;
            if (!ts->load_os(h.u8string(), l.u8string())) { delete ts; ts = nullptr; continue; }
            ts->log_unknown = false;
            // Арч (24.11.2026): причина теперь конкретная (какой файл / CRC) — wave_error;
            // дублируем в stderr — на дисплей 2x40 длинная строка влезает не целиком
            if (!ts->load_default_waves(dir)) {
                std::lock_guard<std::mutex> g(mx);
                disp.status = ts->wave_error.empty() ? "Wave ROMs missing in " + dir : ts->wave_error;
                fprintf(stderr, "TS10: %s\n", disp.status.c_str());
            }
            ts->set_pot(3, volume.load());
            // Claude (2026-11-17): батарейка — память из прошлого сеанса (если проект принесёт свою, setState её заменит)
            {
                // Claude (2026-11-18): в новой папке батарейки ещё нет — берём из старого места (один раз;
                //   дальше она пишется уже в новую папку)
                fs::path bp = fs::u8path(battery_path());
                const fs::path old = fs::u8path(legacy_dir()) / "nvram.bin";
                std::error_code bec;
                if (!fs::exists(bp, bec) && fs::exists(old, bec)) bp = old;
                std::ifstream f(bp, std::ios::binary);
                std::vector<uint8_t> nv((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                if (!nv.empty() && ts->load_nvram(nv)) { battery_saved = nv; last_nvram = nv; }
            }
            ts->reset();
            frames_since_reset = 0; wheels_sent = false;
            // Claude (2026-11-18): всё, что TS отдаёт в MIDI Out как SysEx, собираем и пишем в файл.
            //   ПОЧЕМУ в файл: SysEx наружу из VST3 почти ни один хост не принимает — иначе его не достать
            ts->midi_out = [this](uint8_t b) {
                if (b >= 0xF8) { outq_rt++; return; }        // реалтайм может влезать внутрь SysEx; для N1 отброшен (ts_engine.h)
                // Арч (04.12.2026): N1 — всё, что машина послала в UART, уходит хосту (окно и штамп — ts_engine.h)
                if (pumping) {
                    std::lock_guard<std::mutex> g(mx_out);
                    if (outq.size() < 65536) outq.emplace_back(cur_sample, b); else outq_drop++;
                }
                learn_byte(b);   // Арч (25.11.2026): машина сама объявляет выбор тембра — ловим (см. ts_engine.h)
                if (b == 0xF0) { sx_cur.assign(1, b); sx_in = true; return; }
                if (!sx_in) return;
                if (b & 0x80 && b != 0xF7) { sx_in = false; return; }   // оборванное сообщение — выбросить
                sx_cur.push_back(b);
                if (b == 0xF7) {
                    sx_in = false;
                    std::lock_guard<std::mutex> g(rxmx);
                    sx_got.insert(sx_got.end(), sx_cur.begin(), sx_cur.end()); sx_got_n++;
                    sx_got_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                }
            };
            running = true;
            battery = std::thread(&TsEngine::battery_loop, this);
            idle = std::thread(&TsEngine::idle_loop, this);
            { std::lock_guard<std::mutex> g(mx); disp.model = std::string(p[0]).rfind("ts12", 0) == 0 ? "TS-12" : "TS-10"; }
            return true;
        }
    }
    std::lock_guard<std::mutex> g(mx);
    // Claude: пишем, чего именно не хватает — у Mike сначала лежали только волновые ROM, а ОС не было
    disp.status = "OS ROM not found: need ts10_305h.bin + ts10_305l.bin (or ts10_310h/l, ts12-v310-hig/low) in ~/.local/share/TS10emu/roms";
    return false;
}

void TsEngine::press(int code, bool down) {
    std::lock_guard<std::mutex> g(mx);
    buttons.push_back({ code, down });
    last_gui_ms = now_ms();   // Арч (25.11.2026): после клика не даём машине уснуть, пока панель дорисует
}

void TsEngine::set_volume(double v) {
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    volume = (int)(v * 1000.0);
}

void TsEngine::snapshot(TsDisplay &d) {
    std::lock_guard<std::mutex> g(mx);
    d = disp;
}

std::vector<uint8_t> TsEngine::nvram() {
    std::lock_guard<std::mutex> g(mx);
    return last_nvram;
}

void TsEngine::restore_nvram(const std::vector<uint8_t> &d) {
    std::lock_guard<std::mutex> g(mx);
    pending_nvram = d; nvram_dirty = true;
    last_gui_ms = now_ms();   // Арч (25.11.2026): открытие проекта — машине работать, не спать
}

// Claude: применяем то, что пришло из других потоков, — только здесь, в аудиопотоке
void TsEngine::apply_pending() {
    std::vector<std::pair<int, bool>> b;
    std::vector<uint8_t> nv; bool nvd = false;
    int dreq = 0; std::string dpath; bool mreset = false;
    Sel sl; bool slreq = false;                                // Арч (25.11.2026): выбор тембра из setState
    {
        std::lock_guard<std::mutex> g(mx);
        b.swap(buttons);
        if (nvram_dirty) { nv.swap(pending_nvram); nvd = true; nvram_dirty = false; }
        dreq = disk_req; disk_req = 0; dpath = disk_req_path;
        mreset = mem_reset_req; mem_reset_req = false;
        if (sel_req) { sl = sel_pending; slreq = true; sel_req = false; }
    }
    if (nvd && ts->load_nvram(nv)) machine_reset();   // проект открыт — перезапуск с его памятью
    // Арч (25.11.2026): кладём выбор и взводим повтор ПОСЛЕ machine_reset — счётчик 4,7 с должен считаться
    //   от нового старта (иначе промахнёмся: повторы бывают и при смене дискеты без сброса).
    if (slreq) {
        std::lock_guard<std::mutex> g(selmx);
        sel = sl;
        replay_armed = (sel.prog >= 0 && sel.ch >= 0);
    }
    // Claude (2026-11-17): сброс памяти = нули во всю NVRAM и перезапуск; ОС сама её инициализирует
    if (mreset) {
        std::vector<uint8_t> z(ts->save_nvram().size(), 0);
        ts->load_nvram(z); machine_reset();
    }
    // Claude (2026-11-17): дисковод. insert_disk сам дописывает старую дискету, если на неё писали
    if (dreq == 1) {
        if (ts->insert_disk(dpath)) disk_path = dpath;
        else { disk_path.clear(); std::lock_guard<std::mutex> g(mx); disp.status = "Cannot read disk image: " + dpath; }
    } else if (dreq == 2) { ts->eject_disk(); disk_path.clear(); }
    for (auto &x : b) ts->panel_button(x.first, x.second);
    ts->set_pot(3, volume.load());
}

void TsEngine::pull_display() {
    std::lock_guard<std::mutex> g(mx);
    std::memcpy(disp.text, ts->vfd.text, sizeof disp.text);
    std::memcpy(disp.attr, ts->vfd.attr, sizeof disp.attr);
    std::memcpy(disp.lights, ts->lights, sizeof disp.lights);
    disp.disk = disk_path;
    disp.disk_motor = ts->fdc.motor && ts->fdc.has_disk();
    // Claude: копия NVRAM для getState — раз в ~0.5 с, а не на каждый блок (это 192 КБ)
    if (++nvram_counter >= 40) {
        nvram_counter = 0; last_nvram = ts->save_nvram();
        // Claude (2026-11-17): на дискету писали и мотор встал — дописываем образ на диск компьютера.
        //   ПОЧЕМУ не сразу: ОС пишет файл пачкой секторов; ждём конца, чтобы не писать 800 КБ много раз.
        //   (Запись идёт в аудиопотоке, но редко — только после сохранения на дискету.)
        if (ts->fdc.dirty && !ts->fdc.motor) ts->fdc.save();
    }
}

void TsEngine::run_until(size_t frames) {
    while (fifo.size() / 2 < frames) {
        ts->run(16000);   // 1 мс процессора ≈ 31 кадр OTTO
        for (float x : ts->audio) fifo.push_back(x);
        frames_since_reset += ts->audio.size() / 2;
        // Арч (25.11.2026): метка «на выходе машины был звук» (порог −110 дБ — ниже только шум квантования;
        //   хвосты реверов пересчитываются по ней до полного угасания). По ней can_freeze решает о тишине.
        for (float x : ts->audio) if (x < -1e-6f || x > 1e-6f) { last_sound_frame = frames_since_reset; break; }
        ts->audio.clear();
        check_wheels();
        check_replay();   // Арч (25.11.2026): тембр из проекта — после «колёс» (см. ts_engine.h)
        feed_sysex();
    }
}

// Claude (2026-11-18): SysEx из файла — разбор в потоке GUI, сама подача — в потоке машины (feed_sysex)
int TsEngine::send_sysex_file(const std::string &path, std::string &err) {
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) { err = "Cannot open file"; return 0; }
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<std::vector<uint8_t>> msgs;
    for (size_t i = 0; i < d.size(); i++) {
        if (d[i] != 0xF0) continue;
        size_t j = i + 1;
        while (j < d.size() && d[j] != 0xF7 && !(d[j] & 0x80)) j++;
        if (j < d.size() && d[j] == 0xF7) { msgs.emplace_back(d.begin() + i, d.begin() + j + 1); i = j; }
    }
    if (msgs.empty()) { err = "No SysEx in file"; return 0; }
    std::lock_guard<std::mutex> g(mx);
    for (auto &m : msgs) sx_out.push_back(std::move(m));
    last_gui_ms = now_ms();   // Арч (25.11.2026): очередь SysEx — тоже работа, не спать
    return (int)msgs.size();
}

// Claude (2026-11-18): подать следующее сообщение, когда предыдущее ушло «по проводу» (31 250 бод — темп
//   задаёт эмулированный DUART) и прошло ещё 60 мс. ПОЧЕМУ пауза: TS после каждого сообщения дампа что-то
//   пишет в память; с живого компа банки тоже шлют с паузой. ЧТО ОТКЛОНИЛИ: всё сразу в провод — длинный
//   банк может переполнить буфер ОС, а проверить это без живой машины нельзя.
void TsEngine::feed_sysex() {
    if (frames_since_reset < (uint64_t)(4.6 * ts->sample_rate())) return;   // ОС ещё грузится
    if (ts->duart.rx_pending(0) || frames_since_reset < sx_next_frame) return;
    std::vector<uint8_t> m;
    {
        std::lock_guard<std::mutex> g(mx);
        if (sx_out.empty()) return;
        m.swap(sx_out.front()); sx_out.pop_front();
    }
    for (uint8_t b : m) ts->duart.rx_byte(0, b);
    // пауза отсчитывается от конца передачи: длина сообщения в кадрах при 3125 байт/с + 60 мс
    sx_next_frame = frames_since_reset + (uint64_t)((m.size() / 3125.0 + 0.06) * ts->sample_rate());
}

// Claude (2026-11-18): принятое от TS пишем в sysex/received/ГГГГ-ММ-ДД_ЧЧ-ММ-СС.syx, когда TS замолчал на 1,5 с
//   (дамп банка — много сообщений подряд, пусть будет один файл)
void TsEngine::flush_received() {
    std::vector<uint8_t> d; int n = 0;
    {
        std::lock_guard<std::mutex> g(rxmx);
        if (sx_got.empty() || now_ms() - sx_got_ms < 1500) return;
        d.swap(sx_got); n = sx_got_n; sx_got_n = 0;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir = fs::u8path(sysex_dir()) / "received";
    fs::create_directories(dir, ec);
    std::time_t t = std::time(nullptr); char nm[64];
    std::strftime(nm, sizeof nm, "%Y-%m-%d_%H-%M-%S", std::localtime(&t));
    fs::path p = dir / (std::string(nm) + ".syx");
    for (int k = 2; fs::exists(p, ec); k++) p = dir / (std::string(nm) + "_" + std::to_string(k) + ".syx");
    std::ofstream f(p, std::ios::binary);
    f.write((const char *)d.data(), (std::streamsize)d.size());
    std::lock_guard<std::mutex> g(mx);
    // коротко — окошко узкое; полный путь есть в подсказке (клик по логотипу)
    notice = f ? "SysEx saved: " + p.stem().u8string().substr(11) + " (" + std::to_string(n) + ")"
               : "Cannot write sysex/received";
}

std::string TsEngine::take_notice() {
    std::lock_guard<std::mutex> g(mx);
    std::string s; s.swap(notice); return s;
}

// Claude (2026-11-17/18): «колёса в покое» один раз после загрузки ОС (вынесено из run_until — нужно и фоновому потоку)
void TsEngine::check_wheels() {
    // Claude (2026-11-17): ПОЧЕМУ: после запуска TS играл как с поднятым колесом модуляции (замечание Mike).
    //   Гипотеза «значение колеса живёт в RAM и возвращается с батарейкой» тестом ОПРОВЕРГНУТА; вероятнее —
    //   сообщения хоста, пришедшие, пока ОС грузится. Шлём то, что прислала бы клавиатура с колёсами в покое.
    //   Pitch bend 64 безвреден с 0.4.6 (колесо высоты, АЦП 0, стоит в мёртвой зоне — тот же центр).
    if (!wheels_sent && frames_since_reset > (uint64_t)(4.5 * ts->sample_rate())) {
        wheels_sent = true;
        for (int ch = 0; ch < 16; ch++) {
            const uint8_t m[6] = { (uint8_t)(0xB0 | ch), 1, 0, (uint8_t)(0xE0 | ch), 0x00, 0x40 };
            for (uint8_t b : m) ts->duart.rx_byte(0, b);
        }
    }
}

// Арч (25.11.2026): разбор MIDI на bank-select/program change с элементами running status.
// Вызывается из потока машины (оба провода), lp_* без замка — два «потока машины» mutex'ятся emu_mx.
// Порог 4,6 с (тот же, что у feed_sysex): до конца загрузки ОС на проводе бывает её инициализационная
//   рассылка, а хост в это время шлёт то, что машина всё равно не применит — запоминаем только «истину».
// Пока взведён повтор (replay_armed) — не запоминаем: сейчас по проводу пойдёт НАШ сохранённый выбор,
//   и его эхо прилетит в те же поля (это безвредно, но ловить во время own-передачи — риск перегнать самого себя).
void TsEngine::learn_byte(uint8_t b) {
    if (b >= 0xF8) return;                                     // real time — не часть сообщения
    if (b == 0xF0 || b == 0xF7) { lp_st = 0; lp_nd = 0; return; }
    if (b & 0x80) { lp_st = b; lp_nd = 0; return; }            // status — запоминаем, счётчик данных сброс
    if (!(lp_st & 0x80)) return;                               // байт данных без статуса — мусор, пропускаем
    const int type = lp_st >> 4, ch = lp_st & 0x0F;
    const bool booted = frames_since_reset >= (uint64_t)(4.6 * ts->sample_rate());
    if (type == 0xC) {                                         // program change: 1 байт данных
        if (!replay_armed && booted) {
            std::lock_guard<std::mutex> g(selmx);
            sel.ch = ch; sel.msb = lp_msb; sel.lsb = lp_lsb; sel.prog = b;
        }
        return;
    }
    if (type == 0xB) {                                         // control change: 2 байта
        if (lp_nd == 0) { lp_cc = b; lp_nd = 1; return; }
        lp_nd = 0;
        if (lp_cc == 0) lp_msb = b;                            // банк держим всегда: он может прийти ДО порога,
        else if (lp_cc == 32) lp_lsb = b;                      //   а PC — после, пара должна сойтись
        return;
    }
    // остальное (ноты, poly AT, pitch bend — 2 байта; 0xD — 1) — ведём счётчик, чтобы не разъехаться
    if (type == 0x8 || type == 0x9 || type == 0xA || type == 0xE) {
        // Арч (25.11.2026): попутный журнал удерживаемых нот (held) — см. пояснение в ts_engine.h.
        // Первый байт нотного сообщения (lp_nd==0) — номер клавиши, второй — velocity/0.
        if (lp_nd == 0) { lp_key = (type == 0x8 || type == 0x9) ? b : -1; lp_nd = 1; }
        else {
            lp_nd = 0;
            if (lp_key >= 0) {
                if (type == 0x9 && b > 0) lp_held[ch][lp_key >> 6] |= 1ull << (lp_key & 63);
                else                      lp_held[ch][lp_key >> 6] &= ~(1ull << (lp_key & 63));
            }
        }
    }
    else lp_nd = 0;
}

// Арч (25.11.2026): одна подача сохранённого выбора, сразу после «колёс» (4,5 с) и начала приёма SysEx (4,6 с).
// Байты — ровно те же, что машина объявляет сама при выборе панелью/хостом (замер 25.11: Bn 00 msb 20 lsb Cn pp),
//   сжатые running status — ОС парсит их как обычный провод.
// ПОДАЁМ ВСЕГДА, даже если номер совпадает с дефолтом: дефолт — это страница U0, а тембр мог жить в U1 (банк!).
// ЧТО ОТКЛОНЕЛИ: ждать «а вдруг ОС восстановит сама» — трассировка 25.11 показала: тёплая ветка программу не чинит.
void TsEngine::check_replay() {
    if (!replay_armed) return;
    if (frames_since_reset < (uint64_t)(4.7 * ts->sample_rate())) return;
    replay_armed = false;                    // одна попытка на старт: хост потом пришлёт своё, если надо
    Sel s;
    { std::lock_guard<std::mutex> g(selmx); s = sel; }
    if (s.prog < 0 || s.ch < 0) return;
    const uint8_t m[7] = { (uint8_t)(0xB0 | s.ch), 0, (uint8_t)s.msb, 32, (uint8_t)s.lsb,
                           (uint8_t)(0xC0 | s.ch), (uint8_t)s.prog };
    for (uint8_t b : m) ts->duart.rx_byte(0, b);
}

// Арч (25.11.2026):setState (поток GUI) кладёт выбор проекта в очередь; применяем в apply_pending,
//   в потоке машины — там же, где load_nvram и machine_reset, чтобы взвод сработал ПОСЛЕ сброса (счётчик 4,7 с).
void TsEngine::set_select(int ch, int msb, int lsb, int prog) {
    std::lock_guard<std::mutex> g(mx);
    sel_pending = Sel{ ch, msb, lsb, prog };
    sel_req = true;
    last_gui_ms = now_ms();   // Арч (25.11.2026): тембр из проекта надо ещё и сыграть (replay) — машине не спать
}

TsEngine::Sel TsEngine::get_select() {
    std::lock_guard<std::mutex> g(selmx);
    return sel;
}

// Арч (25.11.2026): bypass пишет поток хоста (параметр VST3), исполняет его поток машины на следующем
//   тике — машина под emu_mx, гонять её из чужого потока нельзя (конвенция всего файла).
void TsEngine::set_bypass(bool on) { bypass.store(on); }

// Условия сна — ТОЛЬКО из «потока машины» под emu_mx (run_until/idle/process). Состояние машины читаем
//   свободно, в очереди GUI заглядываем под mx (не разбираем — только «есть ли живое»).
bool TsEngine::can_freeze() {
    if (!freeze_enabled) return false;
    if (bypass.load()) return false;                        // bypass — отдельная ветка, не «тишина»
    if (frames_since_reset < (uint64_t)(4.6 * ts->sample_rate())) return false;   // ОС грузится/перезапустилась
    if (ts->fdc.motor) return false;                        // диск крутится: машине нужны индексные импульсы
    {
        std::lock_guard<std::mutex> g(mx);
        if (!buttons.empty() || !sx_out.empty() || nvram_dirty || disk_req || mem_reset_req || sel_req) return false;
    }
    if (now_ms() - last_gui_ms.load() < 500) return false;  // дай панели дорисовать после клика
    // Арч (26.11.2026): «успокоившийся дисплей». ПОЧЕМУ: PC/смена страницы заставляют ОС заново выводить
    //   страницу (~135 мс посимвольно; ts_cli 25.11 t=9.101 поймал «U0-0 BAB» на полуслове). Перерисовка
    //   звука не издаёт, а тишина-таймер ниже считается от ПОСЛЕДНЕГО ЗВУКА — без этого условия машина
    //   засыпала посреди строки и панель показывала осколок («U1-0 ST», симптом A в живом Reaper 25.11).
    //   vfd.changed ставится на каждую запись в память VFD (vfd2x40.h); 200 мс машинного времени без
    //   записей = страница дописана. Ресурсное правило Mike не ломается: сон сдвигается максимум на SETTLE.
    // ЧТО ОТКЛОНЕНО: будить по last_process_ms (внешний MIDI провода кликом панели не является);
    //   «не спать при открытом редакторе» (постоянный жор ресурсов — против правила Mike).
    if (ts->vfd.changed) { ts->vfd.changed = false; vfd_settle_frame = frames_since_reset; }
    if (frames_since_reset - vfd_settle_frame < (uint64_t)(0.2 * ts->sample_rate())) return false;
    return frames_since_reset - last_sound_frame > (uint64_t)(2.0 * ts->sample_rate());   // 2 с мёртвой тишины
}

// Арч (25.11.2026): ТОЛЬКО из потока машины. Хост в bypass MIDI не шлёт — note-off теряется, и включённый
//   плагин вёл бы застрявшую ноту вечно (на железе при выдёргивании MIDI-шнура — ровно так же; здесь добрее).
//   СПЕРВА явные note-off по журналу held — это ровно то, что проглотил выключенный хост.
//   ЧТО ПРОБОВАЛИ: только CC123 «по GM-мануалу» — НЕ РАБОТАЕТ на дефолтной машине: переключатель ALL-OFF
//   на MIDI-странице стоит OFF, и TS игнорит All Notes Off (мануал 3810; тест 25.11: RMS как у двух нот).
//   CC120/CC123 оставлены страховкой: с ALL-OFF=ON и в GM-режиме они работают (мануал 16083–16091).
void TsEngine::all_notes_off() {
    for (int ch = 0; ch < 16; ch++) {
        for (int w = 0; w < 2; w++) {
            uint64_t bits = lp_held[ch][w];
            while (bits) {
                int bit = __builtin_ctzll(bits);
                bits &= bits - 1;
                const uint8_t off[3] = { (uint8_t)(0x90 | ch), (uint8_t)(w * 64 + bit), 0 };
                for (uint8_t b : off) ts->duart.rx_byte(0, b);
            }
            lp_held[ch][w] = 0;
        }
        const uint8_t m[6] = { (uint8_t)(0xB0 | ch), 120, 0, (uint8_t)(0xB0 | ch), 123, 0 };
        for (uint8_t b : m) ts->duart.rx_byte(0, b);
    }
}

// Claude (2026-11-18): фоновый прогон, пока DAW не зовёт process() (транспорт стоит).
// ЧТО ДЕЛАЕТ: раз в 10 мс; если process() молчит > 100 мс — применяет кнопки/дискету и двигает машину:
//   пока ОС грузится (первые ~4,6 с эмулированного времени) — по 0,25 с за раз (быстрее реального),
//   потом — ровно на прошедшее реальное время (не больше 0,1 с). Звук выбрасывается, дисплей обновляется.
// ПОЧЕМУ: Mike — «стартует только по Play, а ОС ещё грузится». Теперь синт готов сразу, панель живая без Play.
// ЧТО ОТКЛОНИЛИ: гнать машину в фоне всегда — тогда два потока делили бы одну машину и звук рвался бы.
void TsEngine::idle_loop() {
    int64_t last = now_ms();
    while (!idle_stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        int64_t t = now_ms(), dt = t - last; last = t;
        flush_received();   // Claude (2026-11-18): запись принятого SysEx — здесь, не в аудиопотоке
        if (t - last_process_ms.load() < 100) continue;
        std::lock_guard<std::mutex> g(emu_mx);
        idled = true;
        apply_pending();
        // Арч (25.11.2026): границы bypass ловит первый из потоков машины (idle или audio) — взвод CC123
        //   один (panic_after), выключенный хостом плагин машину не крутит вовсе.
        if (bypass_seen && !bypass.load()) panic_after = true;
        bypass_seen = bypass.load();
        if (bypass.load()) continue;
        if (panic_after) {
            panic_after = false;
            if (frames_since_reset >= (uint64_t)(4.6 * ts->sample_rate())) all_notes_off();
        }
        if (frozen) { if (can_freeze()) continue; frozen = false; }   // либо спим дальше, либо разбудили
        else if (can_freeze()) { frozen = true; continue; }
        const bool booting = frames_since_reset < (uint64_t)(4.6 * ts->sample_rate());
        double secs = booting ? 0.25 : std::min<double>(dt / 1000.0, 0.1);
        int64_t cycles = (int64_t)(secs * ts->cpu_clock);
        for (int64_t c = 0; c < cycles; c += 16000) {
            ts->run(16000);
            frames_since_reset += ts->audio.size() / 2;
            for (float x : ts->audio) if (x < -1e-6f || x > 1e-6f) { last_sound_frame = frames_since_reset; break; }   // Арч (25.11.2026), как в run_until
            ts->audio.clear();
            check_wheels();
            check_replay();   // Арч (25.11.2026): и в фоновом прогоне (транспорт стоит — тембр всё равно должен встать)
            feed_sysex();
        }
        pull_display();
    }
}

bool TsEngine::process(float *l, float *r, int32_t n, const std::vector<TsMidi> &midi) {
    if (!running) { std::memset(l, 0, n * sizeof(float)); std::memset(r, 0, n * sizeof(float)); return false; }
    // Claude (2026-11-18): машину крутит то аудиопоток, то фоновый — по очереди
    std::lock_guard<std::mutex> g(emu_mx);
    last_process_ms = now_ms();
    // Арч (04.12.2026): N1 — окно захвата байтов UART = время блока; съезд закрыт и на ранних return
    cur_sample = 0; pumping = true;
    struct PumpOff { TsEngine *e; ~PumpOff() { e->pumping = false; } } pump_off { this };
    // Арч (25.11.2026): границы bypass — кто из потоков машины первый увидел край, тот и взводит CC123
    //   (panic_after общий, сбрасывается в одном месте). Выключенный хостом плагин: тишина и ноль ресурсов,
    //   GUI замирает последним кадром — как обесточенный синтезатор (Mike: «bypass — плагин отключается»).
    if (bypass_seen && !bypass.load()) panic_after = true;
    bypass_seen = bypass.load();
    if (bypass.load()) {
        frozen = true;   // хост выключил плагин — машина на паузу немедленно, хвостов не ждём
        std::memset(l, 0, n * sizeof(float)); std::memset(r, 0, n * sizeof(float));
        return false;
    }
    if (idled) { fifo.clear(); pos = 0; idled = false; }   // после фонового прогона — свежий звук, без хвоста
    apply_pending();
    const bool live = !midi.empty();   // событие хоста = дорожке есть что играть — сон окончен
    // Арч (25.11.2026): выход из bypass — сначала прибиваем старые голоса CC123 и даём проводу их переварить
    //   (до 30 мс машинного времени, звук выбрасываем): отпускание выключателя обязано быть тихим, без
    //   осколка ноты, оставленного под выключателем. Проварив — живём по обычным правилам.
    if (panic_after) {
        panic_after = false;
        all_notes_off();
        cur_sample = 0;   // Арч (04.12.2026): N1 — precook-звук выбрасываем, его байты — в начало блока
        for (int g = 0; g < 30 && ts->duart.rx_pending(0); g++) {
            ts->run(16000);
            frames_since_reset += ts->audio.size() / 2;
            for (float x : ts->audio) if (x < -1e-6f || x > 1e-6f) { last_sound_frame = frames_since_reset; break; }
            ts->audio.clear();
            check_wheels(); check_replay(); feed_sysex();
        }
    }
    // Арч (25.11.2026): сон по тишине (условия — can_freeze). ЧТО ОТКЛОНЕЛИ: будить на любой вызов process() —
    //   DAW зовёт и на тишине, машина не уснула бы никогда. Просыпаемся строго по событию: посылка подаётся
    //   этим же блоком, нота не теряется, музыкант задержки не слышит.
    // МИНА, НАЙДЕННАЯ MIKE (25.11): первая версия будила process() ТОЛЬКО от MIDI — клик по кнопке панели
    //   не MIDI, он лежит в очереди, а DAW с крутящимся транспортом зовёт process() и не даёт хода idle:
    //   панель «мертва до первой ноты», а когда транспорт встанет — idle съест очередь залпом («отпустило»).
    // Поэтому решение о сне принимаем через can_freeze() — он видит и кнопки, и запросы, и активность GUI.
    if (frozen) {
        if (!live && can_freeze()) {
            std::memset(l, 0, n * sizeof(float)); std::memset(r, 0, n * sizeof(float));
            return false;
        }
        frozen = false; fifo.clear(); pos = 0; prev_l = prev_r = 0;   // звук начинаем заново, со свежих кадров
    }
    const double step = ts->sample_rate() / host_rate;
    size_t mi = 0;
    for (int32_t i = 0; i < n; i++) {
        cur_sample = i;   // Арч (04.12.2026): N1 — штамп для байтов UART этого кадра
        // MIDI-события — в момент своего кадра (ОС их всё равно читает по прерыванию DUART)
        while (mi < midi.size() && midi[mi].offset <= i) {
            for (uint8_t b : midi[mi].bytes) { ts->duart.rx_byte(0, b); learn_byte(b); }   // Арч (25.11.2026): второй прослушатель — провод хост→машина
            mi++;
        }
        // линейная интерполяция между кадрами 31 250 Гц
        while (pos >= 1.0) {
            run_until(1);
            prev_l = fifo[0]; prev_r = fifo[1];
            fifo.pop_front(); fifo.pop_front();
            pos -= 1.0;
        }
        run_until(1);
        float t = (float)pos;
        l[i] = prev_l + (fifo[0] - prev_l) * t;
        r[i] = prev_r + (fifo[1] - prev_r) * t;
        pos += step;
    }
    pull_display();
    if (!live) frozen = can_freeze();   // блок без событий: возможно, машине нечего делать — спать
    return true;
}
