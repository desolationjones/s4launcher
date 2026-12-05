// Peak levels of JACK output ports over a few seconds (read-only: listens, makes no sound).
//   jackpeak SECONDS PORT...
// Build: toolchain/dbuild sh -c 'g++ -O2 -o build/jackpeak tools/jackpeak.cpp -ljack'
#include <jack/jack.h>
#include <unistd.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
static std::vector<jack_port_t*> ins;
static std::vector<std::atomic<float>> peaks(64);
static std::atomic<long> cycles{0}, xruns{0};
static int onXrun(void*) { ++xruns; return 0; }
static FILE* rec = nullptr;  // JACKPEAK_REC=file: raw float32 of the first port
static int process(jack_nframes_t n, void*) {
    for (size_t i = 0; i < ins.size(); ++i) {
        auto* b = static_cast<float*>(jack_port_get_buffer(ins[i], n));
        float p = peaks[i].load();
        for (jack_nframes_t k = 0; k < n; ++k) p = std::fmax(p, std::fabs(b[k]));
        peaks[i] = p;
    }
    if (rec && !ins.empty()) fwrite(jack_port_get_buffer(ins[0], n), sizeof(float), n, rec);  // test tool: not RT-safe
    ++cycles;
    return 0;
}
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    jack_client_t* c = jack_client_open("jackpeak", JackNoStartServer, nullptr);
    if (!c) { puts("no jack"); return 1; }
    if (const char* r = getenv("JACKPEAK_REC")) rec = fopen(r, "wb");
    jack_set_process_callback(c, process, nullptr);
    jack_set_xrun_callback(c, onXrun, nullptr);
    for (int i = 2; i < argc; ++i) ins.push_back(jack_port_register(c, ("in" + std::to_string(i)).c_str(), JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0));
    jack_activate(c);
    for (int i = 2; i < argc; ++i) if (jack_connect(c, argv[i], jack_port_name(ins[size_t(i - 2)]))) printf("cannot connect %s\n", argv[i]);
    sleep(unsigned(atoi(argv[1])));
    for (int i = 2; i < argc; ++i) printf("%-22s peak %.4f (%.1f dBFS)\n", argv[i], peaks[size_t(i - 2)].load(), 20 * std::log10(peaks[size_t(i - 2)].load() + 1e-9));
    printf("cycles: %ld (expected ~%d), xruns: %ld, DSP load %.1f%%\n", cycles.load(), atoi(argv[1]) * 48000 / 256, xruns.load(), jack_cpu_load(c));
    jack_client_close(c);
}
