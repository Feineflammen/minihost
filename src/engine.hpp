#pragma once
#include "support.hpp"
namespace mini {
struct Buses {
    std::vector<AudioBusBuffers> buses;
    std::vector<std::vector<float *>> pointers;
    std::vector<std::vector<float>> channels;
    bool build(IComponent *c, BusDirection dir, int frames) {
        int n = c->getBusCount(kAudio, dir);
        if (n < 0 || n > 128 || (!n && dir == kOutput))
            return false;
        buses.resize(n);
        pointers.resize(n);
        int total = 0;
        for (int i = 0; i < n; ++i) {
            BusInfo info{};
            if (c->getBusInfo(kAudio, dir, i, info) != kResultOk || info.channelCount < 0 ||
                info.channelCount > 128 || (total += info.channelCount) > 512)
                return false;
            c->activateBus(kAudio, dir, i, i == 0);
            buses[i].numChannels = info.channelCount;
            pointers[i].resize(info.channelCount);
        }
        channels.resize(total);
        int k = 0;
        for (int i = 0; i < n; ++i) {
            for (auto &p : pointers[i]) {
                channels[k].assign(frames, 0);
                p = channels[k++].data();
            }
            buses[i].channelBuffers32 = pointers[i].data();
        }
        return !n || buses[0].numChannels > 0;
    }
    void clear(int n, bool silent) {
        for (auto &b : buses)
            b.silenceFlags = silent ? ~uint64(0) : 0;
        for (auto &c : channels)
            std::fill_n(c.data(), n, 0.f);
    }
};
struct Engine {
    Host host;
    IComponent *comp = nullptr;
    IAudioProcessor *proc = nullptr;
    IEditController *ctrl = nullptr;
    Vst::IConnectionPoint *a = nullptr, *b = nullptr;
    bool separate = false, initialized = false, ctrlReady = false, active = false;
    PClassInfo info{};
    Buses in, out;
    Events events, returned;
    Params params, output;
    ProcessContext context{};
    int block = 0;
    bool pressed[16][128]{};
    ParamID map[16][130]{};
    std::atomic<float> peak{0}, gain{0.5f};
    std::atomic<bool> fault{false};
    ~Engine() { close(); }

