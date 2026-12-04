// Claude (2026-11-16): машина Ensoniq TS-10/TS-12
//
// Карта памяти (MAME esqkt.cpp, ts_map):
//   000000-01FFFF  RAM ОС (при сбросе сюда копируются 8 байт векторов из ROM)
//   200000-20001F  DUART SCN2681, нечётные байты: канал A = MIDI, канал B = панель
//   280000-2BFFFF  дисковод (в MAME только догадка «uPD72065?») — пока заглушка
//   300000-30007F  ES5506 OTTO, нечётные байты
//   380000-3801FF  ES5510 ESP, нечётные байты
//   400000-BFFFFF  RAM сэмплов пользователя
//   C00000-CFFFFF  ROM ОС (hi EPROM = чётные байты, lo EPROM = нечётные)
//   FF0000-FFFFFF  RAM
// Прерывания: DUART -> уровень 3 (автовектор), как в MAME.
// ЧТО ОТЛОЖЕНО: прерывание OTTO (в MAME тоже отключено: «needs more work»),
//   ESP (эффекты) — регистры есть, но звук через него пока не пускаем.
#include "ts10.h"
#include <mutex>
#include "u8file.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <algorithm>
extern "C" {
#include "m68k.h"
}

// Арч (25.11.2026): thread_local — память машины по вызовам m68k_*_{read,write}
//   выбирается потоком, который сейчас в окне CpuScope этой машины; раньше выбор
//   держался на s_cpu_mx, и все экземпляры играли по очереди.
thread_local Ts10 *g_ts = nullptr;

// Claude (2026-11-18): окно работы одной машины на ядре Musashi.
// ЧТО ДЕЛАЕТ: подставляет контекст 68000 этой машины и g_ts; на выходе сохраняет контекст.
// Арч (25.11.2026): ГЛОБАЛЬНЫЙ ЗАМОК УБРАН. ПОЧЕМУ: Musashi теперь thread_local (m68kconf.h),
//   каждый поток носит своё ядро, а машина в один момент времени на одном потоке — это и так
//   guarded своим emu_mx экземпляра; set/get контекста на входе/выходе переключает машины и
//   при смене потока (аудиопоток ↔ idle), как и раньше. Замок же делал все экземпляры
//   последовательными: Mike замерил — 7-8 плагинов «дико тупят» против 12 у параллельного
//   конкурента (rommix0/TS Reborn), хотя наш движок в его же бенче вдвое легче.
// ЧТО ОТКЛОНИЛИ: (1) копия Musashi на каждый экземпляр с переименованием глобалов — громоздко;
//   (2) оставить замок «на всякий случай» — он и был причиной потолка (урок замера Mike 25.11).
struct CpuScope {
    Ts10 &t;
    explicit CpuScope(Ts10 &x) : t(x) {
        if (t.cpu_depth++ == 0) {
            m68k_set_context(t.cpu_ctx.data());
            g_ts = &t;
            m68k_set_irq(t.irq_level);
        }
    }
    ~CpuScope() {
        if (--t.cpu_depth == 0) m68k_get_context(t.cpu_ctx.data());
    }
};

