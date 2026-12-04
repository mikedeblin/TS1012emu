// Claude (2026-11-16): «двигатель» плагина — эмулятор TS в аудиопотоке хоста
// ЧТО делает: грузит ROM, гоняет машину ровно столько, сколько нужно на блок звука,
//   передискретизирует 31 250 Гц -> частоту хоста, принимает MIDI и нажатия кнопок из GUI,
//   отдаёт GUI снимок дисплея.
// ПОЧЕМУ так: вся работа с машиной — только в аудиопотоке (DUART и OTTO не потокобезопасны);
//   GUI общается через очередь кнопок и снимок дисплея под мьютексом.
// Claude (2026-11-18): экземпляров может быть несколько — контекст 68000 у каждой машины свой (ts10.cpp, CpuScope);
//   процессоры эмулируются по очереди под общим замком. Батарейка общая (один синт, несколько партий).
#pragma once
#include "ts10.h"
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <condition_variable>
#include <vector>

struct TsMidi { int32_t offset; std::vector<uint8_t> bytes; };

struct TsDisplay {
    char text[2][41];
    uint8_t attr[2][40];
    uint8_t lights[16];                 // Claude: лампочки панели: 0 выкл, 2 вкл, 3 мигает
    std::string status;                 // сообщение плагина (нет ROM, второй экземпляр…)
    std::string model = "TS-10";        // по найденной ОС: TS-10 или TS-12
    // Claude (2026-11-17): дисковод — что вставлено (полный путь, пусто = нет) и крутится ли мотор
    std::string disk;
    bool disk_motor = false;
};

class TsEngine {
public:
    TsEngine();
    ~TsEngine();
    bool boot(const std::vector<std::string> &rom_dirs);
    bool ok() const { return running; }
    void set_sample_rate(double sr) { host_rate = sr > 0 ? sr : 44100.0; }
    // аудиопоток: n кадров в L/R, события MIDI отсортированы по offset
    // Арч (25.11.2026): false = блок был тишиной (bypass/заморозка/нет ROM) — хосту честно ставим silenceFlags
    bool process(float *l, float *r, int32_t n, const std::vector<TsMidi> &midi);
    // Арч (04.12.2026): N1 — забрать байты, которые машина послала в UART внутри последнего process()
    //   (штампы — семплы блока; подробности и причины — у объявления очереди ниже). Возвращает число байт.
    size_t drain_out(std::vector<std::pair<int32_t, uint8_t>> &v)
    {
        std::lock_guard<std::mutex> g(mx_out);
        v.swap(outq);
        return v.size();
    }
    // любой поток
    void press(int code, bool down);
    void set_volume(double v01);        // слайдер громкости (канал АЦП 3)
    void snapshot(TsDisplay &d);
    std::vector<uint8_t> nvram();
    void restore_nvram(const std::vector<uint8_t> &d);
    // Claude (2026-11-17): дисковод и «батарейка». Всё из GUI/хоста — через очередь, применяется в аудиопотоке.
    void insert_disk(const std::string &path);
    void eject_disk();
    void reset_memory();                // как вынуть батарейку: память TS обнуляется, ОС инициализирует её заново
    // Claude (2026-11-18): папка данных — «TS10emu» РЯДОМ с TS10.vst3 (Mike: плагины лежат на отдельном диске,
    //   искать файлы в системных папках неудобно). Если туда писать нельзя — старая (legacy_dir).
    static std::string data_dir();      // где лежит/куда пишется всё: roms, disks, sysex, nvram.bin
    static std::string legacy_dir();    // старое место: ~/.local/share/TS10emu или %APPDATA%\TS10emu
    static bool data_dir_is_fallback(); // true — рядом с плагином писать нельзя, взята legacy_dir
    static std::string module_path();   // путь к самому файлу плагина (.so / .vst3-DLL), UTF-8
    static std::string disks_dir();     // .../disks — сюда класть образы дискет
    // Claude (2026-11-18): SysEx из файла. Читает .syx (в потоке GUI), режет на сообщения F0…F7 и ставит в очередь;
    //   машина получает их по одному с паузой. Возвращает число сообщений (0 — в файле нет SysEx), err — причина.
    int send_sysex_file(const std::string &path, std::string &err);
    static std::string sysex_dir();     // .../sysex — откуда открывать; принятое от TS — в .../sysex/received
    std::string take_notice();          // разовое сообщение для окошка (отправлено/сохранено), пусто — нет

