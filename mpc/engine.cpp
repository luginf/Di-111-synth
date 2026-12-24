// Di-111 as an Akai MPC plugin: the mpc_engine() of open-mpc's wrapper (wrapper/engine.h) on top of
// d110web::Engine (web/d110_web_engine.*), the same JUCE-free core the browser build uses.
//
// Contract: 44100 Hz, interleaved int16 stereo, 128-frame blocks, string parameters. The ROMs are never
// shipped: the user puts them in <plugin folder>/d111-roms (see README.md here): the chip dumps, recognised by
// SHA-1 whatever their names, or the assembled control and PCM images.
//
// Front panel: the LCD is published as two text params (lcd1, lcd2), the 16 buttons are momentary params (b_*),
// held for 120 ms of emulated time each, one after the other. "inst" (1..128) sends a Program Change on `chan`.
//
// Threads (docs/EMULATOR_PORTS.md in open-mpc/mpc-vst-plugins): the firmware core and munt run on a thread of
// their own, into a ring kept ~768 frames (17 ms) ahead; render() only copies from it and counts dropouts. MIDI
// reaches that thread through a single-producer FIFO (the wrapper never calls two engine functions at once for
// one instance). The thread pins itself to the fast cores of a big.LITTLE CPU (wrapper/fast_cores.h) and boots
// the firmware itself, with render() silent until it is ready. D111_NOTHREAD=1 runs everything inline in
// render(), for deterministic offline tests.
#define _FILE_OFFSET_BITS 64 // readdir() on 32-bit ARM: without it, 64-bit inodes make it fail
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <dirent.h>
#include <unistd.h>

extern "C" {
#include "engine.h"
}
#include "fast_cores.h"
#include "d110_web_engine.h"
#include "sha1/sha1.h"

namespace {

constexpr int kChunk = 128;          // frames the emulator thread produces at a time (MPC's own block)
constexpr uint32_t kRingFrames = 4096; // power of two
constexpr uint32_t kTargetFrames = 768; // how far ahead the thread keeps the ring
constexpr uint32_t kMidiSlots = 256;   // power of two
constexpr int kMidiMax = 510;
constexpr uint32_t kPressSlots = 64;   // power of two
constexpr int kHoldFrames = 44100 * 120 / 1000, kGapFrames = 44100 * 60 / 1000;

// Parameter keys of the panel buttons, and their D110CoreNative indexes (port * 8 + bit).
const struct { const char *key; int index; } kButtons[] = {
	{"b_exit", 7}, {"b_patch", 6}, {"b_timbre", 5}, {"b_part_up", 4},
	{"b_group_up", 3}, {"b_bank_up", 2}, {"b_num_up", 1}, {"b_write", 0},
	{"b_edit", 15}, {"b_part", 14}, {"b_system", 13}, {"b_part_down", 12},
	{"b_group_down", 11}, {"b_bank_down", 10}, {"b_num_down", 9}, {"b_enter", 8},
};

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

	std::atomic<int> inst{1};        // 1..128: the last instrument chosen
	std::atomic<uint32_t> instSeq{1};   // bumped when inst or chan asks for a Program Change (1: the initial one)
	uint32_t instDone = 0;           // emulator thread

	uint8_t press[kPressSlots];      // button indexes, set_param() -> emulator thread
	std::atomic<uint32_t> pw{0}, pr{0};
	int button = -1, holdLeft = 0, gapLeft = 0;   // emulator thread

