// Claude (2026-11-16): машина Ensoniq TS-10/TS-12 — процессор, память, DUART, OTTO, ESP
// ПОЧЕМУ так: карта памяти взята из MAME (src/mame/ensoniq/esqkt.cpp, ts_map), а модели
//   чипов (DUART, ES5506 OTTO, ES5510 ESP, ядро Musashi) — из открытого эмулятора ASR-10 (dudumil),
//   потому что у ASR-10 те же чипы. Своя здесь только «обвязка» TS.
// НЕ НАСТУПАТЬ: у ASR-10 процессор MC68302 со встроенной периферией и картой chip-select,
//   у TS обычный 68000 — поэтому asr10.cpp не правим, а пишем отдельный класс.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include "duart.h"
#include "es5506.h"
#include "es5510.h"
#include "vfd2x40.h"
#include "fdc.h"

class Ts10 {
public:
    Ts10();
    // Claude: ОС — две EPROM: hi = чётные байты, lo = нечётные (как ROMX_LOAD ... ROM_SKIP(1) в MAME)
    bool load_os(const std::string &hi, const std::string &lo);
    // Claude: волновая ROM в банк OTTO 0..3 со смещением в словах; пустое место читается нулями (тишина, а не шум)
    //   Раскладка найдена по адресам голосов OTTO (банк 1 = 901402 + 901302 + 901301, банк 0 = 901401)
    // Арч (23.11.2026): be=true — файл хранит слова big-endian (формат «чиповых» дампов
    //   rommix0); по умолчанию false = наш OTTO-вид (LE). Нужен, чтобы один плагин грузил
    //   обе линии файлов без ручного переупаковывания.
    bool load_wave(int bank, uint32_t word_offset, const std::string &path, bool be = false);
    bool load_default_waves(const std::string &dir);
    // Арч (24.11.2026): причина отказа load_default_waves (нет файла / неизвестный CRC) —
    // плагин показывает её на дисплей, CLI пишет в stderr. Пусто = отказа не было.
    std::string wave_error;
    // Арч (23.11.2026): склейка банка 0 из чиповой пары u41+u43 (формат rommix0), формула — см. ts10.cpp
    bool load_bank0_chippair(const std::string &dir);
    // Арч (23.11.2026): отладочный доступ к банкам волн (только чтение) — им проверяли, что
    //   чиповый и OTTO-форматы загружают в память ПОБИТОВО одно и то же
    const std::vector<uint16_t>& wave_bank(int b) const { return wave[b & 3]; }
    void reset();
    // Claude (2026-11-17): дисковод. insert_disk/eject_disk — как вставить/вынуть дискету: образ в контроллер
    //   плюс импульс «смена дискеты» на IP1 DUART; плотность (HD/DD) — на IP2. Индекс — в run() на IP0.
    bool insert_disk(const std::string &path);
    void eject_disk();
    // Claude: память с батарейкой — RAM ОС (128 КБ) + верхняя RAM (64 КБ); в VST сохраняется вместе с проектом
    std::vector<uint8_t> save_nvram() const;
    bool load_nvram(const std::vector<uint8_t> &d);
    void set_pot(int sel, int value) { pot_override[sel & 7] = value; }   // АЦП: 3 = громкость, 2 = колесо
    void run(int64_t cpu_clocks);
    uint64_t cycles() const { return total_cycles; }
    double cpu_clock = 16000000.0;
    // Claude (2026-11-17): такт OTTO — свой кварц 30,47618 МГц / 2 = 15,238 МГц (ECX-1278 на плате Mike, как у ASR-10),
    //   не 16 МГц, как в MAME для TS. Частота кадров = 15,238 МГц / (16 x 32) = 29 762 Гц.
    // ИСТОРИЯ: с 16 МГц было +120 центов; с 15,238 оставалось +30 — это было НЕ от такта, а от колеса высоты
    //   тона: оно на канале АЦП 0 (см. ts10.cpp read_pot) и стояло на 0, ниже мёртвой зоны (128..768) => +29 центов.
    //   Версия 0.4.5 подгоняла такт под 15,000 МГц — ОТКЛОНЕНО: маскировало колесо, и MIDI-bend «центр» давал -29.
    //   Сейчас: органы A4 440,2 / 439,3, A3 220,1 Гц, с MIDI-bend 64 — то же самое.
    double otto_clock = 30476180.0 / 2;
    double sample_rate() const { return otto_clock / (16.0 * (otto_voices_cached + 1)); }
    int otto_voices_cached = 31;

