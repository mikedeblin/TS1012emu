// Claude (2026-11-16): взят из проекта ASR-10 (dudumil) без изменений логики — офлайн-проверка плагина
// Minimal offline VST3 host for testing the plug-in: loads the bundle, runs it for N
// seconds at 44.1 kHz in 256-frame blocks, optionally sends notes, writes the Main output to a WAV
// and prints the real-time factor.
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"   // Арч (04.12.2026): N1 — псевдо-CC при обратном декодировании
#include "pluginterfaces/base/funknownimpl.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

static void write_wav(const char *path, const std::vector<float> &lr, int rate) {
    FILE *f = fopen(path, "wb"); if (!f) return;
    uint32_t n = (uint32_t)lr.size(), bytes = n * 2;
    auto w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); }; auto w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); w32(36 + bytes); fwrite("WAVEfmt ", 1, 8, f); w32(16); w16(1); w16(2); w32(rate); w32(rate * 4); w16(4); w16(16);
    fwrite("data", 1, 4, f); w32(bytes);
    for (float x : lr) { int v = (int)std::lround(x * 32767.f); v = v > 32767 ? 32767 : v < -32768 ? -32768 : v; w16((uint16_t)(int16_t)v); }
    fclose(f);
}

int main(int argc, char **argv) {
    // Claude (2026-11-18): + [нота] (по умолчанию 60), держится 2 с — чтобы мерить строй (A4 = 69) и под Windows
    if (argc < 4) { printf("minihost plugin.vst3 out.wav seconds [note_at_s] [note]\n"); return 1; }
    const int16 pitch = argc > 5 ? (int16)atoi(argv[5]) : 60;
    std::string err;
    auto mod = VST3::Hosting::Module::create(argv[1], err);
    if (!mod) { printf("load: %s\n", err.c_str()); return 1; }
    auto factory = mod->getFactory();
    IPtr<IComponent> comp;
    for (auto &ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { comp = factory.createInstance<IComponent>(ci.ID()); break; }
    if (!comp) { printf("no component\n"); return 1; }
    static HostApplication host;
    comp->initialize(&host);
    FUnknownPtr<IAudioProcessor> proc(comp);
    const int block = 256, rate = 44100;
    ProcessSetup setup{ kRealtime, kSample32, block, (double)rate };
    proc->setupProcessing(setup);
    comp->activateBus(kAudio, kOutput, 0, true);
    comp->setActive(true);
    proc->setProcessing(true);
    HostProcessData data;
    data.prepare(*comp, block, kSample32);
    EventList events;
    data.inputEvents = &events;
    // Арч (04.12.2026): N1 — MINIHOST_MIDI=out.mid: хостовский сборник MIDI OUT плагина. События
    //   буса декодируются обратно в сырой поток MIDI — проверка пути машина->UART->очередь->события
    //   без DAW. Плагину важен только факт outputEvents != null; активация буса офлайн-хосту не нужна.
    EventList outev;
    data.outputEvents = &outev;
    const char *mipath = getenv("MINIHOST_MIDI");
    FILE *mf = mipath ? fopen(mipath, "wb") : nullptr;
    if (mipath && !mf) { printf("cannot open %s\n", mipath); return 1; }
    long mb = 0;
    double seconds = atof(argv[3]), note_at = argc > 4 ? atof(argv[4]) : -1;
    long blocks = (long)(seconds * rate / block);
    std::vector<float> out;
    auto t0 = std::chrono::steady_clock::now();
    for (long b = 0; b < blocks; b++) {
        events.clear();
        double t = (double)b * block / rate;
        if (note_at >= 0 && t >= note_at && t - note_at < (double)block / rate) {
            Event e{}; e.type = Event::kNoteOnEvent; e.noteOn.channel = 0; e.noteOn.pitch = pitch; e.noteOn.velocity = 0.8f; e.noteOn.noteId = -1;
            events.addEvent(e);
        }
        if (note_at >= 0 && t >= note_at + 2.0 && t - note_at - 2.0 < (double)block / rate) {
            Event e{}; e.type = Event::kNoteOffEvent; e.noteOff.channel = 0; e.noteOff.pitch = pitch; e.noteOff.velocity = 0.5f; e.noteOff.noteId = -1;
            events.addEvent(e);
        }
        data.numSamples = block;
        proc->process(data);
        // Арч (04.12.2026): N1 — обратное декодирование событий MIDI Out в байтовый поток (см. выше)
        if (mf) for (int i = 0; i < outev.getEventCount(); i++) {
            Event e; if (outev.getEvent(i, e) != kResultOk) continue;
            switch (e.type) {
            case Event::kNoteOnEvent:
                fputc(0x90 | (e.noteOn.channel & 15), mf);
                fputc(e.noteOn.pitch & 127, mf);
                fputc((int)(e.noteOn.velocity * 127.f + 0.5f), mf);
                mb += 3; break;
            case Event::kNoteOffEvent:
                fputc(0x80 | (e.noteOff.channel & 15), mf); fputc(e.noteOff.pitch & 127, mf);
                fputc((int)(e.noteOff.velocity * 127.f + 0.5f), mf); if (mf) mb += 3; break;
            case Event::kPolyPressureEvent:
                fputc(0xA0 | (e.polyPressure.channel & 15), mf); fputc(e.polyPressure.pitch & 127, mf);
                fputc((int)(e.polyPressure.pressure * 127.f + 0.5f), mf); if (mf) mb += 3; break;
            case Event::kLegacyMIDICCOutEvent: {
                int ch = e.midiCCOut.channel & 15;
                if (e.midiCCOut.controlNumber == kPitchBend) {
                    fputc(0xE0 | ch, mf); fputc(e.midiCCOut.value & 127, mf); fputc(e.midiCCOut.value2 & 127, mf); if (mf) mb += 3;
                } else if (e.midiCCOut.controlNumber == kAfterTouch) {
                    fputc(0xD0 | ch, mf); fputc(e.midiCCOut.value & 127, mf); if (mf) mb += 2;
                } else if (e.midiCCOut.controlNumber == kCtrlProgramChange) {
                    fputc(0xC0 | ch, mf); fputc(e.midiCCOut.value & 127, mf); if (mf) mb += 2;
                } else {
                    fputc(0xB0 | ch, mf); fputc(e.midiCCOut.controlNumber & 127, mf); fputc(e.midiCCOut.value & 127, mf); if (mf) mb += 3;
                } } break;
            case Event::kDataEvent:
                if (e.data.type == DataEvent::kMidiSysEx && e.data.bytes && mf) { fwrite(e.data.bytes, 1, e.data.size, mf); mb += e.data.size; }
                break;
            default: break;
            }
        }
        outev.clear();   // список живёт между блоками — не почистим, события копились бы лавиной
        float **ch = data.outputs[0].channelBuffers32;
        for (int i = 0; i < block; i++) { out.push_back(ch[0][i]); out.push_back(ch[1][i]); }
    }
    double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("%.1f s of audio in %.2f s -> %.1fx real time\n", seconds, el, seconds / el);
    double peak = 0; for (float x : out) peak = std::max(peak, (double)std::fabs(x));
    printf("peak %.4f\n", peak);
    write_wav(argv[2], out, rate);
    if (mf) { fclose(mf); printf("midi out: %ld bytes -> %s\n", mb, mipath); }   // Арч (04.12.2026): N1
    proc->setProcessing(false);
    comp->setActive(false);
    data.unprepare();
    comp->terminate();
    return 0;
}
