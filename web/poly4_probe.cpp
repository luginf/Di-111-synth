// Poly 4 rhythm slot leak: hit hi-hats rapidly on channel 10 and watch the LA32 slot table.
// Usage: d110_web_poly4_probe <romdir> [assignByteForRhythm 0..3] [hits] [gapMs]
// Part assign byte lives in the patch temp area; here we just use what the factory reset has and
// optionally overwrite it through a Roland DT1 write to the Patch Temp area of part R.
#include "d110_web_engine.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

static std::vector<uint8_t> readAll(const std::string &p) {
	std::ifstream f(p, std::ios::binary);
	return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv) {
	if (argc < 2) return 2;
	const int hits = argc > 3 ? std::atoi(argv[3]) : 40;
	const double gap = (argc > 4 ? std::atof(argv[4]) : 120.0) / 1000.0;
	d110web::Engine e;
	d110web::Engine::Roms r;
	const std::string dir = argv[1];
	r.firmware = readAll(dir + "/d-110.v1.10.ic19.bin");
	r.presets = readAll(dir + "/r15179873-lh5310-97.ic12.bin");
	r.cgrom = readAll(dir + "/msm6222b-01.bin");
	r.control = readAll(dir + "/ctrl_d110_v1.10.bin");
	r.pcm = readAll(dir + "/pcm_d110.bin");
	if (!e.start(std::move(r), 48000.0)) { std::puts("start failed"); return 1; }
	constexpr int kBlock = 128;
	std::vector<float> L(kBlock), R(kBlock);
	float peak = 0;
	auto run = [&](double s) { peak = 0; for (int i = 0, k = int(s * 48000 / kBlock); i < k; ++i) { e.render(L.data(), R.data(), kBlock); for (int j = 0; j < kBlock; ++j) peak = std::fmax(peak, std::fmax(std::fabs(L[j]), std::fabs(R[j]))); } };
	auto enginePartials = [&] {
		std::vector<uint8_t> st(128, 0); e.synth()->getPartialStates(st.data());
		int n = 0; for (int i = 0; i < 128; ++i) if (st[i]) ++n; return n; };
	auto slots = [&] {
		std::vector<uint8_t> ram(32768);
		e.core().getRam(ram.data());
		int busy20 = 0, busy40 = 0, idle80 = 0, zero = 0;
		for (int n = 0; n < 32; ++n) { const uint8_t v = ram[0x2DC0 + 2 * n]; if (v == 0x20) ++busy20; else if (v == 0x40) ++busy40; else if (v == 0x80) ++idle80; else if (v == 0) ++zero; }
		std::printf("   slots: 0x20=%d 0x40=%d 0x80=%d 0x00=%d  engine partials=%d\n", busy20, busy40, idle80, zero, enginePartials());
	};
	run(4.0);
	if (std::getenv("NW")) e.core().verboseNoteWatchForTest = true;
	{ std::vector<uint8_t> ram(32768); e.core().getRam(ram.data());
	  std::printf("assign mode byte per part (timbre temp +5): ");
	  for (int p = 0; p < 9; ++p) std::printf("%d ", ram[0x2000 + 16 * p + 5]); std::puts(""); }
	if (argc > 2 && std::atoi(argv[2]) >= 0) { // rhythm part assign mode (0 = Poly 1 ... 3 = Poly 4) by DT1 at 03 01 05
		std::vector<uint8_t> m = { 0xF0, 0x41, 0x10, 0x16, 0x12, 0x03, 0x01, 0x05, uint8_t(std::atoi(argv[2])) };
		int sum = 0; for (size_t i = 5; i < m.size(); ++i) sum += m[i];
		m.push_back(uint8_t((128 - sum % 128) % 128)); m.push_back(0xF7);
		e.midi(m.data(), int(m.size())); run(0.5);
		std::vector<uint8_t> ram(32768); e.core().getRam(ram.data());
		std::printf("rhythm assign mode now %d\n", ram[0x2000 + 16 * 8 + 5]);
	}
	slots();
	const int chan = std::getenv("CHAN") ? std::atoi(std::getenv("CHAN")) : 9;
	const int keys[] = { std::getenv("K0") ? std::atoi(std::getenv("K0")) : 42, std::getenv("K1") ? std::atoi(std::getenv("K1")) : 44, std::getenv("K2") ? std::atoi(std::getenv("K2")) : 46 };
	for (int i = 0; i < hits; ++i) {
		const int k = keys[i % 3];
		const uint8_t on[3] = { uint8_t(0x90 | chan), uint8_t(k), 100 }, off[3] = { uint8_t(0x80 | chan), uint8_t(k), 0 };
		e.midi(on, 3); run(gap * 0.5); const float p1 = peak; e.midi(off, 3); run(gap * 0.5);
		if (i % 5 == 4 || i < 3) { std::printf("hit %2d key %d peak %.4f", i + 1, k, std::fmax(p1, peak)); slots(); }
	}
	run(6.0);
	std::printf("after 6 s quiet:"); slots();
	{ std::vector<uint8_t> ram(32768); e.core().getRam(ram.data());
	  std::printf("busy slots (slot: edc0 ee01(ctx) eec0(stage) ef00 ee00):\n");
	  for (int n = 0; n < 32; ++n) { const uint8_t v = ram[0x2DC0 + 2 * n]; if (v == 0x80) continue;
	    std::printf("  %2d: %02x ctx=%02x stage=%02x ef00=%02x ee00=%02x\n", n, v, ram[0x2E01 + 2 * n], ram[0x2EC0 + 2 * n], ram[0x2F00 + 2 * n], ram[0x2E00 + 2 * n]); } }
	return 0;
}
