// Di-111 as an Akai MPC plugin: the mpc_engine() of open-mpc's wrapper (wrapper/engine.h) on top of
// d110web::Engine (web/d110_web_engine.*), the same JUCE-free core the browser build uses.
//
// Contract: 44100 Hz, interleaved int16 stereo, 128-frame blocks, string parameters. The ROMs are never
// shipped: the user puts them in <plugin folder>/d111-roms (see README.md here).
//
// Threads (docs/EMULATOR_PORTS.md in open-mpc/mpc-vst-plugins): the firmware core and munt run on a thread of
// their own, into a ring kept ~768 frames (17 ms) ahead; render() only copies from it and counts dropouts. MIDI
// reaches that thread through a single-producer FIFO (the wrapper never calls two engine functions at once for
// one instance). The thread pins itself to the fast cores of a big.LITTLE CPU (wrapper/fast_cores.h) and boots
// the firmware itself, with render() silent until it is ready. D111_NOTHREAD=1 runs everything inline in
// render(), for deterministic offline tests.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

extern "C" {
#include "engine.h"
}
#include "fast_cores.h"
#include "d110_web_engine.h"

namespace {

constexpr int kChunk = 128;          // frames the emulator thread produces at a time (MPC's own block)
constexpr uint32_t kRingFrames = 4096; // power of two
constexpr uint32_t kTargetFrames = 768; // how far ahead the thread keeps the ring
constexpr uint32_t kMidiSlots = 256;   // power of two
constexpr int kMidiMax = 510;

struct MidiMsg {
	uint16_t len;
	uint8_t d[kMidiMax];
};

struct Inst {
	d110web::Engine eng;            // after create(): touched by the emulator thread only (or inline, D111_NOTHREAD)
	d110web::Engine::Roms roms;     // read in create(), handed to eng.start() by the emulator thread
	std::string romError;           // set in create(): a missing ROM file
	std::string startError;         // written by the emulator thread before `failed`
	bool inlineMode = false;
	std::thread th;
	std::atomic<bool> stop{false}, ready{false}, failed{false}, primed{false};
	std::atomic<int> gain{100};     // 0..100
	std::atomic<int> chan{2};       // 1..16: the MIDI channel every incoming channel message is moved to (Part 1 answers on 2)
	std::atomic<uint32_t> dropouts{0};

	MidiMsg fifo[kMidiSlots];
	std::atomic<uint32_t> mw{0}, mr{0};   // written by midi(), read by the emulator thread

