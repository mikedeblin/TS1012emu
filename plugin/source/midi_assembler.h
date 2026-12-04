#pragma once
// Арч (04.12.2026): N1 — сборщик MIDI-сообщений из потока байтов машины.
// WHAT: поток байтов UART машины (с running status и SysEx) -> целые сообщения.
// WHY: API событий VST3 (legacy IEventList) принимает сообщения, а не байты; running status
//   машины может переходить через границу процесс-блока, поэтому состояние живёт в плагине,
//   а не в движке: движок не знает про хост, а тестировать сборку можно без плагина (tools/midasbench.cpp).
// ЧТО ОТКЛОНЕЛИ: сборку внутри TsEngine — смешение слоёв и нет юнит-покрытия; отдельную очередь
//   готовых сообщений в движке — лишний буфер, байтовая очередь и так атомарна.
#include <cstdint>
#include <vector>

namespace ts {

struct MidiAssembler
{
    struct Msg
    {
        uint8_t st;          ///< статус-байт сообщения
        uint8_t d1, d2;      ///< байты данных (d2 значим при n == 2)
        int n;               ///< число байт данных (0..2)
    };

    // emit(Msg) — канал/системные; syx(bytes) — собранный SysEx вместе с F0..F7.
    // Байты реалтайма (>=0xF8) сюда не приходят — движок отрезает их раньше (MIDI clock хосту не нужен,
    // тайминг задаёт DAW); проверка ниже оставлена на всякий случай.
    template <class FC, class FS>
    void byte(uint8_t b, FC &&emit, FS &&syx)
    {
        if (b == 0xF0) { sx = true; sxv.assign(1, b); return; }
        if (b == 0xF7)
        {
            if (sx) { sxv.push_back(b); syx(sxv); }
            sx = false;   // одиночный F7 без F0 — мусор, проглотить
            return;
        }
        if (b >= 0xF8) return;
        if (b & 0x80)
        {
            // Новый статус завершает и running status, и необорванный SysEx (машина их не рвёт — страховка).
            sx = false;
            got = 0;
            st = -1;
            need = 0;
            if (b >= 0x80 && b <= 0xEF)
            {
                st = b;
                need = ((b & 0xF0) == 0xC0 || (b & 0xF0) == 0xD0) ? 1 : 2;  // PC и канал-AT — 1 байт
            }
            else if (b == 0xF1 || b == 0xF3) { st = b; need = 1; }
            else if (b == 0xF2) { st = b; need = 2; }
            else if (b == 0xF6 || b == 0xFA || b == 0xFB) { Msg m{ b, 0, 0, 0 }; emit(m); }  // данных нет
            // F4/F5/F7/FF и undefined — игнор; running status после них сброшен (как требует миди-спека)
            return;
        }
        if (sx) { sxv.push_back(b); return; }
        if (st < 0 || need == 0) return;   // данные без статуса — осиротели
        if (got == 0) d1 = b;
        got++;
        if (got == need)
        {
            Msg m{ (uint8_t)st, d1, (uint8_t)(got == 2 ? b : 0), got };
            emit(m);
            // running status живёт только для канальных сообщений; для системных — ждём новый статус
            st = (st >= 0xF0) ? -1 : st;
            got = 0;
        }
    }

    int st = -1, need = 0, got = 0;   ///< текущий статус, сколько данных ждём, сколько собрано
    uint8_t d1 = 0;
    bool sx = false;
    std::vector<uint8_t> sxv;         ///< SysEx в сборке
};

} // namespace ts
