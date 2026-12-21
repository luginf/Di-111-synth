// Does the firmware answer RQ1 (Roland one-way request) on its MIDI OUT, as a real D-110?
// Boots the native core, sends RQ1s, prints whatever popMidiOut() hands back.
// Usage: d110_rq1_probe <rom folder> <nvram folder (holds d110/rams; use a copy)>

#include "Source/native/D110CoreNative.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {
int rolandSum(const std::vector<uint8_t> &m, size_t from, size_t to) {
	int s = 0;
	for (size_t i = from; i < to; ++i) s += m[i];
	return (128 - (s & 127)) & 127;
}

void rq1(D110CoreNative &core, uint8_t a0, uint8_t a1, uint8_t a2, int size, const char *what) {
	std::vector<uint8_t> m = {0xF0, 0x41, 0x10, 0x16, 0x11, a0, a1, a2,
	                     uint8_t((size >> 14) & 127), uint8_t((size >> 7) & 127), uint8_t(size & 127)};
	m.push_back(uint8_t(rolandSum(m, 5, m.size())));
	m.push_back(0xF7);
	core.pushMidi(m.data(), int(m.size()));
	std::vector<uint8_t> got;
	uint8_t buf[1024];
	for (int t = 0; t < 400; ++t) {   // up to 4 s, 10 ms steps
		core.runForSeconds(0.01);
		int n;
		while ((n = core.popMidiOut(buf, int(sizeof(buf)))) > 0) got.insert(got.end(), buf, buf + n);
	}
	std::printf("RQ1 %-28s %02X %02X %02X size %d -> %d bytes out\n", what, a0, a1, a2, size, int(got.size()));
	int msgs = 0;
	for (size_t i = 0; i < got.size(); ++i) {
		if (got[i] == 0xF0) {
			size_t j = i;
			while (j < got.size() && got[j] != 0xF7) ++j;
			std::printf("  msg %d: %d bytes:", ++msgs, int(j - i + 1));
			for (size_t k = i; k <= j && k < got.size() && k < i + 24; ++k) std::printf(" %02X", got[k]);
			if (j - i + 1 > 24) std::printf(" ...");
			std::printf("\n");
			i = j;
		}
	}
	if (got.size() && !msgs) {
		std::printf("  raw:");
		for (size_t k = 0; k < got.size() && k < 32; ++k) std::printf(" %02X", got[k]);
		std::printf("\n");
	}
}
} // namespace

// "full" mode: one RQ1, every DT1 of the answer printed whole ("DT1 <hex>"), until 0.5 s without bytes
void rq1Full(D110CoreNative &core, uint8_t a0, uint8_t a1, uint8_t a2, int size) {
	std::vector<uint8_t> m = {0xF0, 0x41, 0x10, 0x16, 0x11, a0, a1, a2,
	                          uint8_t((size >> 14) & 127), uint8_t((size >> 7) & 127), uint8_t(size & 127)};
	m.push_back(uint8_t(rolandSum(m, 5, m.size())));
	m.push_back(0xF7);
	core.pushMidi(m.data(), int(m.size()));
	std::vector<uint8_t> got;
	uint8_t buf[1024];
	int quiet = 0;
	for (int t = 0; t < 3000 && (got.empty() || quiet < 50); ++t) {   // 10 ms steps, max 30 s
		core.runForSeconds(0.01);
		int n, any = 0;
		while ((n = core.popMidiOut(buf, int(sizeof(buf)))) > 0) { got.insert(got.end(), buf, buf + n); any = 1; }
		quiet = any ? 0 : quiet + 1;
	}
	for (size_t i = 0; i < got.size(); ++i) {
		if (got[i] != 0xF0) continue;
		std::printf("DT1");
		for (; i < got.size(); ++i) { std::printf(" %02X", got[i]); if (got[i] == 0xF7) break; }
		std::printf("\n");
	}
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc < 3) { std::printf("usage: d110_rq1_probe <roms> <nvram copy> [full]\n"); return 2; }
	D110CoreNative core;
	if (!core.start(argv[1], argv[2])) { std::printf("start failed\n"); return 1; }
	core.runForSeconds(4.0);   // boot
	uint8_t buf[1024];
	int boot = 0, n;
	while ((n = core.popMidiOut(buf, int(sizeof(buf)))) > 0) boot += n;
	std::printf("boot: %d bytes on MIDI OUT\n", boot);
	if (argc > 3 && std::string(argv[3]) == "full") {   // every Tone and Timbre memory entry, whole
		for (int t = 0; t < 64; ++t) rq1Full(core, 0x08, uint8_t(t * 2), 0x00, 246);
		rq1Full(core, 0x05, 0x00, 0x00, 64 * 8);
		return 0;
	}
	rq1(core, 0x08, 0x00, 0x00, 0x00F6, "Tone memory 1");
	rq1(core, 0x05, 0x00, 0x00, 0x0010, "Timbre memory 1-2");
	rq1(core, 0x10, 0x00, 0x00, 0x0017, "System area");
	rq1(core, 0x08, 0x00, 0x00, 0x2000, "Tone memory 1-32 (big)");
	return 0;
}