    // Арч (25.11.2026): «память тембра». Железо возвращает выбранный тембр само, а эмуляция — нет:
    //   тёплая ветка прошивки восстанавливает банки, но НЕ страницу/программу (проверено трассировкой,
    //   ARCH_NOTES 25.11; у rommix0 так же, он лечит так же — его решение A105).
    // ЧТО: слушаем bank/program на обоих проводах (MIDI IN от хоста и MIDI OUT машины) и запоминаем;
    //   через ~4,7 с после старта один раз играем сохранённое в MIDI IN машины.
    // ПОЧЕМУ и OUT тоже: тембр выбирают и кнопками панели плагина — хост при этом ничего не шлёт,
    //   а машина сама объявляет выбор «Bn 00 msb 20 lsb Cn pp» (замер exp_out 25.11).
    // ЧТО ОТКЛОНЕЛИ: править байт RAM 0x000FA (нет банков, привязка к карте RAM — rommix0 отказался);
    //   список пресетов VST3 (128×128 тембров, имена тембра живут только на экране синтезатора);
    //   хранение «сырых» байт провода, как у rommix0 — храним смысл (канал/банк/программа), меньше мусора.
    struct Sel { int ch = -1, msb = 0, lsb = 0, prog = -1; };   // prog < 0 = тембр не наблюдался
    void set_select(int ch, int msb, int lsb, int prog);        // из setState (поток GUI)
    Sel get_select();                                           // для getState (поток GUI)

