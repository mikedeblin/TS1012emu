// Claude (2026-11-16): VST3-инструмент Ensoniq TS-10 (процессор и контроллер в одном классе)
// ПОЧЕМУ SingleComponentEffect: проще всего, и так же сделан работающий плагин ASR-10, от которого мы оттолкнулись.
#pragma once
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include <atomic>   // Арч (27.11.2026): ui_zoom_/state_zoom_req_ — пишет GUI, читает поток хоста
#include <deque>    // Арч (04.12.2026): N1 — payloads SysEx-событий (об_keep)
#include "ts_engine.h"
#include "midi_assembler.h"   // Арч (04.12.2026): N1 — сборщик байтов UART машины в события

namespace Ts10Vst {

using namespace Steinberg;
using namespace Steinberg::Vst;

enum ParamIds : ParamID {
    kVolume = 0,                        // слайдер громкости на панели
    kBypass = 1,                        // Арч (25.11.2026): штатный VST3 bypass (флаг kIsBypass) — «пауэр» хоста
    kMidiBase = 1000,                   // скрытые параметры для MIDI CC/колёс хоста: kMidiBase + ch*131 + n
};
static const int kMidiPerChannel = 131; // CC 0..127, aftertouch, pitch bend, program change

class Plugin : public SingleComponentEffect, public IMidiMapping {
public:
    Plugin();
    ~Plugin() override;
    static FUnknown *createInstance(void *) { return (IAudioProcessor *)new Plugin; }

    tresult PLUGIN_API initialize(FUnknown *context) SMTG_OVERRIDE;
    tresult PLUGIN_API setupProcessing(ProcessSetup &setup) SMTG_OVERRIDE;
    tresult PLUGIN_API canProcessSampleSize(int32 size) SMTG_OVERRIDE;
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement *inputs, int32 numIns,
                                          SpeakerArrangement *outputs, int32 numOuts) SMTG_OVERRIDE;
    tresult PLUGIN_API process(ProcessData &data) SMTG_OVERRIDE;
    tresult PLUGIN_API setState(IBStream *state) SMTG_OVERRIDE;
    tresult PLUGIN_API getState(IBStream *state) SMTG_OVERRIDE;
    IPlugView *PLUGIN_API createView(FIDString name) SMTG_OVERRIDE;
    tresult PLUGIN_API getMidiControllerAssignment(int32 busIndex, int16 channel, CtrlNumber cc,
                                                   ParamID &id) SMTG_OVERRIDE;

    OBJ_METHODS(Plugin, SingleComponentEffect)
    tresult PLUGIN_API queryInterface(const TUID iid, void **obj) SMTG_OVERRIDE;
    REFCOUNT_METHODS(SingleComponentEffect)

    TsEngine &engine() { return eng; }
    void edit_volume(double v);         // из GUI: двигаем слайдер и сообщаем хосту
    double volume_value() const { return volume; }
    // Арч (27.11.2026): масштаб панели живёт в ПРОЕКТЕ (state v5) — просьба Mike «размер в проекте».
    //   0 = «не задан» (проект v4 и старее, или свежий экземпляр). Пишет GUI-поток (apply_zoom) и поток
    //   хоста (setState), читает getState — atomic: это размер окна, «разорванного» значения не боимся
    //   (всё равно clamp при открытии), но гонка по обычному double — UB, поэтому atomic.
    //   state_zoom_req — «хост загрузил пресет со зумом, примени на GUI-потоке»: 0 = запроса нет.
    //   Зум НЕ применяем прямо из setState: VSTGUI не тред-безопасна, frame трогаем только в tick (GUI).
    //   Пробовали/отклонили: брать хостовский getEditor() — в SDK 3.8 такого метода нет.
    double ui_zoom() const { return ui_zoom_.load(); }
    void set_ui_zoom(double z) { ui_zoom_.store(z); }
    double take_state_zoom() { return state_zoom_req_.exchange(0.0); }

private:
    void collect_midi(ProcessData &data);
    // Арч (04.12.2026): N1 — MIDI OUT хосту: сборщик байтов машины в события (см. midi_assembler.h).
    //   Состояние живёт в плагине, т.к. running status машины переходит через границу процесс-блоков.
    void emit_midi_out(IEventList *out, const std::vector<std::pair<int32_t, uint8_t>> &bytes);
    ts::MidiAssembler mas_;
    std::deque<std::vector<uint8_t>> ob_keep;   // payloads SysEx-событий живы до следующего process()
    TsEngine eng;
    std::vector<TsMidi> midi;
    double volume = 1.0;
    std::atomic<double> ui_zoom_{0.0};
    std::atomic<double> state_zoom_req_{0.0};
};

} // namespace Ts10Vst
