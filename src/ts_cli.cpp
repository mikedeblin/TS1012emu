// Claude (2026-11-16): консольный запуск TS-10/TS-12 без интерфейса
// ЧТО делает: грузит ОС и волновые ROM, гоняет процессор N секунд, печатает дисплей
//   при каждом изменении, по желанию пишет звук в WAV и трассирует обращения.
// ПОЧЕМУ так: первый шаг — убедиться, что ОС стартует и «говорит» с панелью; GUI и VST потом.
#include "ts10.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
// Claude (2026-11-17): псевдотерминал для --midi-pty (POSIX, только Linux/macOS)
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
extern "C" {
#include "m68k.h"
}

static void usage() {
    fprintf(stderr,
        "ts10-cli --hi OS_HI.bin --lo OS_LO.bin [--waves DIR]\n"
        "         [--seconds N] [--wav out.wav] [--panel-log] [--io-log] [--midi-out FILE] [--midi-pty] [--disk IMG] [--press T:CODE ...] [--pc-every S]\n");
}

static void write_wav(const char *path, const std::vector<float> &a, int rate) {
    FILE *f = fopen(path, "wb"); if (!f) return;
    uint32_t n = (uint32_t)a.size(), datasz = n * 2;
    auto w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); w32(36 + datasz); fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(2); w32(rate); w32(rate * 4); w16(4); w16(16);
    fwrite("data", 1, 4, f); w32(datasz);
    for (float x : a) { int v = (int)(x * 32767.0f); if (v > 32767) v = 32767; if (v < -32768) v = -32768; w16((uint16_t)(int16_t)v); }
    fclose(f);
}

