// Claude (2026-11-16): текстовая модель дисплея 2x40 семейства VFX/SD/TS
// ПОЧЕМУ так: команды взяты из MAME esqvfd.cpp (esq2x40_device::write_char):
//   0x20..0x7F символ, 0x80..0xCF позиция курсора (>=40 — вторая строка), 0xD0.. атрибуты/служебные.
//   Атрибуты: 0xD0 мигание, 0xD1/0xE8 сброс, 0xD2 мигающее подчёркивание, 0xD3 подчёркивание;
//   0xF5/0xF6 — сохранить/вернуть позицию курсора (без F6 значения на страницах писались в начало строки)
#pragma once
#include <cstdint>
#include <string>

class Vfd2x40 {
public:
    char text[2][41];
    uint8_t attr[2][40];               // Claude: 1 = подчёркнут, 2 = мигает (как AT_UNDERLINE/AT_BLINK в MAME)
    uint8_t cur_attr = 0;
    int x = 0, y = 0, sx = 0, sy = 0;
    bool changed = false;
    Vfd2x40() { clear(); }
    void clear() {
        for (int r = 0; r < 2; r++) { for (int c = 0; c < 40; c++) { text[r][c] = ' '; attr[r][c] = 0; } text[r][40] = 0; }
        x = y = 0; changed = true;
    }
    void write(uint8_t d) {
        if (d >= 0x80 && d < 0xd0) { int p = d & 0x7f; y = p >= 40 ? 1 : 0; x = p % 40; return; }
        if (d >= 0xd0) {
            if (d == 0xd4) { if (++x >= 40) { x = 0; y ^= 1; } }
            else if (d == 0xd5) { if (--x < 0) { x = 39; y ^= 1; } }
            else if (d == 0xd6) clear();
            else if (d == 0xd0) cur_attr |= 2;
            else if (d == 0xd1 || d == 0xe8) cur_attr = 0;
            else if (d == 0xd2) cur_attr |= 3;
            else if (d == 0xd3) cur_attr |= 1;
            else if (d == 0xd9) { attr[y][x] |= 1; changed = true; }
            else if (d == 0xdb) { attr[y][x] &= ~1; changed = true; }
            else if (d == 0xf5) { sx = x; sy = y; cur_attr = 0; }
            else if (d == 0xf6) { x = sx; y = sy; cur_attr = attr[y][x]; }
            else if (d == 0xfd) clear();
            return;
        }
        // Claude (2026-11-18): 0x7F — служебный байт, НЕ символ: ОС шлёт его сразу после позиции курсора перед
        //   именем поля (снятие выделения, заставка). ПОЧЕМУ пропускаем: раньше он рисовался и сдвигал курсор —
        //   имя уезжало на 1 вправо, слипалось с соседним, а у правого поля 2-й строки последний символ
        //   переносился в начало 1-й и затирал «U» в «U0-6» (снимки Mike 18.11). Во всех 24 случаях лога 7F
        //   стоит только перед полем, в видимом тексте не встречается.
        if (d == 0x7f) return;
        if (d >= 0x20) {
            text[y][x] = (char)d; attr[y][x] = cur_attr; changed = true;
            if (++x >= 40) { x = 0; y ^= 1; }
        }
    }
    std::string str() const {
        std::string a[2];
        for (int r = 0; r < 2; r++) for (int c = 0; c < 40; c++) a[r] += attr[r][c] & 2 ? '*' : attr[r][c] & 1 ? '_' : ' ';
        return std::string("|") + text[0] + "|\n " + a[0] + "\n|" + text[1] + "|\n " + a[1];
    }
};
