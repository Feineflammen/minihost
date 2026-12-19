// Linux offline integration test. Pass the actual .so inside a Linux VST3 bundle.
#include "engine.hpp"
#include "samples.hpp"
#include <dlfcn.h>
#include <cassert>
int main(int argc, char **argv) {
    using namespace mini;
    // Hardware-independent checks for both ends of the signal path.
    float samples[] = {-1, 0, 1};
    short pcm16[3];
    int pcm32[3];
    unsigned char pcm24[9];
    double fp[3];
    float fp32[3];
    sound::convert(pcm16, 16, samples, 3);
    assert(pcm16[0] == -32767 && pcm16[1] == 0 && pcm16[2] == 32767);
    sound::convert(pcm24, 17, samples, 3);
    assert(pcm24[0] == 1 && pcm24[2] == 128 && pcm24[8] == 127);
    sound::convert(pcm32, 18, samples, 3);
    assert(pcm32[0] == -2147483647 && pcm32[2] == 2147483647);
    sound::convert(fp, 20, samples, 3);
    assert(fp[0] == -1 && fp[2] == 1);
    sound::convert(fp32, 19, samples, 3);
    assert(!memcmp(fp32, samples, sizeof samples));
    for (int bits = 24; bits < 28; ++bits) {
        sound::convert(pcm32, bits, samples, 3);
        assert(pcm32[0] < 0 && pcm32[1] == 0 && pcm32[2] > 0);
    }
    Ring<int, 3> ring;
    int x = 0;
    assert(ring.push(1) && ring.push(2) && !ring.push(3));
    assert(ring.pop(x) && x == 1 && ring.push(3) && ring.pop(x) && x == 2 && ring.pop(x) && x == 3 &&
           !ring.pop(x));
    Stream st;
    int32 bytes;
    char buf[6] = "abc";
    assert(st.write(buf, 3, &bytes) == kResultOk && bytes == 3);
    assert(st.seek(-4, 2, nullptr) == kInvalidArgument && st.seek(-3, 2, nullptr) == kResultOk);
    assert(st.read(buf, 5, &bytes) == kResultOk && bytes == 3 && st.read(buf, 5, &bytes) != kResultOk);
    assert(argc == 2);
    void *mod = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        puts(dlerror());
        return 2;
    }
    auto entry = (bool (*)(void *))dlsym(mod, "ModuleEntry");
    auto exitModule = (bool (*)())dlsym(mod, "ModuleExit");
    if (entry)
        assert(entry(mod));
    auto factory = ((IPluginFactory * (*)()) dlsym(mod, "GetPluginFactory"))();
    auto instance = std::make_unique<Engine>();
    Engine &e = *instance;
    FILE *state = fopen("roundtrip.tmp", "wb+");
    assert(state);
    e.map[2][kPitchBend] = 901;
    e.map[2][kAfterTouch] = 902;
    e.map[2][1] = 903;
    e.dispatch(0x4000e2);
    e.dispatch(0x7fd2);
    e.dispatch(0x7f01b2);
    assert(e.params.count == 3 && e.params.q[0].val == 0.5 && e.params.q[1].val == 1 &&
           e.params.q[2].val == 1);
    e.host.feedback.clear();
    for (int pass = 0; pass < 2; pass++) {
        auto err = e.open(factory);
        if (err) {
            fwprintf(stderr, L"%ls\n", err);
            return 3;
        }
        if (!pass)
            e.restore(nullptr);
        else {
            rewind(state);
            assert(e.restore(state));
        }
        assert(e.start(pass ? 44100 : 48000, pass ? 256 : 128));
        auto render = [&](int count) {
            float peak = 0;
            while (count--) {
                e.render(e.block);
                e.update();
                assert(!e.fault);
                peak = std::max(peak, e.peak.exchange(0));
            }
            return peak;
        };
        float idle = render(30);
        e.host.midi.push(0x90 | (60 << 8) | (108 << 16));
        float peak = render(100);
        if (pass)
            e.host.panic = true;
        else
            e.host.midi.push(0x90 | (60 << 8));
        render(1200);
        float tail = render(40);
        printf("%s %d: idle %.7f note %.7f tail %.7f\n", e.info.name, pass, idle, peak, tail);
        assert(peak > 0.0001f && tail < peak * 0.02f && !e.pressed[0][60]);
        assert(e.host.midi.push(0x7f409f));
        render(1);
        assert(e.pressed[15][64]);
        e.host.midi.push(0x007bbf);
        render(1);
        assert(!e.pressed[15][64]);
        e.stop();
        if (!pass)
            assert(e.save(state));
        e.close();
    }
    fclose(state);
    remove("roundtrip.tmp");
    drop(factory);
    if (exitModule)
        exitModule();
    dlclose(mod);
}