    // Арч (25.11.2026): «спящий режим» и bypass хоста. Mike 25.11: «когда он не звучит, он не должен
    //   жрать ресурсы (но всегда должен быть готов к работе)» и «если выбран bypass в DAW, плагин
    //   отключается, освобождая ресурсы».
    // ЧТО: машину глушим целиком (68000 и DSP): по тишине — когда ОС загрузилась, 2 с мёртвого выхода
    //   и пусты очереди (см. can_freeze); по bypass — немедленно. Просыпается на первое событие
    //   хоста/кнопку/диск за 1 блок, нота не теряется: посылка подаётся в том же блоке, что разбудил.
    // ПОЧЕМУ так, а не MULTI-режимом (одна машина на все дорожки): Mike — «современные музыканты
    //   привыкли: кинул плагин на дорожку — играет»; MULTI остаётся служебным режимом самой машины.
    // ПОСЛЕДСТВИЯ (приняты осознанно): машинное время отстаёт от хостового на длительность сна — нота
    //   звучит мгновенно, но темп внутреннего секвенсора TS после долгого сна «поплывёт»; мигающий
    //   курсор дисплея замирает на последнем кадре (просыпается любым нажатием). Побитовую точность
    //   офлайн-рендеров это ломает — для них TS10_FREEZE=0 (смоуки и рендеры идут именно так).
    // ЧТО ОТКЛОНЕЛИ: будить по любому вызову process() — DAW зовёт и на тишине, машина не спала бы никогда;
    //   «догон» машинного времени после сна рывком — xrun в первом же блоке.
    // НЕ ПУТАТЬ С: у rommix0 при bypass машина намеренно живёт и ловит note-off (docs/tsapp.md). Слово
    //   Mike — спать; потерянные в bypass note-off гасит CC123 при выходе (all_notes_off).
    void set_bypass(bool on);
    bool bypassed() const { return bypass.load(); }

private:
    Ts10 *ts = nullptr;
    bool running = false, owner = false;
    double host_rate = 44100.0;
    std::deque<float> fifo;             // кадры 31 250 Гц, L R L R …
    double pos = 0;                     // дробная позиция ресемплера
    float prev_l = 0, prev_r = 0;
    std::mutex mx;                      // кнопки, снимок дисплея, NVRAM
    std::vector<std::pair<int, bool>> buttons;
    TsDisplay disp{};
    std::vector<uint8_t> pending_nvram; bool nvram_dirty = false;
    std::vector<uint8_t> last_nvram;
    int nvram_counter = 0;
    std::atomic<int> volume{1000};
    // Claude (2026-11-17): запросы дисковода из GUI (0 = нет, 1 = вставить disk_req_path, 2 = вынуть) и сброс памяти
    int disk_req = 0; std::string disk_req_path; bool mem_reset_req = false;
    std::string disk_path;              // что сейчас в дисководе (меняет только аудиопоток)
    // батарейка: отдельный поток раз в 30 с пишет NVRAM в файл, если она изменилась
    std::thread battery;
    std::mutex bmx; std::condition_variable bcv; bool bstop = false;
    std::vector<uint8_t> battery_saved;
    void battery_loop();
    void battery_write(const std::vector<uint8_t> &nv);
    static std::string battery_path();
    void run_until(size_t frames);
    // Арч (25.11.2026): разборчик bank/program (см. Sel выше). Работает в потоке машины (audio/idle —
    //   оба под emu_mx), поэтому поля lp_* без замка; сохранённый Sel — под selmx (его читает GUI).
    void learn_byte(uint8_t b);              // вызывают оба «прослушателя»: хост→машина и машина→хост
    void check_replay();                     // одна подача сохранённого выбора после конца загрузки ОС
    uint8_t lp_st = 0; int lp_nd = 0; uint8_t lp_cc = 0;   // running status, счётчик байтов, номер CC
    int lp_msb = 0, lp_lsb = 0;                            // последний виденный банк (0,0 — как на проводе у TS)
    // Арч (25.11.2026): журнал удерживаемых нот — ключевое для паники после bypass. ПОЧЕМУ: CC123 на
    //   заводе бесполезен — TS-12 игнорит All Notes Off при выключенном переключателе ALL-OFF (мануал 3810;
    //   тест 25.11 подтвердил: нота не снимается). Ведём битовую карту нажатых клавиш по обоим проводам,
    //   при отпускании bypass шлём явные note-off ровно по потерянным нотам.
    uint64_t lp_held[16][2] = {};                          // bitmask 128 клавиш на канал
    int lp_key = -1;                                       // клавиша нотной посылки в разборе
    Sel sel{}; std::mutex selmx;
    bool sel_req = false; Sel sel_pending{}; bool replay_armed = false;   // запрос из setState (под mx) и взвод повтора
    // Claude (2026-11-17): кадров OTTO после последнего сброса машины — чтобы через ~4,5 с (ОС готова)
    //   один раз послать «колёса в покое»: колесо модуляции 0, высота тона по центру, на всех 16 каналах
    uint64_t frames_since_reset = 0; bool wheels_sent = false;
    void machine_reset() { ts->reset(); fifo.clear(); frames_since_reset = 0; wheels_sent = false; }
    void check_wheels();
    // Claude (2026-11-18): машина работает и без Play. Многие DAW не зовут process(), пока транспорт стоит, —
    //   тогда фоновый поток сам двигает машину: загрузку ОС на полной скорости, дальше в реальном времени
    //   (звук выбрасывается). emu_mx — кто сейчас крутит машину: аудиопоток или фоновый.
    std::mutex emu_mx;
    std::thread idle;
    std::atomic<bool> idle_stop{false};
    std::atomic<int64_t> last_process_ms{-100000};
    bool idled = false;
    void idle_loop();
    // Арч (25.11.2026): состояние сна (смысл — у set_bypass). frozen/bypass_seen/panic_after трогает
    //   только «поток машины» (аудио или idle — оба под emu_mx), поэтому без атомиков.
    bool freeze_enabled = true;                  // TS10_FREEZE=0 — никогда не спать (побитовому эталону смоуков нужен полный ход)
    std::atomic<bool> bypass{false};             // пишет поток хоста (set_bypass), читает поток машины
    bool frozen = false, bypass_seen = false, panic_after = false;
    uint64_t last_sound_frame = 0;               // кадр OTTO, когда на выходе машины был звук > −110 дБ
    // Арч (26.11.2026): гард «успокоившегося дисплея» — машинный кадр последней записи ОС в память VFD.
    // ПОЧЕМУ: PC/переключение страницы заставляет ОС заново выводить страницу (~135 мс посимвольно,
    //   ts_cli 25.11 t=9.101 «U0-0 BAB»); таймер сна считается от ПОСЛЕДНЕГО ЗВУКА, а перерисовка
    //   звука не издаёт — машина засыпала посреди строки, панель показывала осколок («U1-0 ST», кадр Mike).
    //   Сон наступать не раньше SETTLE после последней записи в VFD; сама возможность спать цела.
    // ЧТО ОТКЛОНЕНО: будить по last_process_ms (внешний MIDI провода кликом не является),
    //   не спать при открытом редакторе (жрёт ресурсы — прямо против правила Mike).
    uint64_t vfd_settle_frame = 0;
    std::atomic<int64_t> last_gui_ms{-100000};   // последний клик панели/диска/SysEx: 500 мс даём машине дорисовать
    bool can_freeze();                           // условия сна (только из потока машины под emu_mx)
    void all_notes_off();                        // только из потока машины: note-off по журналу held + CC120/123 страховкой
    // Claude (2026-11-18): SysEx туда и обратно
    std::deque<std::vector<uint8_t>> sx_out;     // очередь к TS (под mx: GUI кладёт, машина забирает)
    uint64_t sx_next_frame = 0;                  // раньше этого кадра следующее сообщение не подаём
    void feed_sysex();
    std::vector<uint8_t> sx_cur; bool sx_in = false;   // собираем то, что TS шлёт в MIDI Out (поток машины)
    std::mutex rxmx; std::vector<uint8_t> sx_got; int64_t sx_got_ms = 0; int sx_got_n = 0;

