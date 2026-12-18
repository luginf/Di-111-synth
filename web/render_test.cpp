// Usage: d110_web_render <romdir> <out.f32> [sampleRate]
// romdir holds d-110.v1.10.ic19.bin, r15179873-lh5310-97.ic12.bin, msm6222b-01.bin,
// ctrl_d110_v1.10.bin and pcm_d110.bin. Same code natively and under node (-sNODERAWFS=1).
#include "d110_web_engine.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <vector>

static std::vector<uint8_t> readAll(const std::string &p) {
	std::ifstream f(p, std::ios::binary);
	return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv) {
	if (argc < 3) { std::fprintf(stderr, "usage: %s romdir out.f32 [rate]\n", argv[0]); return 2; }
	const std::string dir = argv[1];
	const double rate = argc > 3 ? std::atof(argv[3]) : 48000.0;
	d110web::Engine::Roms r;
	r.firmware = readAll(dir + "/d-110.v1.10.ic19.bin");
	r.presets = readAll(dir + "/r15179873-lh5310-97.ic12.bin");
	r.cgrom = readAll(dir + "/msm6222b-01.bin");
	r.control = readAll(dir + "/ctrl_d110_v1.10.bin");
	r.pcm = readAll(dir + "/pcm_d110.bin");
	d110web::Engine e;
	if (!e.start(std::move(r), rate)) { std::fprintf(stderr, "start failed: %s\n", e.lastError().c_str()); return 1; }

	constexpr int kBlock = 128;
	std::vector<float> L(kBlock), R(kBlock), out;
	auto run = [&](double seconds) {
		for (int i = 0, n = int(seconds * rate / kBlock); i < n; ++i) {
			e.render(L.data(), R.data(), kBlock);
			for (int k = 0; k < kBlock; ++k) { out.push_back(L[k]); out.push_back(R[k]); }
		}
	};
	auto send = [&](int a, int b, int c) { const uint8_t m[3] = { uint8_t(a), uint8_t(b), uint8_t(c) }; e.midi(m, 3); };

	run(4.0);                                   // boot
	send(0x91, 60, 100); run(1.0); send(0x81, 60, 0); run(0.5);              // part 1 (channel 2)
	send(0x92, 48, 90); send(0x92, 55, 90); send(0x92, 64, 90); run(1.5);    // chord, part 2
	send(0x82, 48, 0); send(0x82, 55, 0); send(0x82, 64, 0); run(0.5);
	for (int k : { 36, 42, 38, 46 }) { send(0x99, k, 110); run(0.4); }      // rhythm (channel 10)
	run(1.0);

	float peak = 0; uint64_t h = 1469598103934665603ull;
	for (float v : out) {
		peak = std::fmax(peak, std::fabs(v));
		const int16_t q = int16_t(std::lrint(std::fmax(-1.f, std::fmin(1.f, v)) * 32767.f));
		h = (h ^ uint16_t(q)) * 1099511628211ull;
	}
	std::ofstream("/dev/null");
	std::ofstream f(argv[2], std::ios::binary);
	f.write(reinterpret_cast<const char *>(out.data()), std::streamsize(out.size() * sizeof(float)));
	std::printf("frames %zu peak %.5f fnv %016llx\n", out.size() / 2, peak, (unsigned long long)h);
}
