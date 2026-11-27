# TS-10 Emulator — эмулятор Ensoniq TS-10 / TS-12 (VST3)

Русский | [English](README.en.md)

<img src="ts10emu.png" width="1024">

v1.0.0.1 · Mike Deblin · GPL-3.0 · Windows x64 и Linux x86_64

Это не сэмпл-библиотека и не пересинтез звуков. Внутри **родная ОС прибора запускается на
эмулированной плате**: процессор 68000 (Musashi), волновой генератор ES5506 OTTO и чип эффектов
ES5510 ESP (модели, происходящие из MAME), SCN2681 DUART (MIDI и панель) и контроллер дисковода.
Поэтому он и ведёт себя как настоящий TS: программы со временем меняются, ОС сама загружает свою
программу эффектов в ESP, хвосты реверберации — настоящие.

Не эмулируется: клавиатура TS (играешь со своей), SCSI (SQX-70, CD-ROM — ОС их опрашивает, не
находит и работает дальше, ровно как на машине без этих карт) и прерывание OTTO (отключено и в
MAME; ОС опрашивает прибор сама).

## ROM-файлы

ROM-файлы — это копирайт Ensoniq, и они **не входят** в поставку: их подбираешь сам, в идеале —
дампом со своего TS-10 / TS-12.

Поддерживаются образы ОС: TS-10 3.05 / 3.10 (`ts10_305h.bin`+`ts10_305l.bin`,
`ts10_310h.bin`+`ts10_310l.bin`) и TS-12 3.05 / 3.10 (`ts12_305h.bin`+`ts12_305l.bin`,
`ts12-v310-hig.bin`+`ts12-v310-low.bin`).

Нужны четыре волновых файла: `901401_u41.bin`, `901402_u45.bin`, `901302_u46.bin`, `901301_u43.bin`.

Работают и почиповые дампы, и снятые с шины OTTO (результат побитово одинаковый). Волновые файлы
проверяются по встроенной таблице CRC32: битый или незнакомый дамп отклоняется с именем и напечатанным
CRC32, а не молча играет неправильно.

## Установка

1. Положи папку `TS10.vst3` туда, где твоя DAW ищет VST3: `~/.vst3/` на Linux,
   `C:\Program Files\Common Files\VST3` на Windows. Никаких дополнительных рантаймов не нужно.
2. При первом запуске плагин создаёт рядом с собой папку данных `TS10emu`. В `TS10emu/roms/`
   положи пару файлов ОС и четыре волновых. Если папка установки доступна только на чтение, плагин
   уходит в `~/.local/share/TS10emu` или `%APPDATA%\TS10emu`; переменная `TS10_ROMS` имеет приоритет
   над обоими путями.
3. Пересканируй плагины и вставь **TS-10 Emulator** как инструмент.

## Как пользоваться

- Program change, bank select, pitch bend и mod wheel работают. На панели — дисплей 2×40, клавиши
  панели и громкость; «Open folder» открывает папку данных.
- **Тембр запоминается.** Плагин учитывает bank/program с двух проводов (от хоста и с собственного
  MIDI Out синтезатора) и восстанавливает выбор при загрузке экземпляра.
- **Синтезная память (`nvram.bin`) общая у всех экземпляров** — это один синтезатор, у которого
  разные партии играют разные экземпляры. Она же хранится в проекте DAW. Двойной клик по «Reset
  memory» — то же самое, что вынуть батарейку.
- **Много экземпляров — это нормально** (я проверяю на 14 треках в реальном проекте), а **простаивающие ничего не стоят**:
  после ~2 секунд тишины машина "засыпает" и просыпается от первой ноты, в том же аудио-блоке.
  `TS10_FREEZE=0` отключает парковку (нужно для побитового офлайн-рендера).
- **Размер окна — на твой вкус:** тяни за штрихованный правый нижний угол панели или за рамку
  окна плагина в DAW (от 0.6× до 3×; панель перерисовывается в векторе, текст не мылится).
  Каждый проект запоминает свой размер — он сохраняется вместе с проектом.
- Образы дискет (`.img .edt .eft .eda .ede`) кладутся в `TS10emu/disks/`; кнопка «SysEx…» отправляет
  `.syx`.

## Сборка из исходников

Linux (Ubuntu/Debian):

