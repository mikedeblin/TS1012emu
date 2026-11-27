// Claude (2026-11-16): VST3-инструмент Ensoniq TS-10
// ЧТО делает: шина MIDI In -> эмулятор (ноты, CC, колёса, SysEx), стерео-выход,
//   состояние проекта = память TS с батарейкой (программы/пресеты/песни сохраняются в проекте).
// ПОЧЕМУ CC через скрытые параметры: VST3 не передаёт CC событиями — так делают все VST3-синты (и плагин ASR-10).
#include "ts_plugin.h"
#include "version.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "pluginterfaces/base/ustring.h"
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
// Claude (2026-11-18): путь к плагину теперь в TsEngine::module_path() — системные заголовки тут не нужны
#include "ts_editor.h"

namespace Ts10Vst {

static const FUID kPluginUID(0x3B7E91C4, 0x5A2F4D18, 0x9E06B7A2, 0x41C8D35F);

// Claude (2026-11-18): где искать ROM (по порядку): $TS10_ROMS; папка данных/roms (TS10emu рядом с TS10.vst3);
//   старое место/roms (~/.local/share/TS10emu или %APPDATA%\TS10emu — чтобы после обновления не переносить сразу);
//   внутри бандла TS10.vst3/Contents/Resources/roms. Путь к самому плагину — TsEngine::module_path().
static std::vector<std::string> rom_dirs() {
    namespace fs = std::filesystem;
    std::vector<std::string> d;
    if (const char *e = getenv("TS10_ROMS")) d.push_back(e);
    d.push_back((fs::u8path(TsEngine::data_dir()) / "roms").u8string());
    const std::string old = (fs::u8path(TsEngine::legacy_dir()) / "roms").u8string();
    if (old != d.back()) d.push_back(old);
    const std::string self = TsEngine::module_path();
    if (!self.empty()) d.push_back((fs::u8path(self).parent_path() / ".." / "Resources" / "roms").lexically_normal().u8string());
    return d;
}

Plugin::Plugin() { midi.reserve(256); }
Plugin::~Plugin() = default;

tresult PLUGIN_API Plugin::queryInterface(const TUID iid, void **obj) {
    QUERY_INTERFACE(iid, obj, IMidiMapping::iid, IMidiMapping)
    return SingleComponentEffect::queryInterface(iid, obj);
}

tresult PLUGIN_API Plugin::initialize(FUnknown *context) {
    tresult r = SingleComponentEffect::initialize(context);
    if (r != kResultOk) return r;
    addEventInput(STR16("MIDI In"), 16);
    addAudioOutput(STR16("Main"), SpeakerArr::kStereo, kMain, BusInfo::kDefaultActive);
    parameters.addParameter(STR16("Volume"), STR16("%"), 0, volume, ParameterInfo::kCanAutomate, kVolume);
    // Арч (25.11.2026): штатный bypass по VST3 (флаг kIsBypass). Хост, который его читает, вешает на него
    //   свою кнопку включения: при 1 движок глушит машину немедленно, при 0 — будит и шлёт CC123
    //   (note-off, потерянные в bypass, не должны оставить воющую ноту; см. TsEngine::set_bypass).
    //   Хосты, которые bypass параметром не сообщают (например Reaper «power» для инструментов),
    //   попадают под заморозку по тишине — тот же эффект, на пару секунд позже.
    parameters.addParameter(STR16("Bypass"), nullptr, 2, 0,
                            ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass, kBypass);
    for (int ch = 0; ch < 16; ch++)
        for (int n = 0; n < kMidiPerChannel; n++) {
            char name[48];
            if (n < 128) snprintf(name, sizeof name, "MIDI CC%d ch%d", n, ch + 1);
            else snprintf(name, sizeof name, "MIDI %s ch%d", n == 128 ? "Aftertouch" : n == 129 ? "Pitch Bend" : "Program", ch + 1);
            String128 t; Steinberg::UString(t, 128).fromAscii(name);
            parameters.addParameter(t, nullptr, 0, n == 129 ? 0.5 : 0, ParameterInfo::kIsHidden | ParameterInfo::kIsReadOnly,
                                    kMidiBase + ch * kMidiPerChannel + n);
        }
    eng.set_volume(volume);
    eng.boot(rom_dirs());
    return kResultOk;
}

tresult PLUGIN_API Plugin::setupProcessing(ProcessSetup &setup) {
    eng.set_sample_rate(setup.sampleRate);
    return SingleComponentEffect::setupProcessing(setup);
}

tresult PLUGIN_API Plugin::canProcessSampleSize(int32 size) {
    return size == kSample32 ? kResultTrue : kResultFalse;
}

tresult PLUGIN_API Plugin::setBusArrangements(SpeakerArrangement *inputs, int32 numIns,
                                              SpeakerArrangement *outputs, int32 numOuts) {
    if (numIns != 0) return kResultFalse;
    for (int32 i = 0; i < numOuts; i++) if (outputs[i] != SpeakerArr::kStereo) return kResultFalse;
    return SingleComponentEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
}

static inline uint8_t to7(double v) { int x = (int)std::lround(v * 127.0); return (uint8_t)(x < 0 ? 0 : x > 127 ? 127 : x); }

void Plugin::collect_midi(ProcessData &data) {
    midi.clear();
    if (IParameterChanges *pc = data.inputParameterChanges) {
        for (int32 i = 0; i < pc->getParameterCount(); i++) {
            IParamValueQueue *q = pc->getParameterData(i);
            if (!q) continue;
            ParamID id = q->getParameterId();
            int32 n = q->getPointCount(), off; ParamValue v;
            if (id == kVolume && n > 0 && q->getPoint(n - 1, off, v) == kResultOk) { volume = v; eng.set_volume(v); }
            else if (id == kBypass && n > 0 && q->getPoint(n - 1, off, v) == kResultOk) eng.set_bypass(v > 0.5);   // Арч (25.11.2026)
            else if (id >= kMidiBase && id < kMidiBase + 16 * kMidiPerChannel) {
                int idx = (int)(id - kMidiBase), ch = idx / kMidiPerChannel, c = idx % kMidiPerChannel;
                for (int32 p = 0; p < n; p++) {
                    if (q->getPoint(p, off, v) != kResultOk) continue;
                    TsMidi e{ off, {} };
                    if (c < 128) e.bytes = { (uint8_t)(0xB0 | ch), (uint8_t)c, to7(v) };
                    else if (c == kAfterTouch) e.bytes = { (uint8_t)(0xD0 | ch), to7(v) };
                    else if (c == kPitchBend) {
                        int b = (int)std::lround(v * 16383.0); b = b < 0 ? 0 : b > 16383 ? 16383 : b;
                        e.bytes = { (uint8_t)(0xE0 | ch), (uint8_t)(b & 127), (uint8_t)(b >> 7) };
                    } else e.bytes = { (uint8_t)(0xC0 | ch), to7(v) };
                    midi.push_back(e);
                }
            }
        }
    }
    if (IEventList *ev = data.inputEvents) {
        for (int32 i = 0; i < ev->getEventCount(); i++) {
            Event e;
            if (ev->getEvent(i, e) != kResultOk) continue;
            TsMidi m{ e.sampleOffset, {} };
            switch (e.type) {
            case Event::kNoteOnEvent: {
                uint8_t vel = to7(e.noteOn.velocity);
                m.bytes = { (uint8_t)((vel ? 0x90 : 0x80) | (e.noteOn.channel & 15)), (uint8_t)(e.noteOn.pitch & 127), (uint8_t)(vel ? vel : 64) };
                break;
            }
            case Event::kNoteOffEvent:
                m.bytes = { (uint8_t)(0x80 | (e.noteOff.channel & 15)), (uint8_t)(e.noteOff.pitch & 127), to7(e.noteOff.velocity) };
                break;
            case Event::kPolyPressureEvent:
                m.bytes = { (uint8_t)(0xA0 | (e.polyPressure.channel & 15)), (uint8_t)(e.polyPressure.pitch & 127), to7(e.polyPressure.pressure) };
                break;
            case Event::kDataEvent:   // SysEx — например, наши банки .syx из хоста
                if (e.data.type == DataEvent::kMidiSysEx && e.data.bytes) m.bytes.assign(e.data.bytes, e.data.bytes + e.data.size);
                break;
            default: break;
            }
            if (!m.bytes.empty()) midi.push_back(m);
        }
    }
    std::stable_sort(midi.begin(), midi.end(), [](const TsMidi &a, const TsMidi &b) { return a.offset < b.offset; });
}

tresult PLUGIN_API Plugin::process(ProcessData &data) {
    collect_midi(data);
    if (data.numOutputs < 1 || data.numSamples <= 0) return kResultOk;
    AudioBusBuffers &out = data.outputs[0];
    if (out.numChannels < 2) return kResultOk;
    // Арч (25.11.2026): false = блок был глушён (bypass/заморозка) — хосту честно про silenceFlags
    out.silenceFlags = eng.process(out.channelBuffers32[0], out.channelBuffers32[1], data.numSamples, midi) ? 0 : 3;
    return kResultOk;
}

// Claude: состояние = «TS10» + версия + громкость + память с батарейкой
// Claude (2026-11-17): версия 2 — плюс путь к вставленной дискете (пусто = нет). Старые проекты (1) читаются как раньше.
// Арч (25.11.2026): версия 3 — плюс выбранный тембр (канал/банк/программа). Машина его из батарейки не
//   возвращает (проверено трассировкой, см. ts_engine.h), так что без этого блока проект после открытия
//   играет дефолтом. Читаем и v1/v2: у них просто нет хвоста — выбор не восстанавливаем, как раньше.
tresult PLUGIN_API Plugin::getState(IBStream *state) {
    IBStreamer s(state, kLittleEndian);
    s.writeInt32(0x30315354);   // "TS10"
    s.writeInt32(5);            // Арч (27.11.2026): версия 5 — в конце добавлен зум панели (см. setState)
    s.writeDouble(volume);
    std::vector<uint8_t> nv = eng.nvram();
    s.writeInt32((int32)nv.size());
    if (!nv.empty()) s.writeRaw(nv.data(), (int32)nv.size());
    TsDisplay d; eng.snapshot(d);
    s.writeInt32((int32)d.disk.size());
    if (!d.disk.empty()) s.writeRaw(d.disk.data(), (int32)d.disk.size());
    TsEngine::Sel sl = eng.get_select();
    const bool have = sl.prog >= 0 && sl.ch >= 0;
    s.writeInt32(have ? 4 : 0);
    if (have) {
        s.writeInt8((int8)sl.ch); s.writeInt8((int8)sl.msb);
        s.writeInt8((int8)sl.lsb); s.writeInt8((int8)sl.prog);
    }
    // Арч (25.11.2026): bypass сохраняем — так требует штатный тест Steinberg
    //   (testsuite/state/bypasspersistence.cpp: после loadPreset параметр обязан быть в значении
    //   из пресета). Сохранённый выключенным — открыться выключенным: семантика как у хостов.
    s.writeDouble(eng.bypassed() ? 1.0 : 0.0);
    // Арч (27.11.2026): зум панели (v5). 0 = «пользователь не трогал» — при открытии возьмётся
    //   дефолт сессии. Значение пишет Editor::apply_zoom (перетаскивание угла/рамки).
    s.writeDouble(ui_zoom());
    return kResultOk;
}

tresult PLUGIN_API Plugin::setState(IBStream *state) {
    IBStreamer s(state, kLittleEndian);
    int32 magic = 0, ver = 0, n = 0;
    if (!s.readInt32(magic) || magic != 0x30315354 || !s.readInt32(ver)) return kResultFalse;
    double v = volume;
    if (s.readDouble(v)) { volume = v; eng.set_volume(v); setParamNormalized(kVolume, v); }
    if (s.readInt32(n) && n > 0 && n < (64 << 20)) {
        std::vector<uint8_t> nv(n);
        if (s.readRaw(nv.data(), n) == n) eng.restore_nvram(nv);
    }
    int32 dn = 0;
    if (ver >= 2 && s.readInt32(dn) && dn > 0 && dn < 4096) {
        std::string p(dn, '\0');
        if (s.readRaw(&p[0], dn) == dn && std::filesystem::exists(std::filesystem::u8path(p))) eng.insert_disk(p);
    }
    // Арч (25.11.2026): тембр проекта (v3). Порядок вызовов VST3 — setState до первого process(),
    //   и restore_nvram, и set_select у нас в очереди — применятся вместе, в одном apply_pending.
    if (ver >= 3) {
        int32 sn = 0;
        if (s.readInt32(sn) && sn == 4) {
            int8 c = 0, m = 0, l = 0, p = 0;
            if (s.readInt8(c) && s.readInt8(m) && s.readInt8(l) && s.readInt8(p)) eng.set_select(c, m, l, p);
        }
    }
    // Арч (25.11.2026): bypass из пресета (v4): и движок, и параметр хоста (контроллер в SingleComponentEffect —
    //   этот же объект, валидатор читает getParamNormalized). Старые проекты (v1..v3) открываются включёнными.
    if (ver >= 4) {
        double bp = 0;
        if (s.readDouble(bp)) {
            eng.set_bypass(bp > 0.5);
            setParamNormalized(kBypass, bp > 0.5 ? 1.0 : 0.0);
        }
    }
    // Арч (27.11.2026): зум панели из проекта (v5). Храним как есть (границы 0.25..4 — мусор отсекает
    //   clamp_zoom при применении); старые проекты (v1..v4) оставляют 0 = «нет данных».
    //   НЕ трогаем VSTGUI отсюда (поток хоста): кладём запрос, GUI-поток в Editor::tick применит
    //   к открытому окну; закрытое окно подхватит значение в open() через ui_zoom().
    if (ver >= 5) {
        double z = 0;
        if (s.readDouble(z) && z > 0.25 && z < 4.0) {
            ui_zoom_.store(z);
            state_zoom_req_.store(z);
        }
    }
    return kResultOk;
}

tresult PLUGIN_API Plugin::getMidiControllerAssignment(int32 busIndex, int16 channel, CtrlNumber cc, ParamID &id) {
    if (busIndex != 0 || channel < 0 || channel > 15 || cc < 0 || cc >= kMidiPerChannel) return kResultFalse;
    id = kMidiBase + channel * kMidiPerChannel + cc;
    return kResultTrue;
}

void Plugin::edit_volume(double v) {
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    volume = v; eng.set_volume(v);
    beginEdit(kVolume); setParamNormalized(kVolume, v); performEdit(kVolume, v); endEdit(kVolume);
}

IPlugView *PLUGIN_API Plugin::createView(FIDString name) {
    if (name && strcmp(name, ViewType::kEditor) == 0) return new Editor(this);
    return nullptr;
}

} // namespace Ts10Vst

BEGIN_FACTORY_DEF(stringCompanyName, stringCompanyWeb, stringCompanyEmail)
    DEF_CLASS2(INLINE_UID_FROM_FUID(Ts10Vst::kPluginUID),
               PClassInfo::kManyInstances,
               kVstAudioEffectClass,
               stringPluginName,
               0,
               Steinberg::Vst::PlugType::kInstrumentSynth,
               FULL_VERSION_STR,
               kVstVersionString,
               Ts10Vst::Plugin::createInstance)
END_FACTORY