	std::mutex text;                 // guards lcd[] and names[]
	char lcd[2][17] = {};
	char names[128][24] = {};        // "I-A11 AcouPiano1", read once the firmware has started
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

std::string hexSha1(const std::vector<uint8_t> &d) {
	unsigned char h[20];
	char hex[41];
	sha1::calc(d.data(), int(d.size()), h);
	sha1::toHexString(h, hex);
	return hex;
}

// Reads every file of the ROM folder that has a ROM's size, then assembles the control and PCM images as
// web/www/roms.js does: control = IC19 + IC12, PCM = IC8 + IC7. Returns "" or what is missing.
std::string loadRoms(const std::string &dir, d110web::Engine::Roms &roms) {
	std::vector<uint8_t> fw, presets, ic7, ic8, control, pcm;
	DIR *d = opendir(dir.c_str());
	if (!d) return "Missing folder: d111-roms";
	while (const dirent *e = readdir(d)) {
		const std::string path = dir + "/" + e->d_name;
		FILE *f = std::fopen(path.c_str(), "rb");
		if (!f) continue;
		std::fseek(f, 0, SEEK_END);
		const long n = std::ftell(f);
		std::fclose(f);
		if (n != 4096 && n != 32768 && n != 131072 && n != 163840 && n != 524288 && n != 1048576) continue;
		std::vector<uint8_t> data;
		if (!readFile(path, data)) continue;
		if (n == 4096) roms.cgrom = std::move(data);
		else if (n == 163840) control = std::move(data);
		else if (n == 1048576) pcm = std::move(data);
		else {
			const std::string h = hexSha1(data);
			if (h == "28635510f30d6c1fb88e00da03e5b4e045c380cb") fw = std::move(data);
			else if (h == "05587a0542b01625dcde37de5bb339880e47eb93") presets = std::move(data);
			else if (h == "6760d14900161b8715c2bfd4ebe997877087c90c") ic7 = std::move(data);
			else if (h == "9c59f50518a070461b2ec6cb4e43ee7cc1e905b6") ic8 = std::move(data);
			else if (h == "17bd2887711c5c5458aba6d3be5972b2096eb450") roms.boss = std::move(data);
		}
	}
	closedir(d);
	if (control.empty() && !fw.empty() && !presets.empty()) {
		control = fw;
		control.insert(control.end(), presets.begin(), presets.end());
	}
	if (pcm.empty() && !ic7.empty() && !ic8.empty()) {
		pcm = ic8;
		pcm.insert(pcm.end(), ic7.begin(), ic7.end());
	}
	if (control.empty()) return fw.empty() ? "Missing ROM: firmware IC19" : "Missing ROM: presets IC12";
	if (pcm.empty()) return ic7.empty() ? "Missing ROM: wave IC7" : "Missing ROM: wave IC8";
	if (roms.cgrom.empty()) return "Missing ROM: msm6222b-01.bin";
	roms.firmware.assign(control.begin(), control.begin() + 32768);
	roms.presets.assign(control.begin() + 32768, control.end());
	roms.control = std::move(control);
	roms.pcm = std::move(pcm);
	return "";
}

// The 128 timbres' names, from the timbre memory the firmware set up and the tones it points to.
void readNames(Inst *in) {
	std::vector<uint8_t> ram(D110CoreNative::kRamSize);
	if (!in->eng.core().getRam(ram.data())) return;
	std::lock_guard<std::mutex> lock(in->text);
	for (int n = 0; n < 128; ++n) {
		const uint8_t *t = ram.data() + D110CoreNative::kRamTimbres + n * D110CoreNative::kTimbreRecord;
		char tone[16] = {};
		if (t[0] == 2) std::memcpy(tone, ram.data() + D110CoreNative::kRamTones + (t[1] & 63) * D110CoreNative::kToneMemRecord, 10);
		else if (!in->eng.synth()->getSoundName(tone, t[0] & 3, t[1] & 63)) tone[0] = 0;
		std::snprintf(in->names[n], sizeof in->names[n], "%c-%d%d %s", n < 64 ? 'A' : 'B', (n % 64) / 8 + 1, n % 8 + 1, tone);
	}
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

// Everything that happens to the emulator before and after `frames` of audio. Emulator thread (or inline).
void step(Inst *in, float *l, float *r, int frames) {
	drainMidi(in);
	const uint32_t seq = in->instSeq.load(std::memory_order_acquire);
	if (seq != in->instDone) {
		in->instDone = seq;
		const uint8_t pc[2] = {uint8_t(0xC0 | (in->chan.load() - 1)), uint8_t(in->inst.load() - 1)};
		in->eng.midi(pc, 2);
	}
	if (in->button >= 0) {
		if ((in->holdLeft -= frames) <= 0) {
			in->eng.core().setButton(in->button, false);
			in->button = -1;
			in->gapLeft = kGapFrames;
		}
	} else if (in->gapLeft > 0) {
		in->gapLeft -= frames;
	} else {
		const uint32_t pr = in->pr.load(std::memory_order_relaxed);
		if (pr != in->pw.load(std::memory_order_acquire)) {
			in->button = in->press[pr & (kPressSlots - 1)];
			in->pr.store(pr + 1, std::memory_order_release);
			in->holdLeft = kHoldFrames;
			in->eng.core().setButton(in->button, true);
		}
	}
	in->eng.render(l, r, frames);
	char lcd[2][17];
	if (in->eng.core().getLcdText(lcd) && in->text.try_lock()) {
		// The play screen swaps a part's digit for a block while it sounds. Keep the digit: every change of text makes
		// MPC redraw the whole page (and closes its popups), which playing would do ten times a second.
		for (int i = 0; i < 9; ++i)
			if (lcd[0][i] == '#') lcd[0][i] = "12345678R"[i];
		std::memcpy(in->lcd, lcd, sizeof lcd);
		in->text.unlock();
	}
}

void emuThread(Inst *in) {
	fastcores::pin_this_thread(); // before anything starts its own workers: they inherit the mask
	if (!in->eng.start(std::move(in->roms), 44100.0)) {
		in->startError = in->eng.lastError();
		in->failed.store(true, std::memory_order_release);
		return;
	}
	readNames(in);
	in->ready.store(true, std::memory_order_release);
	uint32_t chunks = 0, logged = 0, minFill = kRingFrames;
	float l[kChunk], r[kChunk];
	while (!in->stop.load(std::memory_order_relaxed)) {
		const uint32_t w = in->rw.load(std::memory_order_relaxed);
		const uint32_t fill = w - in->rr.load(std::memory_order_acquire);
		if (in->primed.load(std::memory_order_relaxed) && fill < minFill) minFill = fill;
		if (fill >= kTargetFrames) {
			drainMidi(in);
			in->primed.store(true, std::memory_order_relaxed);
			usleep(1000);
			continue;
		}
		step(in, l, r, kChunk);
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
	in->romError = loadRoms(dir, in->roms);
	if (!in->romError.empty()) return in;
	const char *nt = std::getenv("D111_NOTHREAD");
	in->inlineMode = nt && *nt == '1';
	if (in->inlineMode) {
		if (in->eng.start(std::move(in->roms), 44100.0)) { readNames(in); in->ready.store(true); }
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
	// The wrapper always passes 3 bytes: cut to the message's own length, or the third byte of a Program Change
	// reads as running status and selects program 1 right after the wanted one.
	if (m[0] >= 0xC0 && m[0] < 0xE0 && len > 2) len = 2;
	else if (m[0] >= 0xF8) len = 1;
	if (m[0] >= 0x80 && m[0] < 0xF0) m[0] = uint8_t((m[0] & 0xF0) | (in->chan.load(std::memory_order_relaxed) - 1));
	if ((m[0] & 0xF0) == 0xC0 && len > 1) in->inst.store((m[1] & 127) + 1); // keep the selector in step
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
		const int c = std::atoi(val) + 1; // the wrapper sends an option's index, and reads back its label
		if (c >= 1 && c <= 16 && c != in->chan.load()) {
			in->chan.store(c);
			in->instSeq.fetch_add(1, std::memory_order_release); // the chosen instrument follows the channel
		}
	} else if (!std::strcmp(key, "inst")) {
		const int n = std::atoi(val);
		if (n >= 1 && n <= 128) {
			in->inst.store(n);
			in->instSeq.fetch_add(1, std::memory_order_release);
		}
	} else if (!std::strcmp(key, "state")) { // a saved project: what get_param("state") wrote
		int g, c, n;
		if (std::sscanf(val, "gain=%d chan=%d inst=%d", &g, &c, &n) != 3) return;
		if (g >= 0 && g <= 100) in->gain.store(g);
		if (c >= 1 && c <= 16) in->chan.store(c);
		if (n >= 1 && n <= 128) in->inst.store(n);
		in->instSeq.fetch_add(1, std::memory_order_release);
	} else if (key[0] == 'b' && std::atof(val) > 0.5 && in->ready.load()) {
		for (const auto &b : kButtons) {
			if (std::strcmp(key, b.key)) continue;
			const uint32_t w = in->pw.load(std::memory_order_relaxed);
			if (w - in->pr.load(std::memory_order_acquire) >= kPressSlots) return;
			in->press[w & (kPressSlots - 1)] = uint8_t(b.index);
			in->pw.store(w + 1, std::memory_order_release);
		}
	}
}

int eng_get_param(void *p, const char *key, char *buf, int n) {
	auto *in = static_cast<Inst *>(p);
	if (!std::strcmp(key, "gain")) return std::snprintf(buf, size_t(n), "%d", in->gain.load());
	if (!std::strcmp(key, "chan")) return std::snprintf(buf, size_t(n), "%d", in->chan.load());
	if (!std::strcmp(key, "state"))
		return std::snprintf(buf, size_t(n), "gain=%d chan=%d inst=%d", in->gain.load(), in->chan.load(), in->inst.load());
	if (!std::strcmp(key, "inst")) return std::snprintf(buf, size_t(n), "%d", in->inst.load());
	if (!std::strcmp(key, "lcd1") || !std::strcmp(key, "lcd2")) {
		std::lock_guard<std::mutex> lock(in->text);
		const char *t = in->lcd[key[3] - '1'];
		return std::snprintf(buf, size_t(n), "%s", *t ? t : " ");
	}
	// "inst_display": the name of the current one; "inst:<n>": the name of n (the MPC PRESET menu).
	const bool cur = !std::strcmp(key, "inst_display");
	if (cur || !std::strncmp(key, "inst:", 5)) {
		const int i = cur ? in->inst.load() : std::atoi(key + 5);
		std::lock_guard<std::mutex> lock(in->text);
		if (i < 1 || i > 128 || !in->names[i - 1][0]) return -1;
		return std::snprintf(buf, size_t(n), "%s", in->names[i - 1]);
	}
	for (const auto &b : kButtons)
		if (!std::strcmp(key, b.key)) return std::snprintf(buf, size_t(n), "0");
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
		step(in, in->l.data(), in->r.data(), frames);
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