```
sudo apt install build-essential cmake git libx11-xcb-dev libxcb-util-dev libxcb-cursor-dev \
  libxcb-xkb-dev libxcb-keysyms1-dev libxkbcommon-dev libxkbcommon-x11-dev libcairo2-dev \
  libpango1.0-dev libgtkmm-3.0-dev libfontconfig1-dev libfreetype-dev fonts-dejavu-core
cmake -S plugin -B build-vst -DCMAKE_BUILD_TYPE=Release
cmake --build build-vst -j --target TS10        # → build-vst/VST3/Release/TS10.vst3
```

Windows x64 собирается кроссом из-под Linux через MinGW-w64 (`apt install mingw-w64`). CMake
нужен файл тулчейна, описывающий цель (`mingw_toolchain.cmake`, лежит в корне репозитория):

```cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(TOOLCHAIN_PREFIX x86_64-w64-mingw32)
set(CMAKE_C_COMPILER   ${TOOLCHAIN_PREFIX}-gcc)
set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PREFIX}-g++)
set(CMAKE_RC_COMPILER  ${TOOLCHAIN_PREFIX}-windres)

set(CMAKE_FIND_ROOT_PATH /usr/${TOOLCHAIN_PREFIX})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# static GCC runtime: the user must not need libgcc DLLs next to the plug-in
set(CMAKE_EXE_LINKER_FLAGS_INIT    "-static-libgcc -static-libstdc++")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static-libgcc -static-libstdc++")
```

```
cmake -S plugin -B build-win -DCMAKE_TOOLCHAIN_FILE=mingw_toolchain.cmake -DVST3_SDK_ROOT=<path to SDK>
cmake --build build-win -j --target TS10
```

VST3 SDK 3.8 подтягивается автоматически, либо укажи `-DVST3_SDK_ROOT` на свою копию. Проверить
плагин без DAW можно так: конфигурируй с `-DTS10_VST_TESTHOST=ON` и запусти
`minihost TS10.vst3 out.wav 12 7 69` (рендерит 12 с WAV, нота 69 на 7-й секунде).

## Лицензии

- 68000 CPU — Musashi, Карл Стенеруд (`musashi/LICENSE-Musashi.txt`)
- Модели ES5506 OTTO и ES5510 ESP, карта памяти, протокол панели и дисплея — производные от MAME
  (BSD-3-Clause; в `LICENSES/BSD-3-Clause-MAME.txt` перечислены файлы и правообладатели)
- Модели DUART и контроллера дисковода — проект `dudumil/Ensoniq-ASR-10-Emulator` (GPL-3.0)
- VST3 SDK 3.8 (MIT) и VSTGUI (BSD-3-Clause) от Steinberg Media Technologies

Поскольку часть работы происходит от кода под GPL-3.0, **весь эмулятор распространяется под GPL-3.0**
(полный текст — `LICENSES/GPL-3.0.txt`). Для бинарника, скачанного со страницы релиза, соответствующие
исходники — архив `Source code` на той же странице релиза и этот репозиторий.

## Дисклеймер

**ROM-файлы.** 
Ни бинарник, ни исходники не содержат, не встраивают, не ссылаются и не хостят ниодного образа ROM, прошивки или сэмплов из изделий Ensoniq. 

ROM — это входные данные, которые пользователь приносит сам. 
Если тебе прислали плагин вместе с ROM-файлами, они пришли не от меня.

**Внешний вид.** Панель редактора нарисована в коде примитивами VSTGUI и системными шрифтами; в бандле нет ни одного графического ассета. Это стилизация, а не копия арт-оформления, логотипа или оформления прибора. Один элемент сознательно смоделирован с прибора: двухстрочный флуоресцентный дисплей, включая форму знаков (таблица состояний сегментов в 192 байта, с указанием MAME как источника) — потому что этот дисплей единственное место, где машина показывает, что выбрано.

**Товарные знаки.** Ensoniq, TS-10, TS-12, ASR-10, EPS, ES5506 (OTTO), ES5510 (ESP), Motorola 68000 и
VST® (зарегистрированный товарный знак Steinberg Media Technologies GmbH) — собственность их
правообладателей и используются только для идентификации.

**Никакой аффилиации, никаких гарантий.** Независимый некоммерческий проект, не связан с Ensoniq или
её правопреемниками, Steinberg, MAME и Musashi и ими не одобренный. Предоставляется „как есть“ —
вы используете программу на своё усмотрение и под свою ответственность.

---

*Сгенерировано Arch (Hermes) qwen3.8-flash-next-nvfp4-nvfp4*