    // Арч (04.12.2026): N1 — MIDI OUT в хост. Байты из UART машины (хук ch0 TX в boot) встают в
    //   очередь ТОЛЬКО внутри окна процесса process() (флаг pumping) и со штампом семпла блока;
    //   плагин собирает из них события хосту (см. midi_assembler.h).
    // ПОЧЕМУ байты вне окна (поток idle, precook выключателя) выбрасываются: в этот момент нет
    //   аудиоблока, и событие приехало бы хосту «вне времени» — честнее потерять, чем впрыгнуть поздно.
    //   ЧТО ОТКЛОНЕЛИ: копить всё подряд — на старте транспорта вывалился бы букет устаревших сообщений.
    //   Реалтайм-байты (>=0xF8, включая MIDI clock) не проходят — тайминг в DAW задаёт хост; счётчик ниже.
    std::mutex mx_out;
    std::vector<std::pair<int32_t, uint8_t>> outq;   ///< {семпл внутри блока, байт}
    uint64_t outq_drop = 0, outq_rt = 0;             ///< переполнение очереди / отброшенный реалтайм
    int32_t cur_sample = 0;                          ///< текущий семпл внутри process()
    std::atomic<bool> pumping { false };
    std::string notice;                          // под mx
    void flush_received();
    void apply_pending();
    void pull_display();
    static std::atomic<int> instances;
};