	std::vector<float> ring;        // kRingFrames x (L, R)
	std::atomic<uint32_t> rw{0}, rr{0};   // frame counters: written by the emulator thread, read by render()
	std::vector<float> l, r;
};

bool readFile(const std::string &path, std::vector<uint8_t> &out) {
	FILE *f = std::fopen(path.c_str(), "rb");
	if (!f) return false;
	std::fseek(f, 0, SEEK_END);
	const long n = std::ftell(f);
	std::fseek(f, 0, SEEK_SET);
	if (n <= 0) { std::fclose(f); return false; }
	out.resize(size_t(n));
	const size_t got = std::fread(out.data(), 1, out.size(), f);
	std::fclose(f);
	return got == out.size();
}

void drainMidi(Inst *in) {
	uint32_t r = in->mr.load(std::memory_order_relaxed);
	const uint32_t w = in->mw.load(std::memory_order_acquire);
	while (r != w) {
		const MidiMsg &m = in->fifo[r & (kMidiSlots - 1)];
		in->eng.midi(m.d, m.len);
		++r;
	}
	in->mr.store(r, std::memory_order_release);
}

void emuThread(Inst *in) {
	fastcores::pin_this_thread(); // before anything starts its own workers: they inherit the mask
	if (!in->eng.start(std::move(in->roms), 44100.0)) {
		in->startError = in->eng.lastError();
		in->failed.store(true, std::memory_order_release);
		return;
	}
	in->ready.store(true, std::memory_order_release);
	uint32_t chunks = 0, logged = 0, minFill = kRingFrames;
	float l[kChunk], r[kChunk];
	while (!in->stop.load(std::memory_order_relaxed)) {
		drainMidi(in);
		const uint32_t w = in->rw.load(std::memory_order_relaxed);
		const uint32_t fill = w - in->rr.load(std::memory_order_acquire);
		if (in->primed.load(std::memory_order_relaxed) && fill < minFill) minFill = fill;
		if (fill >= kTargetFrames) {
			in->primed.store(true, std::memory_order_relaxed);
			usleep(1000);
			continue;
		}
		in->eng.render(l, r, kChunk);
		for (int i = 0; i < kChunk; ++i) {
			const size_t k = size_t((w + uint32_t(i)) & (kRingFrames - 1)) * 2;
			in->ring[k] = l[i];
			in->ring[k + 1] = r[i];
		}
		in->rw.store(w + kChunk, std::memory_order_release);
		// One line about every 5 s, only when dropouts rose (a healthy session writes nothing). D111_RINGLOG=1: always.
		if (++chunks % 1722 == 0) {
			const uint32_t d = in->dropouts.load(std::memory_order_relaxed);
			if (d != logged || std::getenv("D111_RINGLOG")) std::fprintf(stderr, "[di111] dropouts %u, ring min %u frames\n", d, minFill);
			logged = d;
			minFill = kRingFrames;
		}
	}
}

void *eng_create(const char *data_dir) {
	auto *in = new Inst();
	in->l.assign(kChunk, 0.f);
	in->r.assign(kChunk, 0.f);
	in->ring.assign(size_t(kRingFrames) * 2, 0.f);
	// D111_ROMS lets the offline tests point at a ROM folder without installing anything.
	const char *env = std::getenv("D111_ROMS");
	const std::string dir = env && *env ? env : (data_dir ? data_dir : "");
	const struct { const char *name; std::vector<uint8_t> *dst; } files[] = {
		{ "d-110.v1.10.ic19.bin", &in->roms.firmware },
		{ "r15179873-lh5310-97.ic12.bin", &in->roms.presets },
		{ "msm6222b-01.bin", &in->roms.cgrom },
		{ "ctrl_d110_v1.10.bin", &in->roms.control },
		{ "pcm_d110.bin", &in->roms.pcm },
	};
	for (const auto &f : files) {
		if (!readFile(dir + "/" + f.name, *f.dst)) {
			in->romError = std::string("Missing ROM: ") + f.name;
			return in;
		}
	}
	const char *nt = std::getenv("D111_NOTHREAD");
	in->inlineMode = nt && *nt == '1';
	if (in->inlineMode) {
		if (in->eng.start(std::move(in->roms), 44100.0)) in->ready.store(true);
		else { in->startError = in->eng.lastError(); in->failed.store(true); }
	} else {
		in->th = std::thread(emuThread, in);
	}
	return in;
}

void eng_destroy(void *p) {
	auto *in = static_cast<Inst *>(p);
	in->stop.store(true);
	if (in->th.joinable()) in->th.join();
	delete in;
}

void eng_midi(void *p, const uint8_t *msg, int len) {
	auto *in = static_cast<Inst *>(p);
	if (len <= 0 || len > kMidiMax || !in->romError.empty() || in->failed.load(std::memory_order_relaxed)) return;
	uint8_t m[kMidiMax];
	std::memcpy(m, msg, size_t(len));
	if (m[0] >= 0x80 && m[0] < 0xF0) m[0] = uint8_t((m[0] & 0xF0) | (in->chan.load(std::memory_order_relaxed) - 1));
	if (in->inlineMode) {
		if (in->ready.load()) in->eng.midi(m, len);
		return;
	}
	const uint32_t w = in->mw.load(std::memory_order_relaxed);
	if (w - in->mr.load(std::memory_order_acquire) >= kMidiSlots) return; // emulator thread far behind: drop
	MidiMsg &slot = in->fifo[w & (kMidiSlots - 1)];
	slot.len = uint16_t(len);
	std::memcpy(slot.d, m, size_t(len));
	in->mw.store(w + 1, std::memory_order_release);
}

void eng_set_param(void *p, const char *key, const char *val) {
	auto *in = static_cast<Inst *>(p);
	if (!std::strcmp(key, "gain")) {
		int g = std::atoi(val);
		in->gain.store(g < 0 ? 0 : (g > 100 ? 100 : g));
	} else if (!std::strcmp(key, "chan")) {
		const int c = std::atoi(val);
		if (c >= 1 && c <= 16) in->chan.store(c);
	}
}

int eng_get_param(void *p, const char *key, char *buf, int n) {
	auto *in = static_cast<Inst *>(p);
	if (!std::strcmp(key, "gain")) return std::snprintf(buf, size_t(n), "%d", in->gain.load());
	if (!std::strcmp(key, "chan")) return std::snprintf(buf, size_t(n), "%d", in->chan.load());
	if (!std::strcmp(key, "status")) {
		if (!in->romError.empty()) return std::snprintf(buf, size_t(n), "%s", in->romError.c_str());
		if (in->failed.load(std::memory_order_acquire)) return std::snprintf(buf, size_t(n), "%s", in->startError.c_str());
		if (!in->ready.load(std::memory_order_acquire)) return std::snprintf(buf, size_t(n), "Booting");
		const uint32_t d = in->dropouts.load();
		if (d) return std::snprintf(buf, size_t(n), "Ready, %u dropouts", d);
		return std::snprintf(buf, size_t(n), "Ready");
	}
	return -1;
}

void eng_render(void *p, int16_t *out, int frames) {
	auto *in = static_cast<Inst *>(p);
	if (frames > kChunk) frames = kChunk;
	if (frames < 0) frames = 0;
	const float g = float(in->gain.load(std::memory_order_relaxed)) / 100.f * 32767.f;
	auto put = [&](int i, float a, float b) {
		a *= g; b *= g;
		a = a > 32767.f ? 32767.f : (a < -32768.f ? -32768.f : a);
		b = b > 32767.f ? 32767.f : (b < -32768.f ? -32768.f : b);
		out[i * 2] = int16_t(a);
		out[i * 2 + 1] = int16_t(b);
	};
	if (!in->ready.load(std::memory_order_acquire)) {
		std::memset(out, 0, size_t(frames) * 2 * sizeof(int16_t)); // booting, failed or no ROMs: silence, no dropout
		return;
	}
	if (in->inlineMode) {
		in->eng.render(in->l.data(), in->r.data(), frames);
		for (int i = 0; i < frames; ++i) put(i, in->l[size_t(i)], in->r[size_t(i)]);
		return;
	}
	const uint32_t r = in->rr.load(std::memory_order_relaxed);
	const uint32_t avail = in->rw.load(std::memory_order_acquire) - r;
	const int n = avail < uint32_t(frames) ? int(avail) : frames;
	for (int i = 0; i < n; ++i) {
		const size_t k = size_t((r + uint32_t(i)) & (kRingFrames - 1)) * 2;
		put(i, in->ring[k], in->ring[k + 1]);
	}
	if (n < frames) {
		for (int i = n; i < frames; ++i) put(i, 0.f, 0.f);
		if (in->primed.load(std::memory_order_relaxed)) in->dropouts.fetch_add(1, std::memory_order_relaxed);
	}
	in->rr.store(r + uint32_t(n), std::memory_order_release);
}

const mpc_engine_t kEngine = { eng_create, eng_destroy, eng_midi, eng_set_param, eng_get_param, eng_render, nullptr, nullptr };

} // namespace

extern "C" const mpc_engine_t *mpc_engine(void) { return &kEngine; }
