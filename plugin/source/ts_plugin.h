// Claude (2026-11-16): VST3-инструмент Ensoniq TS-10 (процессор и контроллер в одном классе)
// ПОЧЕМУ SingleComponentEffect: проще всего, и так же сделан работающий плагин ASR-10, от которого мы оттолкнулись.
#pragma once
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "ts_engine.h"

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

private:
    void collect_midi(ProcessData &data);
    TsEngine eng;
    std::vector<TsMidi> midi;
    double volume = 1.0;
};

} // namespace Ts10Vst