    // шина процессора (вызывается из Musashi)
    uint32_t read(uint32_t a, int sz);
    void     write(uint32_t a, uint32_t v, int sz);
    uint32_t last_pc() const;

    Duart  duart;
    ES5506 otto;
    ES5510 esp;
    Fdc    fdc;                        // uPD72069 (как у ASR-10): 280001 = статус/aux, 280003 = данные
    Vfd2x40 vfd;
    uint8_t lights[64] = {};           // Claude: лампочки панели (0 выкл, 2 вкл, 3 мигает)                       // текст дисплея, собранный из байт панели

    // панель: байты от процессора приходят сюда (канал B DUART)
    void panel_rx(uint8_t b);
    void panel_button(int code, bool down);
    // Claude (2026-11-17): MIDI OUT (канал A DUART) — байты наружу; нужен для отладки мини-ОС (дамп волн по SysEx)
    std::function<void(uint8_t)> midi_out;
    bool log_panel = false, log_io = false, log_unknown = true;
    int  unknown_budget = 200;
    uint32_t watch_addr = 0xffffffff;  // Claude: отладка — печатать каждую запись в этот адрес
    uint32_t break_pc = 0xffffffff;    // Claude: отладка — печатать регистры при попадании на этот адрес

    uint16_t sample_word(int bank, uint32_t addr) const;   // Arch (30.11.2026): ОТТО-выборка слова; публично для стендов

    std::vector<float> audio;          // стерео, частота OTTO
    bool fx_enabled = true;
    // Арч (30.11.2026): модель. true = TS-12: гнёзда S8/S9 заняты дополнительными волновыми
    //   ROM (банки 2/3 = wave[]); false = TS-10: те же гнёзда — SIMM RAM пользователя, и
    //   банки 2/3 читаются из ram_smp (см. sample_word). Движок ставит флаг по имени файла ОС.
    bool ts12 = false;
    bool sqx70 = false;                // Claude (2026-11-17): эмулировать SQX-70 (+256 КБ памяти секвенсора)            // Claude: false = без ESP, все каналы OTTO сразу в выход
private:
    std::vector<uint8_t> rom;          // 1 МБ, C00000-CFFFFF
    // Claude (2026-11-17): RAM ОС 0-37FFF (224 КБ), а не 0-1FFFF, как в MAME. КАК НАШЛИ: ОС (C0C8A6) пишет 1234
    //   в 038000 — есть ли SQX-70; нет — конец памяти секвенсора 038000, есть — 078000. С 128 КБ песни больше
    //   ~100 КБ (AQUARELL с дискеты Mike) грузились с «BAD SEQUENCE DATA». На плате 2 x SRM20100 (128K x 8).
    std::vector<uint8_t> ram_os;       // 000000-037FFF
    std::vector<uint8_t> ram_sqx;      // 038000-077FFF — расширение секвенсора SQX-70 (если sqx70)
    std::vector<uint8_t> ram_hi;       // FF0000-FFFFFF
    std::vector<uint8_t> ram_smp;      // 400000-BFFFFF, сэмплы пользователя
    std::vector<uint16_t> wave[4];     // волновые ROM по банкам OTTO (16-бит слова)
    uint8_t duart_out = 0;
    bool irq_duart = false, irq_otto = false;
    void update_irq();
    int pot_override[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };             // выходной порт DUART: выбор канала АЦП
    bool panel_expect_calib = false, panel_expect_light = false;

    // Claude (2026-11-18): несколько машин в одном процессе (несколько экземпляров VST). Ядро Musashi одно на процесс,
    //   поэтому у каждой машины свой сохранённый контекст 68000; run()/reset() подставляют его под общим замком
    //   (CpuScope в ts10.cpp). Прерывание вне своего окна только запоминается (irq_level) и ставится при входе.
    std::vector<uint8_t> cpu_ctx;
    int irq_level = 0, cpu_depth = 0;
    friend struct CpuScope;
    uint64_t total_cycles = 0;
    double idx_acc = 0;                // Claude (2026-11-17): фаза оборота дискеты для индексного импульса
    double duart_acc = 0, otto_acc = 0;
    void otto_frame();
    uint8_t *ram_ptr(uint32_t a);
    uint8_t io_read8(uint32_t a);
    void io_write8(uint32_t a, uint8_t v);
};

extern thread_local Ts10 *g_ts;
