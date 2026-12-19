// Does the on-screen keyboard's "all 16 channels" burst (MIDI Remap off) leave notes stuck?
// Usage: d110_web_stuck_probe <romdir>. Plays note on/off bursts and measures what still sounds
// well after the note-offs. Same ROM dir layout as render_test.cpp.
#include "d110_web_engine.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <vector>

static std::vector<uint8_t> readAll(const std::string &p) {
	std::ifstream f(p, std::ios::binary);
	return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool boot(d110web::Engine &e, const std::string &dir) {
	d110web::Engine::Roms r;
	r.firmware = readAll(dir + "/d-110.v1.10.ic19.bin");
	r.presets = readAll(dir + "/r15179873-lh5310-97.ic12.bin");
	r.cgrom = readAll(dir + "/msm6222b-01.bin");
	r.control = readAll(dir + "/ctrl_d110_v1.10.bin");
	r.pcm = readAll(dir + "/pcm_d110.bin");
	return e.start(std::move(r), 48000.0);
}

int main(int argc, char **argv) {
	if (argc < 2) return 2;
	constexpr int kBlock = 128;
	auto trial = [&](const char *name, int channels, int note, double holdSec, int repeats, bool sendOff = true) {
		d110web::Engine e;
		if (!boot(e, argv[1])) { std::puts("start failed"); return; }
		std::vector<float> L(kBlock), R(kBlock);
		auto run = [&](double s, double *rmsOut = nullptr) {
			double acc = 0; long n = 0;
			for (int i = 0, k = int(s * 48000 / kBlock); i < k; ++i) {
				e.render(L.data(), R.data(), kBlock);
				for (int j = 0; j < kBlock; ++j) { acc += double(L[j]) * L[j] + double(R[j]) * R[j]; n += 2; }
			}
			if (rmsOut) *rmsOut = std::sqrt(acc / double(n ? n : 1));
		};
		run(4.0);
		for (int rep = 0; rep < repeats; ++rep) {
			for (int ch = 0; ch < channels; ++ch) { const uint8_t m[3] = { uint8_t(0x90 | ch), uint8_t(note), 100 }; e.midi(m, 3); }
			run(holdSec);
			for (int ch = 0; sendOff && ch < channels; ++ch) { const uint8_t m[3] = { uint8_t(0x80 | ch), uint8_t(note), 0 }; e.midi(m, 3); }
			run(0.1);
		}
		run(12.0);              // let any release tail die
		double rms = 0; run(1.0, &rms);
		std::printf("%-34s tail rms %.5f %s\n", name, rms, rms > 0.0005 ? "STUCK" : "silent");
	};
	trial("1 channel (ch2), 0.3 s hold", 0, 60, 0.3, 1); // sanity: nothing sent -> silent
	{ // single channel baseline, ch2 only
		d110web::Engine e; boot(e, argv[1]);
	}
	trial("CONTROL: 16 channels, no note-off", 16, 60, 0.3, 1, false); // must be STUCK, or the probe proves nothing
	trial("16 channels, 0.3 s hold", 16, 60, 0.3, 1);
	trial("16 channels, 0.02 s (quick click)", 16, 60, 0.02, 1);
	trial("16 channels, 5 quick clicks", 16, 60, 0.02, 5);
	trial("16 channels, 0 s hold", 16, 60, 0.0, 1);
	return 0;
}