int main(int argc, char **argv) {
    std::string hi, lo, wav, wave_dir, midi_out_path;
    bool midi_pty = false;
    std::string disk_path;
    std::string nvram_path;   // Арч 25.11: --nvram (см. ниже)
    double otto_mhz = 0;
    double seconds = 10, pc_every = 0;
    bool panel_log = false, io_log = false, no_fx = false;
    std::vector<std::pair<double, int>> presses;
    uint32_t dis_addr = 0; int dis_n = 0;
    uint32_t watch = 0xffffffff, brk = 0xffffffff;
    std::vector<std::pair<double, std::vector<uint8_t>>> midi;
    std::vector<double> otto_dumps;
    std::vector<std::pair<double, std::pair<int, bool>>> holds;
    std::vector<std::pair<double, std::pair<int, int>>> pots;   // Claude: дизассемблер для отладки, --dis АДРЕС:N
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() { return std::string(i + 1 < argc ? argv[++i] : ""); };
        if (a == "--hi") hi = next();
        else if (a == "--lo") lo = next();
        else if (a == "--waves") wave_dir = next();   // Claude: папка с 901301/901302/901401/901402 — раскладка по банкам сама
        else if (a == "--seconds") seconds = atof(next().c_str());
        else if (a == "--wav") wav = next();
        else if (a == "--panel-log") panel_log = true;
        else if (a == "--no-fx") no_fx = true;
        else if (a == "--io-log") io_log = true;
        else if (a == "--pc-every") pc_every = atof(next().c_str());
        else if (a == "--dis") { std::string s = next(); auto p = s.find(':'); dis_addr = strtoul(s.substr(0, p).c_str(), 0, 16); dis_n = atoi(s.substr(p + 1).c_str()); }
        else if (a == "--break") brk = strtoul(next().c_str(), 0, 16);
        else if (a == "--watch") watch = strtoul(next().c_str(), 0, 16);
        else if (a == "--midi") {   // Claude: --midi T:HEX, например 5.0:903C64 — байты в MIDI IN в момент T
            std::string s = next(); auto p = s.find(':'); std::vector<uint8_t> b; std::string h = s.substr(p + 1);
            for (size_t k = 0; k + 1 < h.size(); k += 2) b.push_back((uint8_t)strtoul(h.substr(k, 2).c_str(), 0, 16));
            midi.push_back({ atof(s.substr(0, p).c_str()), b });
        }
        else if (a == "--syx") {   // Claude: --syx T:файл.syx — отправить SysEx-файл в MIDI IN в момент T
            std::string s = next(); auto p = s.find(':'); FILE *f = fopen(s.substr(p + 1).c_str(), "rb");
            std::vector<uint8_t> b; if (f) { int c; while ((c = fgetc(f)) != EOF) b.push_back((uint8_t)c); fclose(f); }
            size_t st = 0; while (st < b.size() && b[st] != 0xf0) st++;   // мусор перед F0 (как у SERGEY) отрезаем
            b.erase(b.begin(), b.begin() + st);
            midi.push_back({ atof(s.substr(0, p).c_str()), b });
        }
        // Claude (2026-11-17): --midi-out файл — всё, что TS шлёт в MIDI OUT, пишется в файл как есть (для мини-ОС)
        else if (a == "--midi-out") midi_out_path = next();
        // Claude (2026-11-17): --midi-pty — MIDI IN/OUT через псевдотерминал (путь печатается при старте).
        // ПОЧЕМУ: скрипт на ПК (dumper.py) работает с ним так же, как с /dev/snd/midiC*D* живого TS
        else if (a == "--midi-pty") midi_pty = true;
        // Claude (2026-11-17): --disk образ — дискета в дисковод (.img 800K/1.6M, .ede/.eda); изменения пишутся при выходе
        else if (a == "--disk") disk_path = next();
        else if (a == "--nvram") nvram_path = next();
        else if (a == "--otto-clock") otto_mhz = atof(next().c_str());   // Claude (2026-11-17): такт OTTO в МГц (по умолчанию 15.238095 = кварц 30,47618/2, см. ts10.h)
        else if (a == "--otto-dump"){ otto_dumps.push_back(atof(next().c_str())); }
        else if (a == "--pot") {   // Claude: --pot T:канал:значение — сдвинуть канал АЦП в момент T
            std::string s = next(); double t = atof(s.c_str()); auto p1 = s.find(':'), p2 = s.find(':', p1 + 1);
            pots.push_back({ t, { atoi(s.substr(p1 + 1).c_str()), atoi(s.substr(p2 + 1).c_str()) } });
        }
        else if (a == "--down" || a == "--up") {   // Claude: удержание кнопки (например, BankSet + цифра)
            std::string s = next(); auto p = s.find(':');
            // Arch (2026-12-04): WHAT: код кнопки парсится strtol(base=0) вместо atoi.
            // WHY: "0x0A" через atoi = 0 — все прогоны F4 жали фантомную кнопку 0; парсер молча
            //   принимал 16-ричные коды, какие пишет вся документация по кодам панели.
            // TRIED-REJECTED: требовать десятичные — документация и reborn оперируют кодами 0xNN.
            holds.push_back({ atof(s.substr(0, p).c_str()), { (int)strtol(s.substr(p + 1).c_str(), nullptr, 0), a == "--down" } });
        }
        else if (a == "--press") { std::string s = next(); auto p = s.find(':'); presses.push_back({ atof(s.substr(0, p).c_str()), (int)strtol(s.substr(p + 1).c_str(), nullptr, 0) }); }
        else { usage(); return 1; }
    }
    if (hi.empty() || lo.empty()) { usage(); return 1; }
    static Ts10 ts;
    // Арч (23.11.2026): CLI однопоточный — g_ts ставим явно. Больше нигде g_ts в конструктор
    //   не присваивается (было гонкой с работающим экземпляром в плагине, см. ts10.cpp).
    g_ts = &ts;
    if (!ts.load_os(hi, lo)) { fprintf(stderr, "не удалось прочитать ОС\n"); return 1; }
    // Арч (30.11.2026): модель по имени файла ОС (ts12* = банки S8/S9 это ROM; см. ts10.cpp sample_word)
    { std::string h = hi; for (auto &c : h) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); ts.ts12 = h.find("ts12") != std::string::npos; }
    // Арч (24.11.2026): текст отказа теперь конкретный (какой файл, CRC) — из wave_error
    if (!wave_dir.empty() && !ts.load_default_waves(wave_dir))
        fprintf(stderr, "wave ROM: %s\n", ts.wave_error.empty() ? "missing files" : ts.wave_error.c_str());
    if (dis_n) {
        char buf[128]; uint32_t a = dis_addr;
        for (int k = 0; k < dis_n; k++) { int l = m68k_disassemble(buf, a, M68K_CPU_TYPE_68000); printf("%06x  %s\n", a, buf); a += l; }
        return 0;
    }
    ts.fx_enabled = !no_fx;
    ts.log_panel = panel_log; ts.log_io = io_log; ts.watch_addr = watch; ts.break_pc = brk;
    // Claude (2026-11-17): MIDI OUT в файл; fflush на каждый байт не делаем — файл закроется при выходе
    static FILE *mo = nullptr;
    if (!midi_out_path.empty()) {
        mo = fopen(midi_out_path.c_str(), "wb");
        if (!mo) { fprintf(stderr, "не открыть %s\n", midi_out_path.c_str()); return 1; }
        ts.midi_out = [](uint8_t b) { fputc(b, mo); };
    }
    // Claude (2026-11-17): псевдотерминал: master держим тут, slave открываем сами (иначе master даёт EIO, пока нет клиента)
    //   и переводим в «сырой» режим, чтобы байты MIDI (0x0D, 0x11, 0x13...) не съедала обработка терминала
    static int pty_m = -1;
    if (midi_pty) {
        pty_m = posix_openpt(O_RDWR | O_NOCTTY);
        if (pty_m < 0 || grantpt(pty_m) || unlockpt(pty_m)) { fprintf(stderr, "не создать pty\n"); return 1; }
        const char *sn = ptsname(pty_m);
        int pty_s = open(sn, O_RDWR | O_NOCTTY);
        struct termios t; tcgetattr(pty_s, &t); cfmakeraw(&t); tcsetattr(pty_s, TCSANOW, &t);
        tcgetattr(pty_m, &t); cfmakeraw(&t); tcsetattr(pty_m, TCSANOW, &t);
        fcntl(pty_m, F_SETFL, O_NONBLOCK);
        fprintf(stderr, "MIDI PTY: %s\n", sn); fflush(stderr);
        FILE *pf = fopen("/tmp/ts10-midi-pty", "w"); if (pf) { fprintf(pf, "%s\n", sn); fclose(pf); }   // для скриптов
        auto prev = ts.midi_out;
        ts.midi_out = [prev](uint8_t b) { if (prev) prev(b); ssize_t r = write(pty_m, &b, 1); (void)r; };
    }
    if (otto_mhz > 0) ts.otto_clock = otto_mhz * 1e6;
    if (const char *x = getenv("TS_DUART_XTAL")) ts.duart.xtal = atof(x);   // Claude (2026-11-17): отладка такта DUART
    ts.fdc.log = getenv("TS_DBG_FDC") != nullptr;
    if (!disk_path.empty() && !ts.insert_disk(disk_path)) { fprintf(stderr, "не прочитать образ %s\n", disk_path.c_str()); return 1; }
    // Арч (25.11.2026): --nvram ФАЙЛ — подставить батарейку как у живого экземпляра.
    // ПОЧЕМУ: кадр «U1-0 ST» из скрина Майка — это пользовательский банк U1, в пустой
    // батарейке его нет; без его nvram стенд физически не может показать те же имена.
    if (!nvram_path.empty()) {
        FILE *f = fopen(nvram_path.c_str(), "rb");
        if (!f) { fprintf(stderr, "не открыть nvram %s\n", nvram_path.c_str()); return 1; }
        std::vector<uint8_t> nv; uint8_t b[65536]; size_t n;
        while ((n = fread(b, 1, sizeof b, f)) > 0) nv.insert(nv.end(), b, b + n);
        fclose(f);
        if (!ts.load_nvram(nv)) { fprintf(stderr, "load_nvram отказал (%zu байт)\n", nv.size()); return 1; }
    }
    ts.reset();
    fprintf(stderr, "старт: SSP=%08x PC=%08x\n", ts.read(0, 4), ts.read(4, 4));

    const int64_t slice = 16000;   // 1 мс
    int64_t total = (int64_t)(seconds * ts.cpu_clock);
    double next_pc = pc_every;
    size_t pi = 0;
    double last_change = 0; bool pending = false;
    for (int64_t t = 0; t < total; t += slice) {
        double now = t / ts.cpu_clock;
        while (pi < presses.size() && presses[pi].first <= now) {
            ts.panel_button(presses[pi].second, true);
            ts.run(16000 * 80);
            ts.panel_button(presses[pi].second, false);
            pi++;
        }
        for (auto &pt : pots) if (pt.first >= 0 && pt.first <= now) { ts.set_pot(pt.second.first, pt.second.second); pt.first = -1; }
        for (auto &h : holds) if (h.first >= 0 && h.first <= now) { ts.panel_button(h.second.first, h.second.second); h.first = -1; }
        if (pty_m >= 0) {   // Claude (2026-11-17): всё пришедшее из pty — в MIDI IN (темп 31250 держит сам DUART)
            uint8_t buf[256]; ssize_t n;
            while ((n = read(pty_m, buf, sizeof buf)) > 0) for (ssize_t k = 0; k < n; k++) ts.duart.rx_byte(0, buf[k]);
        }
        for (auto &m : midi) if (m.first >= 0 && m.first <= now) { for (uint8_t b : m.second) ts.duart.rx_byte(0, b); m.first = -1; }
        for (auto &od : otto_dumps) if (od >= 0 && now >= od) { fprintf(stderr, "OTTO @%.2f\n", now); ts.otto.dump(stderr); od = -1; }
        ts.run(slice);
        // Claude: печатаем дисплей не на каждый символ, а когда он «успокоился» (50 мс без изменений)
        if (ts.vfd.changed) { ts.vfd.changed = false; last_change = now; pending = true; }
        if (pending && now - last_change >= 0.05) { pending = false; printf("[%7.3f с]\n%s\n", now, ts.vfd.str().c_str()); fflush(stdout); }
        if (pc_every > 0 && now >= next_pc) { fprintf(stderr, "t=%.2f pc=%06x sr=%04x\n", now, ts.last_pc(), m68k_get_reg(NULL, M68K_REG_SR)); next_pc += pc_every; }
    }
    printf("--- итог через %.1f с ---\n%s\n", seconds, ts.vfd.str().c_str());
    if (getenv("TS_ESP_LIST")) ts.esp.list_program(stderr);
    if (!wav.empty()) write_wav(wav.c_str(), ts.audio, (int)(ts.sample_rate() + 0.5));   // Claude (2026-11-17): было 31250
    if (mo) fclose(mo);
    if (!disk_path.empty() && ts.fdc.dirty) fprintf(stderr, "образ дискеты %s: %s\n", disk_path.c_str(), ts.fdc.save() ? "записан" : "НЕ ЗАПИСАН");
    return 0;
}