// --------------------------------------------------------------- связка с Musashi
// Claude: имена asr_* заданы в musashi/m68kconf.h исходного проекта — оставляем их, чтобы не трогать ядро
extern "C" {
unsigned int m68k_read_memory_8(unsigned int a)  { return g_ts->read(a, 1); }
unsigned int m68k_read_memory_16(unsigned int a) { return g_ts->read(a, 2); }
unsigned int m68k_read_memory_32(unsigned int a) { return g_ts->read(a, 4); }
void m68k_write_memory_8(unsigned int a, unsigned int v)  { g_ts->write(a, v, 1); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { g_ts->write(a, v, 2); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { g_ts->write(a, v, 4); }
unsigned int m68k_read_disassembler_8(unsigned int a)  { return g_ts->read(a, 1); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return g_ts->read(a, 2); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return g_ts->read(a, 4); }
int asr_int_ack(int) { return M68K_INT_ACK_AUTOVECTOR; }
void asr_reset_instr(void) {}
// Claude: отладочный хук — при попадании на адрес break_pc печатаем регистры и вершину стека
//   (так нашли, что SYSTEM ERROR 130 = исключение «деление на ноль», вектор 5)
void asr_instr_hook(unsigned int pc) {
    if (pc != g_ts->break_pc) return;
    uint32_t sp = m68k_get_reg(NULL, M68K_REG_A7);
    fprintf(stderr, "BREAK pc=%06x sp=%06x stack:", pc, sp);
    for (int i = 0; i < 8; i++) fprintf(stderr, " %04x", g_ts->read(sp + i * 2, 2));
    fprintf(stderr, "\n D:");
    for (int r = M68K_REG_D0; r <= M68K_REG_D7; r++) fprintf(stderr, " %08x", m68k_get_reg(NULL, (m68k_register_t)r));
    fprintf(stderr, "\n A:");
    for (int r = M68K_REG_A0; r <= M68K_REG_A7; r++) fprintf(stderr, " %08x", m68k_get_reg(NULL, (m68k_register_t)r));
    fprintf(stderr, "\n");
}
}

Ts10::Ts10() {
    // Арч (23.11.2026): ЗДЕСЬ БОЛЬШЕ НЕТ «g_ts = this».
    // ЧТО УБРАЛИ: присваивание глобального указателя текущей машины в конструкторе.
    // ПОЧЕМУ: g_ts читают колбэки памяти Musashi (m68k_read/write_memory_*), которые дерёт тот
    //   поток, что исполняет m68k_execute внутри CpuScope. Новый Ts10 создаётся на main-потоке
    //   хоста (initialize/setState), в то время как другой экземпляр уже играет: незащищённая
    //   запись g_ts мгновенно переключает память работающей машины на полусобранную новую
    //   (её векторы пусты) -> SEGV в аудиопотоке -> падение DAW вместе с плагином.
    //   Воспроизведено стендом tsan_repro.cpp (3 движка, загрузка 2-го во время игры 1-го),
    //   ThreadSanitizer после удаления: 0 гонок. Единственное место установки g_ts — CpuScope
    //   (Арч 25.11: g_ts теперь thread_local — конструктор по-прежнему не трогает ядро). ЧТО ПРОБОВАЛИ/не наступать: оставлять присваивание и «защищать» его
    //   замком в конструкторе — конструктор не должен трогать общее ядро вообще.
    // CLI (однопоточный) выставляет g_ts сам в ts_cli.cpp.
    cpu_ctx.assign(m68k_context_size(), 0);
    rom.assign(0x100000, 0);
    ram_os.assign(0x38000, 0);   // Claude (2026-11-17): было 0x20000, см. ts10.h
    ram_sqx.assign(0x40000, 0);
    ram_hi.assign(0x10000, 0);
    ram_smp.assign(0x800000, 0);
    // Claude: два источника прерываний: DUART -> уровень 3, OTTO -> уровень 1.
    //   Уровень 1 найден по таблице векторов: автовектор 25 -> C10ED8, который читает регистр IRQV OTTO
    //   и вызывает обработчик голоса. На этом держатся Transwave, Hyperwave и Wave List: ОС переставляет
    //   адреса голоса по прерыванию конца петли. Без него (как в MAME) такие звуки «стоят» на первой волне.
    duart.irq = [this](bool s) { irq_duart = s; update_irq(); };
    otto.irq_cb = [this](bool s) { irq_otto = s; update_irq(); };
    // Claude: выходы DUART инвертированы относительно регистра OPR (бит OPR=1 -> на ножке 0).
    //   MAME отдаёт в esq5506_read_adc именно уровни ножек. Сначала брали OPR как есть —
    //   АЦП читал 0, и ОС падала в SYSTEM ERROR 130 (деление на ноль в C12734)
    duart.op_changed = [this](uint8_t v) {
        duart_out = (uint8_t)~v;
        // Claude: ножка OP6 = HALT процессора эффектов ESP. При старте она 1 (ESP стоит), ОС грузит
        //   программу эффекта и опускает OP6 в 0 сразу перед записью в регистр управления ESP (C4CA74)
        esp.set_halt((duart_out & 0x40) != 0);
        // Claude (2026-11-18): отладочные переменные окружения читаем ОДИН раз (static) — на Windows getenv
        //   медленный, а TS_DBG_SER проверялся на каждом кадре звука (~30 000 раз в секунду)
        static const bool dbg_op = getenv("TS_DBG_OP") != nullptr;
        if (dbg_op) fprintf(stderr, "OP pins=%02x pc=%06x t=%.4f\n", duart_out, last_pc(), total_cycles / cpu_clock);
    };
    duart.tx = [this](int ch, uint8_t b) {
        if (ch == 1) panel_rx(b);
        // Claude (2026-11-17): ch 0 = MIDI OUT — отдаём наружу, если кто-то подписан (ts10-cli --midi-out)
        if (ch == 0 && midi_out) midi_out(b);
    };
    otto.read_sample = [this](int bank, uint32_t addr) -> uint16_t {
        return sample_word(bank, addr);   // Арч (30.11.2026): общий путь с тестами, см. sample_word
    };
    // Claude: АЦП OTTO через мультиплексор, канал выбирают биты выхода DUART (как в MAME esq5506_read_adc)
    // Значения MAME 0x5b00/0x7f00 — 16-битные с выравниванием влево, у модели OTTO 10 бит, поэтому >>6
    otto.read_pot = [this]() -> uint16_t {
        int sel = duart_out & 7;
        if (pot_override[sel] >= 0) return (uint16_t)pot_override[sel];
        // Claude: каналы мультиплексора (номер = уровни ножек OP0..2), найдены перебором:
        //   3 = слайдер громкости — при 0 процессор эффектов глушит выход (так и было «тихо» с ESP);
        //   7 = опорное, 5 = батарейка (как в MAME).
        // Claude (2026-11-17): перепроверено по регистрам частоты OTTO:
        //   0 = КОЛЕСО ВЫСОТЫ ТОНА: мёртвая зона 128..768 = центр (туда же ложится MIDI-bend 64); 0 давал +29 центов,
        //       1023 = вниз. Раньше тут был 0 -> весь синт звучал на ~+30 центов выше.
        // Claude (2026-11-18): ИСПРАВЛЕНО. 2 = КОЛЕСО МОДУЛЯЦИИ: 0 — минимум (= MIDI CC1 0), плавно растёт, ~500 и выше —
        //   максимум (= CC1 127). Стояло 512 -> после сброса/запуска колесо было «выкручено до упора» (замечание Mike;
        //   проверено по громкости GENESIS: 0 → 894, 512 → 1663, CC1 0 → 894, CC1 127 → 1661). При 0 MIDI CC1 работает.
        //   Пометка 17.11 «6 = колесо модуляции» была ОШИБКОЙ: 6 при 1023 слегка глушит звук (педаль?), при 0 — норма.
        //   4 — не опознан (на громкость не влияет).
        switch (sel) {
        case 0: return 512;
        case 7: return 0x5b00 >> 6;
        case 5: return 0x7f00 >> 6;
        case 3: return 1000;
        case 2: return 0;      // колесо модуляции в покое
        default: return 0;
        }
    };
    if (const char *e = getenv("TS_POT")) {   // Claude: отладка, TS_POT="sel:val,sel:val"
        std::string str = e; size_t p = 0;
        while (p < str.size()) { int sel = atoi(str.c_str() + p); size_t c = str.find(':', p); int val = atoi(str.c_str() + c + 1);
            pot_override[sel & 7] = val; p = str.find(',', c); if (p == std::string::npos) break; p++; }
    }
}

void Ts10::update_irq() {
    static const bool no_otto = getenv("TS_NO_OTTO_IRQ") != nullptr;   // отладка: как в MAME, без прерываний OTTO
    irq_level = irq_duart ? 3 : (irq_otto && !no_otto) ? 1 : 0;
    if (cpu_depth > 0) m68k_set_irq(irq_level);    // Claude (2026-11-18): вне окна — применится при входе (CpuScope)
}

bool Ts10::load_os(const std::string &hi, const std::string &lo) {
    FILE *fh = u8fopen(hi.c_str(), "rb"), *fl = u8fopen(lo.c_str(), "rb");
    if (!fh || !fl) { if (fh) fclose(fh); if (fl) fclose(fl); return false; }
    std::vector<uint8_t> h(0x80000), l(0x80000);
    size_t nh = fread(h.data(), 1, h.size(), fh), nl = fread(l.data(), 1, l.size(), fl);
    fclose(fh); fclose(fl);
    std::fill(rom.begin(), rom.end(), 0);
    for (size_t i = 0; i < nh; i++) rom[i * 2] = h[i];
    for (size_t i = 0; i < nl; i++) rom[i * 2 + 1] = l[i];
    return nh > 0 && nl > 0;
}

// Арч (30.11.2026): выборка слова ОТТО — единственный путь к источнику сэмплов.
// ЧТО: на TS-10 (ts12==false) банки 2/3 — это гнёзда SIMM RAM S8/S9, и они читаются из
//   ram_smp; на TS-12 те же гнёзда заняты дополнительными волновыми ROM (wave[]).
// ПОЧЕМУ: баг пользователя «загруженные в RAM сэмплы не играют» + repro Mike (загрузка ок,
//   выбор ок, тишина). Host-окно 0x400000-0xBFFFFF: банк 3 = S8 на 0x400000-0x7FFFFF,
//   банк 2 = S9 на 0x800000-0xBFFFFF, адреса слов A21..A1 (свип железа rommix0 T4: зонд
//   сокетов на буте, BankSet S9, BS1:BS0=11 у загруженных звуков). Порядок слов big-endian
//   — совпадает с нашей шиной (Ts10::write: MSB в младший адрес), поэтому берём байты как есть.
//   Банк-адрес ограничен 0x1fffff (2M слов = ровно 4 МБ на банк, окно 8 МБ на оба банка).
// ЧТО ОТКЛОНИЛИ: банки 2/3 = wave[2/3] для всех моделей — на TS-10 это призрачные чтения
//   901301 (дамп TS-12!), голоса из S8/S9 молчали; и проводку без model-флага — она ломала
//  sounds TS-12 в банках S8/S9.
uint16_t Ts10::sample_word(int bank, uint32_t addr) const {
    if (!ts12 && (bank & 3) >= 2) {
        size_t i = ((bank & 3) == 3 ? 0u : 0x400000u) + size_t(addr & 0x1fffff) * 2;
        if (i + 1 >= ram_smp.size()) return 0;
        return uint16_t((ram_smp[i] << 8) | ram_smp[i + 1]);
    }
    const auto &w = wave[bank & 3];
    if (w.empty()) return 0;
    return w[addr & 0x1fffff];
}

bool Ts10::load_wave(int bank, uint32_t word_offset, const std::string &path, bool be) {
    FILE *f = u8fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
    std::vector<uint8_t> b(sz);
    bool ok = fread(b.data(), 1, sz, f) == (size_t)sz;
    fclose(f);
    // Claude: слова в файлах дампа little-endian (проверено: каталог и звук читаются именно так)
    // Арч (23.11.2026): be=true — читать слова big-endian (файлы «по микросхемам», линия
    //   rommix0). ПОЧЕМУ: та же кремниевая правда, только байты слова лежат наоборот;
    //   проверено: swap16(BE-файла) даёт побитовое совпадение с нашим OTTO-дампом.
    auto &w = wave[bank & 3];
    // Claude: банк OTTO — до 2M слов (21 бит адреса); держим полный размер, чтобы адреса не «заворачивались»
    if (w.size() < 0x200000) w.resize(0x200000, 0);
    for (size_t i = 0; i < (size_t)sz / 2 && word_offset + i < w.size(); i++)
        w[word_offset + i] = be ? (b[i * 2] << 8) | b[i * 2 + 1]
                                : b[i * 2] | (b[i * 2 + 1] << 8);
    return ok;
}

// Арч (23.11.2026): bank0 из пары 8-битных микросхем u41+u43 — обратная склейка OTTO.
//   Формула взята из docs/decisions.md проекта ensoniq-ts-reborn и ПРОВЕРЕНА на нашем
//   OTTO-дампе живого TS: 2 097 152/2 097 152 слова совпали побитово (23.11.2026, rom-diff).
//     word[a] = u41[a]<<8 | nib<<4,  nib = (a&0x100000) ? u43[a&0xFFFFF]>>4 : u43[a&0xFFFFF]&0xF
//   Что пробовали и отклонили: подбирать формулу перебором по статистике — width-нибблы
//   сами по себе выглядят как белый шум (энтропия 8.0), перебор не различает шум и план.
bool Ts10::load_bank0_chippair(const std::string &dir) {
    FILE *f1 = u8fopen((dir + "/901401_u41.bin").c_str(), "rb");
    FILE *f3 = u8fopen((dir + "/901301_u43.bin").c_str(), "rb");
    if (!f1 || !f3) { if (f1) fclose(f1); if (f3) fclose(f3); return false; }
    std::vector<uint8_t> u41(2097152), u43(1048576);
    bool ok = fread(u41.data(), 1, u41.size(), f1) == u41.size()
           && fread(u43.data(), 1, u43.size(), f3) == u43.size();
    fclose(f1); fclose(f3);
    if (!ok) return false;
    auto &w = wave[0];
    if (w.size() < 0x200000) w.resize(0x200000, 0);
    for (uint32_t a = 0; a < 0x200000; a++) {
        uint32_t c = u43[a & 0xFFFFF];
        uint32_t nib = (a & 0x100000) ? (c >> 4) : (c & 0xF);
        w[a] = (uint16_t)((u41[a] << 8) | (nib << 4));
    }
    return true;
}

// Claude: раскладка волновых ROM TS-10 по банкам OTTO.
// КАК НАШЛИ: сыграли ноты разными программами и посмотрели адреса старта голосов:
//   - банк 0 адресуется до ~3 МБ -> там 4-мегабайтная 901401 (пианино, струнные, ударные);
//   - банк 1, слова 0x000000..: старт голоса попал ровно на начало сэмпла в 901402;
//   - банк 1, слова 0x100000..: WARMSAW (пила из 901302) стартует ровно на начале сэмпла в 901302.
// Claude (2026-11-17): РАСКЛАДКА ПРОВЕРЕНА НА ЖИВОМ TS-12 (дамп через OTTO, мини-ОС dump):
//   - банк 0: 901401, 4 МБ (2M слов), CMPD/μ-law у голосов ОС; публичный 2-МБ файл = только старшие байты;
//   - банк 1: 901402 (0x000000) + 901302 (0x100000) — совпали с файлами байт в байт;
//     банк 1 с 0x180000 — ПУСТО (чтение даёт «пустую шину»: 0xC000 + адрес/32);
//   - банки 2 и 3: 901301, 2 МБ (1M слов), видна в обоих банках и повторяется с 0x100000
//     (неполная дешифрация). Публичный файл 901301 (1 МБ) с ней не совпадает ни в одном месте — мусор.
//   ЧТО ОТКЛОНИЛИ: прежнюю догадку «901301 в банке 1 с 0x180000».
// Арч (23.11.2026):Correction по итогам сверки с дампами rommix0/ensoniq-ts-reborn и
//   third-source net (см. ARCH_NOTES.md rom-diff, секции 23.11): «публичный 1МБ 901301 =
//   мусор» СНЯТО — это честный дамп микросхемы u43, а u43 — младшая полоса слова банка 0
//   (формула выше, 100% совпадение). 2МБ «901301» в банках 2/3 — ghost неподключённой
//   шины (два чтения на железе дали разные байты; b2_80000==b2_180000 — алиасинг), для
//   эмуляции он hardware-accurate и оставлен как есть (решение Майка).
// Арч (24.11.2026): WHITELIST волновых ROM — вместо определения формата по размеру.
//   Волны — заводская маска ROM, обновлений на них не было: набор_good-дампов замкнут
//   и перечислим. ПОЧЕМУ: по сети ходят СМЕШАННЫЕ пакеты (901401/901301 чиповые, а
//   901402/901302 побитово равны нашим OTTO-дампам в LE); старое правило «формат папки
//   по размеру 901401» на таком сете грузило u45/u46 как BE, т.е. банк1 байт-в-байт
//   переставленным (замерено 24.11 в scratch: 41.5% отсчётов вне допуска, при этом
//   «звук идёт» — тихий отказ). Теперь интерпретация привязана к КОНКРЕТНОМУ файлу:
//   любая комбинация whitelist-файлов грузится правильно, всё остальное — отказ с CRC
//   (так же отсеиваются битые копии: net-копия u43 отличается от канона 5 байтами).
//   ЧТО ОТКЛОНЕЛИ: (1) сэмплирование порядка байт по ASCII-плоскости каталога 901402 —
//   эвристика, которая на неизвестном дампе так же молча ошибётся (решение Майка);
//   (2) обход через переменную окружения — не нужен при замкнутом наборе; (3) whitelist
//   на ОС-ром: версий много, все не верифицированы, а битая ОС падает ГРОМКО (не грузится),
//   тихо врут только волны.
//   ТАБЛИЦА: строки верифицированы железом 23.11 — см. rom-diff/ARCH_NOTES.md,
//   «ИТОГОВАЯ ЭТАЛОННАЯ КОМПЛЕКТАЦИЯ». Новую линию дампов добавлять только после
//   сверки с железом, не по «вроде играет».
namespace {
// Стандартный CRC32 (отражённый, полином 0xEDB88320) без зависимости от zlib —
// чтобы CLI и кросс-сборка MinGW не тянули лишних библиотек.
uint32_t rom_crc32(const std::string &path) {
    FILE *f = u8fopen(path.c_str(), "rb");
    if (!f) return 0;
    uint32_t crc = 0xFFFFFFFFu;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        for (size_t i = 0; i < n; i++) {
            crc ^= buf[i];
            for (int k = 0; k < 8; k++)
                crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    fclose(f);
    return crc ^ 0xFFFFFFFFu;
}
enum WaveRole {
    RO_BANK0_OTTO,  // 901401 4МБ — склеенный вид с шины OTTO (наш съём)
    RO_U41,         // 901401 2МБ — чип старших байтов (линия rommix0)
    RO_U43,         // 901301 1МБ — чип width-ниббл (канон rommix0)
    RO_GHOST23,     // 2МБ — «призрак» неподключённых банков 2/3 (наш съём)
    RO_B1_LE,       // банк1: слова little-endian (наши/net дампы)
    RO_B1_BE,       // банк1: слова big-endian (дампы rommix0)
};
struct KnownRom { const char *name; uint32_t size, crc; WaveRole role; };
const KnownRom KNOWN[] = {
    { "901401_u41.bin", 4194304, 0xf0d07f38u, RO_BANK0_OTTO },  // roms/ (Майк, OTTO)
    { "901401_u41.bin", 2097152, 0xf98f2085u, RO_U41 },         // rommix0 == roms_from_net
    { "901301_u43.bin", 1048576, 0xce864565u, RO_U43 },         // канон rommix0 == ensoniq-ts-reborn
    { "901301_u43.bin", 2097152, 0x4c30394cu, RO_GHOST23 },     // roms/ ghost (наш съём)
    { "901301_ghost_banks23.bin", 2097152, 0x4c30394cu, RO_GHOST23 },  // тот же по содержимому
    { "901402_u45.bin", 2097152, 0x42afc61du, RO_B1_LE },       // roms/ == net
    { "901402_u45.bin", 2097152, 0x9dfc4ddau, RO_B1_BE },       // rommix0
    { "901302_u46.bin", 1048576, 0x495f86d6u, RO_B1_LE },       // roms/ == net
    { "901302_u46.bin", 1048576, 0xba5a9a95u, RO_B1_BE },       // rommix0
};
// 0 = файла нет; 1 = известен (в *role); -1 = неизвестен (объяснение в *msg, в ASCII —
// строка уходит на дисплей 2x40 и в stderr хоста)
int resolve_wave(const std::string &dir, const char *name, WaveRole *role, std::string *msg) {
    const std::string p = dir + "/" + name;
    FILE *f = u8fopen(p.c_str(), "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fclose(f);
    const uint32_t crc = rom_crc32(p);
    for (const KnownRom &k : KNOWN)
        if (!strcmp(k.name, name) && k.size == (uint32_t)sz && k.crc == crc) { *role = k.role; return 1; }
    char buf[224];
    snprintf(buf, sizeof buf, "unknown wave dump %s (size %ld, CRC32 %08x) - verify the file",
             name, sz, crc);
    *msg = buf;
    return -1;
}
} // namespace

bool Ts10::load_default_waves(const std::string &dir) {
    wave_error.clear();
    std::string &err = wave_error;
    WaveRole r1401 = RO_BANK0_OTTO, r1301 = RO_U43, r1402 = RO_B1_LE, r1302 = RO_B1_LE, rgh = RO_GHOST23;
    int q1401 = resolve_wave(dir, "901401_u41.bin", &r1401, &err);
    int q1301 = resolve_wave(dir, "901301_u43.bin", &r1301, &err);
    int q1402 = resolve_wave(dir, "901402_u45.bin", &r1402, &err);
    int q1302 = resolve_wave(dir, "901302_u46.bin", &r1302, &err);
    std::string err_gh;
    int qgh   = resolve_wave(dir, "901301_ghost_banks23.bin", &rgh, &err_gh);
    // первый неизвестный файл — отказ (починив его, пользователь увидит следующий)
    if (q1401 < 0 || q1301 < 0 || q1402 < 0 || q1302 < 0 || qgh < 0) return false;

    // банк 0: либо единый OTTO-дамп, либо склейка u41+u43. Размещение призрака вместо
    // u43 для склейки невозможно по построению: роль определяется CRC, 2МБ-файл = RO_GHOST23
    // (этим же закрыта дыра «u43 без проверки размера»).
    bool ok = true;
    if (q1401 == 1 && r1401 == RO_BANK0_OTTO) {
        ok &= load_wave(0, 0x000000, dir + "/901401_u41.bin");
    } else if (q1401 == 1 && r1401 == RO_U41) {
        if (q1301 != 1 || r1301 != RO_U43) {
            err = "901401 is the chip version (u41): needs paired 901301_u43.bin (1MB chip)";
            return false;
        }
        ok &= load_bank0_chippair(dir);
    } else { err = "wave file 901401_u41.bin not found"; return false; }

    // банк 1: порядок байт — свой для каждого файла (LE = наши/net, BE = rommix0)
    if (q1402 != 1) { err = "wave file 901402_u45.bin not found"; return false; }
    if (q1302 != 1) { err = "wave file 901302_u46.bin not found"; return false; }
    ok &= load_wave(1, 0x000000, dir + "/901402_u45.bin", r1402 == RO_B1_BE);
    ok &= load_wave(1, 0x100000, dir + "/901302_u46.bin", r1302 == RO_B1_BE);

    // ghost банков 2/3 теперь НЕОБЯЗАТЕЛЕН в обоих форматах. ЧТО ОТКЛОНЕЛИ: старое
    // «ghost обязателен в OTTO-режиме» — банки 2/3 на плате не подключены, ghost — лишь
    // снимок плавающей шины конкретного экземпляра; без него тишина вместо миража, ОС
    // это не слышно (ходы в 2/3 только у спецпрограмм).
    const char *gh = nullptr;
    if (q1301 == 1 && r1301 == RO_GHOST23) gh = "901301_u43.bin";
    else if (qgh == 1)                     gh = "901301_ghost_banks23.bin";
    if (gh)
        for (int bank = 2; bank <= 3; bank++) {
            ok &= load_wave(bank, 0x000000, dir + "/" + gh);
            load_wave(bank, 0x100000, dir + "/" + gh);   // отражение, как на железе
        }
    return ok;
}

// Claude (2026-11-17): вставить дискету. IP2 = плотность (C0E918: бит 2 входа = 1 -> HD, параметры C8/E3/C2,
//   0 -> DD, 88/F3/E1); IP1 переключаем — ОС ловит изменение (IPCR бит 5, C0E7FE -> C0EC64 сбрасывает кэш каталога).
bool Ts10::insert_disk(const std::string &path) {
    if (fdc.has_disk()) fdc.save();
    if (!fdc.load(path)) return false;
    duart.set_ip(2, fdc.is_hd());
    duart.set_ip(1, !(duart.ip & 2));
    return true;
}

void Ts10::eject_disk() {
    if (!fdc.has_disk()) return;
    fdc.save();
    fdc.eject();
    duart.set_ip(1, !(duart.ip & 2));
}

void Ts10::reset() {
    duart.reset();
    fdc.reset();
    otto.reset();
    esp.reset();
    memcpy(ram_os.data(), rom.data(), 8);   // векторы сброса: SSP и PC (как machine_reset в MAME)
    CpuScope cpu(*this);                    // Claude (2026-11-18): сброс — в контексте этой машины
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();
    total_cycles = 0;
}

// Claude (2026-11-17): NVRAM = RAM ОС (224 КБ) + верхняя RAM (64 КБ) [+ SQX-70 256 КБ, если включён].
//   Читаем и старый формат (128 КБ + 64 КБ, до 17.11): недостающее — нули.
std::vector<uint8_t> Ts10::save_nvram() const {
    std::vector<uint8_t> d(ram_os);
    d.insert(d.end(), ram_hi.begin(), ram_hi.end());
    if (sqx70) d.insert(d.end(), ram_sqx.begin(), ram_sqx.end());
    return d;
}

bool Ts10::load_nvram(const std::vector<uint8_t> &d) {
    const size_t old_os = 0x20000, os = ram_os.size(), hi = ram_hi.size(), sqx = ram_sqx.size();
    size_t os_part;
    if (d.size() == old_os + hi) os_part = old_os;
    else if (d.size() == os + hi || d.size() == os + hi + sqx) os_part = os;
    else return false;
    std::fill(ram_os.begin(), ram_os.end(), 0);
    std::copy(d.begin(), d.begin() + os_part, ram_os.begin());
    std::copy(d.begin() + os_part, d.begin() + os_part + hi, ram_hi.begin());
    if (d.size() == os + hi + sqx) std::copy(d.begin() + os + hi, d.end(), ram_sqx.begin());
    else std::fill(ram_sqx.begin(), ram_sqx.end(), 0);
    return true;
}

// Claude (2026-11-18): вне окна читаем PC из сохранённого контекста этой машины, а не из общего ядра
uint32_t Ts10::last_pc() const {
    return m68k_get_reg(cpu_depth > 0 ? NULL : (void *)cpu_ctx.data(), M68K_REG_PPC);
}

uint8_t *Ts10::ram_ptr(uint32_t a) {
    if (a < 0x38000) return &ram_os[a];
    if (sqx70 && a < 0x78000) return &ram_sqx[a - 0x38000];
    if (a >= 0x400000 && a < 0xc00000) return &ram_smp[a - 0x400000];
    if (a >= 0xff0000) return &ram_hi[a - 0xff0000];
    return nullptr;
}

uint8_t Ts10::io_read8(uint32_t a) {
    if (a >= 0x200000 && a < 0x200020) {
        if (!(a & 1)) return 0xff;
        int rg = (a >> 1) & 15;
        uint8_t v = duart.read(rg);
        // Arch (2026-12-04): WHAT: --io-log печатает ЧТЕНИЯ регистра данных панели (r11) с ненулевым
        //   значением. WHY: F4 — headless-нажатия (--down/--up) не меняют VFD, а в GUI работают;
        //   в io-log были только записи, не было видно, читает ли ОС rx панели вообще.
        // TRIED-REJECTED: печатать все r11 (шум на каждом поллинге); печатать r3 MIDI (не нужно для F4).
        if (log_io && rg == 11)
            fprintf(stderr, "DUART R11 = %02x t=%.4f\n", v, total_cycles / cpu_clock);
        return v;
    }
    // Claude: дисковод. ОС опрашивает 280001 (биты RQM/DIO/CB, как у uPD765) и пишет туда aux-команду 0x36 —
    //   это uPD72069, тот же, что в ASR-10, поэтому берём его модель. Данные — 280003, без DMA (ОС кладёт байты сама)
    if (a >= 0x280000 && a < 0x280004) { if (!(a & 1)) return 0xff; return fdc.read((a >> 1) & 1); }
    // Claude: 2C0001 — 4 входа, которые ОС опрашивает по таймеру и фильтрует от дребезга
    //   (код C016E0: биты 0..3, «0» = замкнуто). Похоже на педали/гнёзда. Пока «ничего не нажато» = 1
    if (a >= 0x2c0000 && a < 0x2c0004) return 0xff;
    if (a >= 0x300000 && a < 0x300080) {
        if (!(a & 1)) return 0xff;
        uint8_t v = otto.read((a >> 1) & 0x3f);
        if (log_io) fprintf(stderr, "OTTO R %06x = %02x pc=%06x\n", a, v, last_pc());
        return v;
    }
    if (a >= 0x380000 && a < 0x380200) {
        if (!(a & 1)) return 0xff;
        return esp.host_r((a >> 1) & 0xff);
    }
    if (log_unknown && unknown_budget > 0) { unknown_budget--; fprintf(stderr, "?? R %06x pc=%06x\n", a, last_pc()); }
    return 0xff;
}

void Ts10::io_write8(uint32_t a, uint8_t v) {
    // Claude (2026-11-17): --io-log теперь пишет и регистры DUART (кроме данных панели/MIDI, их сотни тысяч)
    // ПОЧЕМУ: для мини-ОС нужна точная последовательность настройки DUART (скорости, режимы, OPR) из родной ОС
    // ЧТО ОТКЛОНИЛИ: логировать THRA/THRB (регистры 3 и 11) — забивают лог байтами дисплея, а для настройки не нужны
    if (a >= 0x200000 && a < 0x200020) {
        if (a & 1) {
            int r = (a >> 1) & 15;
            if (log_io && r != 3 && r != 11) fprintf(stderr, "DUART W r%02d = %02x pc=%06x t=%.4f\n", r, v, last_pc(), total_cycles / cpu_clock);
            duart.write(r, v);
        }
        return;
    }
    if (a >= 0x280000 && a < 0x280004) { if (a & 1) fdc.write((a >> 1) & 1, v); return; }
    if (a >= 0x300000 && a < 0x300080) {
        if (a & 1) otto.write((a >> 1) & 0x3f, v);
        if (log_io && (a & 1)) fprintf(stderr, "OTTO W %06x = %02x pc=%06x\n", a, v, last_pc());
        return;
    }
    if (a >= 0x380000 && a < 0x380200) {
        if (a & 1) esp.host_w((a >> 1) & 0xff, v);
        // Claude (2026-11-17): ESP тоже попадает в --io-log (мини-ОС должна знать, трогает ли ОС ESP до HALT)
        static const bool dbg_esp = getenv("TS_DBG_ESP") != nullptr;   // Claude (2026-11-18): один раз
        if (log_io || dbg_esp) fprintf(stderr, "ESP W %02x = %02x pc=%06x t=%.4f\n", (a >> 1) & 0xff, v, last_pc(), total_cycles / cpu_clock);
        return;
    }
    if (log_unknown && unknown_budget > 0) { unknown_budget--; fprintf(stderr, "?? W %06x = %02x pc=%06x\n", a, v, last_pc()); }
}

uint32_t Ts10::read(uint32_t a, int sz) {
    a &= 0xffffff;
    uint32_t v = 0;
    for (int i = 0; i < sz; i++) {
        uint32_t x = a + i; uint8_t b;
        if (uint8_t *p = ram_ptr(x)) b = *p;
        else if (x >= 0xc00000 && x < 0xd00000) b = rom[x - 0xc00000];
        else b = io_read8(x);
        v = (v << 8) | b;
    }
    return v;
}

void Ts10::write(uint32_t a, uint32_t v, int sz) {
    a &= 0xffffff;
    for (int i = 0; i < sz; i++) {
        uint32_t x = a + i; uint8_t b = v >> (8 * (sz - 1 - i));
        if (x == watch_addr) fprintf(stderr, "WATCH W %06x = %02x pc=%06x t=%.4f\n", x, b, last_pc(), total_cycles / cpu_clock);
        if (uint8_t *p = ram_ptr(x)) *p = b;
        else if (x >= 0xc00000 && x < 0xd00000) {}   // ROM
        else io_write8(x, b);
    }
}

// --------------------------------------------------------------- панель
// Claude: протокол как у панели VFX/SD в MAME (esqpanel.cpp, rcv_complete):
//   0xFB xx  — запрос калибровки клавиатуры; на 0xFB 0xFD отвечаем 0xFF («калибровка в порядке»)
//   0xFF xx  — состояние лампочки кнопки (пока игнорируем)
//   остальное — на дисплей
void Ts10::panel_rx(uint8_t b) {
    if (log_panel) fprintf(stderr, "[PANEL] %02x %c\n", b, (b >= 0x20 && b < 0x7f) ? b : '.');
    if (panel_expect_calib) { panel_expect_calib = false; if (b == 0xfd) duart.rx_byte(1, 0xff); return; }
    if (panel_expect_light) {
        // Claude: лампочка кнопки: младшие 6 бит — номер, старшие 2 — состояние (0 выкл, 2 вкл, 3 мигает), как в MAME
        panel_expect_light = false;
        lights[b & 0x3f] = b >> 6;
        static const bool dbg_light = getenv("TS_DBG_LIGHT") != nullptr;   // Claude (2026-11-18): один раз
        if (dbg_light) fprintf(stderr, "LIGHT %d = %d t=%.3f\n", b & 0x3f, b >> 6, total_cycles / cpu_clock);
        return;
    }
    if (b == 0xfb) { panel_expect_calib = true; return; }
    if (b == 0xff) { panel_expect_light = true; return; }
    vfd.write(b);
}

// Claude: кнопка панели: 2 байта, [0x80|код] = нажата, [код] = отпущена, второй байт 0 (MAME esqpanel)
void Ts10::panel_button(int code, bool down) {
    duart.rx_byte(1, (down ? 0x80 : 0) | (code & 0x7f));
    duart.rx_byte(1, 0x00);
}

// --------------------------------------------------------------- такт
static inline int16_t to16(int32_t v20) {
    int32_t v = v20 >> 4;
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    return (int16_t)v;
}

// Claude: звуковой тракт OTTO -> ESP -> выход.
// КАК НАШЛИ: в загруженной ОС программе эффекта (листинг ESP) чтения идут из SER0, SER2, SER3,
//   а запись — только в SER1. Это та же схема, что у ASR-10 (esp_route {0,-1,1,2} в asr10.cpp):
//   канал OTTO 0 -> SER0, канал 1 -> SER2, канал 2 -> SER3, выход ESP = SER1 (L/R).
//   Канал OTTO 3 подмешиваем напрямую, мимо ESP (у ASR-10 «сухие» каналы тоже идут на выход).
// ЧТО ПРОБОВАЛИ И ОТКЛОНИЛИ: схема MAME esqpump (VFX/SD-1: каналы 1..3 -> SER0..5, выход SER6/7) —
//   у TS тишина: ОС кладёт голоса в канал 0, а выход программы не в SER3.
// Индексы ser[]: 0=SER0L 1=SER0R 2=SER1L 3=SER1R 4=SER2L 5=SER2R 6=SER3L 7=SER3R
// fx_enabled = false — без ESP, все каналы OTTO сразу в выход (для отладки).
void Ts10::otto_frame() {
    int32_t ch[12];
    otto.generate_frame(ch);
    double l = 0, r = 0;
    if (fx_enabled) {
        static const int route[4] = { 0, -1, 1, 2 };   // SER-порт -> канал OTTO (-1 = выход)
        for (int p = 0; p < 4; p++) {
            if (route[p] < 0) continue;
            esp.ser_w(p * 2, to16(ch[route[p] * 2]));
            esp.ser_w(p * 2 + 1, to16(ch[route[p] * 2 + 1]));
        }
        esp.run_frame();
        static const bool dbg_ser = getenv("TS_DBG_SER") != nullptr;   // Claude (2026-11-18): один раз
        if (dbg_ser) {
            static int peak[8] = {}; static uint64_t n = 0;
            for (int i = 0; i < 8; i++) peak[i] = std::max(peak[i], std::abs((int)esp.ser_r(i)));
            if (++n % 31250 == 0) { fprintf(stderr, "SER t=%.1f halted=%d pin=%d peaks:", total_cycles / cpu_clock, esp.halted(), (duart_out >> 6) & 1);
                for (int i = 0; i < 8; i++) { fprintf(stderr, " %d", peak[i]); peak[i] = 0; } fprintf(stderr, "\n"); }
        }
        if (!esp.halted()) { l = esp.ser_r(2) * 16.0; r = esp.ser_r(3) * 16.0; }
        l += ch[6]; r += ch[7];   // канал 3 мимо эффектов
    } else {
        for (int c = 0; c < 6; c++) { l += ch[c * 2]; r += ch[c * 2 + 1]; }
    }
    audio.push_back((float)(l / 524288.0));
    audio.push_back((float)(r / 524288.0));
}

void Ts10::run(int64_t clocks) {
    CpuScope cpu(*this);                    // Claude (2026-11-18): процессор этой машины на время прогона
    int64_t target = total_cycles + clocks;
    while ((int64_t)total_cycles < target) {
        int c = m68k_execute(32);
        total_cycles += c;
        fdc.run(c);
        // Claude (2026-11-17): индексный импульс дисковода на IP0 DUART.
        // КАК НАШЛИ: ОС 3.05 (C0E898) после SENSE DRIVE STATUS сбрасывает IPCR и ждёт бит 4 (изменение IP0);
        //   нет изменения ~0,7 с -> «DISK DRIVE NOT READY». Это индекс: 300 об/мин = раз в 200 мс, импульс ~4 мс.
        // ЧТО ОТКЛОНИЛИ: «готов» по ST3 READY контроллера — ОС на него не смотрит.
        if (fdc.motor && fdc.has_disk()) {
            idx_acc += c;
            if (idx_acc >= 0.2 * cpu_clock) idx_acc -= 0.2 * cpu_clock;
            duart.set_ip(0, idx_acc >= 0.004 * cpu_clock);     // 0 = идёт отверстие индекса
        } else duart.set_ip(0, true);
        duart_acc += c * (duart.xtal / cpu_clock);
        if (duart_acc >= 16) { duart.run(duart_acc); duart_acc = 0; }
        // OTTO: тактовая 16 МГц, кадр = 16 тактов на голос (MAME: 16_MHz_XTAL / (16 * 32))
        otto_acc += c;
        // Claude (2026-11-17): кадр OTTO в тактах процессора: 16 x (голосов + 1) тактов OTTO, пересчитанных на 16 МГц CPU
        otto_voices_cached = otto.active_voices();
        double frame_clocks = 16.0 * (otto_voices_cached + 1) * (cpu_clock / otto_clock);
        while (otto_acc >= frame_clocks) { otto_acc -= frame_clocks; otto_frame(); }
    }
}