    const wchar_t *open(IPluginFactory *factory) {
        IPluginFactory3 *f3 = nullptr;
        query(factory, IPluginFactory3_iid, f3);
        if (f3) {
            f3->setHostContext(static_cast<IHostApplication *>(&host));
            drop(f3);
        }
        IPluginFactory2 *f2 = nullptr;
        query(factory, IPluginFactory2_iid, f2);
        int selected = -1;
        for (int i = 0; i < factory->countClasses(); i++) {
            PClassInfo p{};
            if (factory->getClassInfo(i, &p) != kResultOk || strcmp(p.category, kVstAudioEffectClass))
                continue;
            if (selected < 0)
                selected = i;
            PClassInfo2 extra{};
            if (f2 && f2->getClassInfo2(i, &extra) == kResultOk &&
                strstr(extra.subCategories, "Instrument")) {
                selected = i;
                break;
            }
        }
        drop(f2);
        void *obj = nullptr;
        if (selected < 0 || factory->getClassInfo(selected, &info) != kResultOk ||
            factory->createInstance(info.cid, IComponent_iid, &obj) != kResultOk || !obj)
            return L"Keine VST3-Audioklasse gefunden.";
        comp = static_cast<IComponent *>(obj);
        auto app = static_cast<IHostApplication *>(&host);
        if (comp->initialize(app) != kResultOk)
            return L"Initialisierung fehlgeschlagen.";
        initialized = true;
        query(comp, IAudioProcessor_iid, proc);
        if (!proc || proc->canProcessSampleSize(kSample32) != kResultOk)
            return L"Das Plugin unterstützt keine 32-Bit-Float-Verarbeitung.";
        if (comp->getBusCount(kEvent, kInput) < 1)
            return L"Kein MIDI-Eingang. Bitte ein Instrument wählen.";
        query(comp, IEditController_iid, ctrl);
        if (!ctrl) {
            TUID id{};
            obj = nullptr;
            if (comp->getControllerClassId(id) == kResultOk &&
                factory->createInstance(id, IEditController_iid, &obj) == kResultOk && obj) {
                separate = true;
                ctrl = static_cast<IEditController *>(obj);
                if (ctrl->initialize(app) != kResultOk)
                    return L"Plugin-Controller konnte nicht starten.";
                ctrlReady = true;
            }
        }
        if (ctrl)
            ctrl->setComponentHandler(&host);
        if (separate) {
            query(comp, IConnectionPoint_iid, a);
            query(ctrl, IConnectionPoint_iid, b);
            if (a && b) {
                a->connect(b);
                b->connect(a);
            }
        }
        return nullptr;
    }
    // Called after initialization, before activation. Never feed one class another class's data.
    bool restore(FILE *file) {
        Stream s, t;
        bool restored = false;
        if (file) {
            unsigned char header[20]{};
            uint32 sizes[2]{};
            if (fread(header, 1, 20, file) == 20 && !memcmp(header, "MHS1", 4) &&
                same((char *)header + 4, info.cid) && fread(sizes, 1, 8, file) == 8 && sizes[0] &&
                sizes[0] <= Stream::limit && sizes[1] <= Stream::limit) {
                s.b.resize(sizes[0]);
                t.b.resize(sizes[1]);
                if (fread(s.b.data(), 1, sizes[0], file) == sizes[0] &&
                    (!sizes[1] || fread(t.b.data(), 1, sizes[1], file) == sizes[1]))
                    restored = comp->setState(&s) == kResultOk;
            }
        }
        if (ctrl) {
            if (!restored) {
                s.b.clear();
                s.pos = 0;
                comp->getState(&s);
            }
            s.pos = 0;
            if (!s.b.empty())
                ctrl->setComponentState(&s);
            if (restored && !t.b.empty())
                ctrl->setState(&t);
        }
        return restored;
    }
    bool save(FILE *file) {
        Stream s, t;
        if (!file || !comp || comp->getState(&s) != kResultOk || s.failed || s.b.empty())
            return false;
        if (ctrl && (ctrl->getState(&t) != kResultOk || t.failed))
            t.b.clear();
        uint32 sizes[] = {(uint32)s.b.size(), (uint32)t.b.size()};
        return fwrite("MHS1", 1, 4, file) == 4 && fwrite(info.cid, 1, 16, file) == 16 &&
               fwrite(sizes, 1, 8, file) == 8 && fwrite(s.b.data(), 1, sizes[0], file) == sizes[0] &&
               (!sizes[1] || fwrite(t.b.data(), 1, sizes[1], file) == sizes[1]);
    }
    void stop() {
        if (active) {
            proc->setProcessing(false);
            comp->setActive(false);
            active = false;
        }
        host.midi.clear();
        host.keys.clear();
        host.feedback.clear();
        memset(pressed, 0, sizeof pressed);
        peak = 0;
    }
    void close() {
        stop();
        if (ctrl && (!separate || ctrlReady))
            ctrl->setComponentHandler(nullptr);
        if (a && b) {
            a->disconnect(b);
            b->disconnect(a);
        }
        drop(a);
        drop(b);
        if (ctrlReady)
            ctrl->terminate();
        drop(ctrl);
        drop(proc);
        if (initialized)
            comp->terminate();
        drop(comp);
        initialized = separate = ctrlReady = false;
        host.restart = 0;
        host.edits.clear();
        host.panic = false;
    }
    void mapping() {
        memset(map, 0xff, sizeof map);
        IMidiMapping *m = nullptr;
        query(ctrl, IMidiMapping_iid, m);
        if (m) {
            for (int ch = 0; ch < 16; ++ch)
                for (int cc = 0; cc < 130; ++cc) {
                    ParamID p;
                    if (m->getMidiControllerAssignment(0, ch, cc, p) == kResultOk)
                        map[ch][cc] = p;
                }
            drop(m);
        }
    }
    bool start(double rate, int frames) {
        stop();
        if (!proc || !std::isfinite(rate) || rate < 8000 || rate > 768000 || frames < 1 || frames > 16384)
            return false;
        block = frames;
        mapping();
        int ni = comp->getBusCount(kAudio, kInput), no = comp->getBusCount(kAudio, kOutput);
        if (ni < 0 || ni > 128 || no < 1 || no > 128)
            return false;
        std::vector<SpeakerArrangement> ins(ni), outs(no);
        for (int i = 0; i < ni; ++i)
            proc->getBusArrangement(kInput, i, ins[i]);
        for (int i = 0; i < no; ++i)
            proc->getBusArrangement(kOutput, i, outs[i]);
        outs[0] = SpeakerArr::kStereo;
        proc->setBusArrangements(ins.data(), ni, outs.data(), no);
        if (!in.build(comp, kInput, frames) || !out.build(comp, kOutput, frames))
            return false;
        comp->activateBus(kEvent, kInput, 0, true);
        ProcessSetup setup{kRealtime, kSample32, frames, rate};
        context = {};
        context.sampleRate = rate;
        context.tempo = 120;
        context.timeSigNumerator = 4;
        context.timeSigDenominator = 4;
        context.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid |
                        ProcessContext::kProjectTimeMusicValid | ProcessContext::kContTimeValid |
                        ProcessContext::kPlaying;
        if (proc->setupProcessing(setup) != kResultOk || comp->setActive(true) != kResultOk)
            return false;
        proc->setProcessing(true);
        active = true;
        fault = false;
        return true;
    }
    void control(int ch, int cc, double value) {
        auto id = map[ch][cc];
        if (id == 0xffffffffu)
            return;
        params.set(id, value);
        host.feedback.push({id, value});
    }
    void release(int ch) {
        control(ch, 64, 0);
        for (int k = 0; k < 128; k++)
            if (pressed[ch][k])
                dispatch(0x80 | ch | (k << 8));
    }
    void dispatch(unsigned raw) {
        int16 ch = raw & 15, k = (raw >> 8) & 127, v = (raw >> 16) & 127;
        int code = raw & 240;
        Event e{};
        e.flags = Event::kIsLive;
        if (code == 0x90 && v == 0)
            code = 0x80;
        switch (code) {
        case 0x90:
            if (pressed[ch][k])
                dispatch(0x80 | ch | (k << 8));
            e.type = Event::kNoteOnEvent;
            e.noteOn = {ch, k, 0, v / 127.f, 0, -1};
            pressed[ch][k] = true;
            break;
        case 0x80:
            e.type = Event::kNoteOffEvent;
            e.noteOff = {ch, k, v / 127.f, -1, 0};
            pressed[ch][k] = false;
            break;
        case 0xa0:
            e.type = Event::kPolyPressureEvent;
            e.polyPressure = {ch, k, v / 127.f, -1};
            break;
        case 0xb0:
            if (k == 120 || k == 123)
                release(ch);
            control(ch, k, v / 127.);
            return;
        case 0xd0:
            control(ch, kAfterTouch, k / 127.);
            return;
        case 0xe0:
            control(ch, kPitchBend, std::min(1., (k + 128 * v) / 16384.));
            return;
        default:
            return;
        }
        if (events.addEvent(e) != kResultOk) {
            pressed[ch][k] = true;
            host.panic = true;
        }
    }
    // Audio thread only. No heap allocations or disk access in host processing.
    void render(int n) {
        events.count = returned.count = params.count = output.count = 0;
        in.clear(n, true);
        out.clear(n, false);
        Edit edit;
        unsigned raw;
        for (int i = 0; i < 768 && host.edits.pop(edit); ++i)
            params.set(edit.id, edit.val);
        if (host.panic.exchange(false)) {
            host.midi.clear();
            host.keys.clear();
            for (int ch = 0; ch < 16; ++ch)
                release(ch);
        } else {
            for (int i = 0; i < 512 && host.midi.pop(raw); ++i)
                dispatch(raw);
            for (int i = 0; i < 64 && host.keys.pop(raw); ++i)
                dispatch(raw);
        }
        ProcessData d{};
        d.processMode = kRealtime;
        d.symbolicSampleSize = kSample32;
        d.numSamples = n;
        d.numInputs = (int)in.buses.size();
        d.inputs = in.buses.data();
        d.numOutputs = (int)out.buses.size();
        d.outputs = out.buses.data();
        d.inputParameterChanges = &params;
        d.outputParameterChanges = &output;
        d.inputEvents = &events;
        d.outputEvents = &returned;
        d.processContext = &context;
        context.projectTimeMusic = context.projectTimeSamples * 2. / context.sampleRate;
        if (proc->process(d) != kResultOk) {
            out.clear(n, true);
            fault = true;
        }
        context.projectTimeSamples += n;
        context.continousTimeSamples += n;
        for (int i = 0; i < output.count; ++i)
            if (output.q[i].n)
                host.feedback.push({output.q[i].id, output.q[i].val});
        float g = gain.load(), maxV = 0;
        for (int ch = 0; ch < std::min(2, out.buses[0].numChannels); ++ch) {
            auto p = channel(ch);
            for (int i = 0; i < n; ++i) {
                float v = p[i] * g;
                p[i] = std::isfinite(v) ? std::clamp(v, -1.f, 1.f) : 0.f;
                maxV = std::max(maxV, std::abs(p[i]));
            }
        }
        if (maxV > peak.load())
            peak = maxV;
    }
    float *channel(int ch) { return out.pointers[0][std::min(ch, out.buses[0].numChannels - 1)]; }
    void update() {
        Edit e;
        for (int i = 0; i < 4096 && host.feedback.pop(e); ++i)
            if (ctrl)
                ctrl->setParamNormalized(e.id, e.val);
    }
};
} // namespace mini
