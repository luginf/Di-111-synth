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
// SysEx banks: the .syx/.mid files of <plugin folder>/d111-sysex, all read at load. "bank" 0 is the ROM ("inst"
// picks one of the 128 timbres); n is the n-th file, and "inst" picks one of the tones it holds, written into the
// Tone Temporary area of the Part on `chan`. b_syx_load sends the whole file to the D-110, as a dump.
//
// Favorites: MPC's PRESET menu lists "fav" (slots 1..32, 0: the current instrument is not one); b_fav_add and
// b_fav_del add or remove the current instrument. One list for all projects, in d111-roms/favorites.txt.
//
// Threads (docs/EMULATOR_PORTS.md in open-mpc/mpc-vst-plugins): the firmware core and munt run on a thread of
// their own, into a ring kept ahead ("buffer": 17 to 70 ms); render() only copies from it and counts dropouts. The
// thread runs SCHED_FIFO below MPC's audio threads; "status" shows its peak CPU load (of one core) and the
// dropouts, both counted since the last change of instrument or buffer. MIDI
// reaches that thread through a single-producer FIFO (the wrapper never calls two engine functions at once for
// one instance). The thread pins itself to the fast cores of a big.LITTLE CPU (wrapper/fast_cores.h) and boots
// the firmware itself, with render() silent until it is ready. D111_NOTHREAD=1 runs everything inline in
// render(), for deterministic offline tests.
#define _FILE_OFFSET_BITS 64 // readdir() on 32-bit ARM: without it, 64-bit inodes make it fail
#include <atomic>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <dirent.h>
#include <pthread.h>
#include <time.h>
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
// How far ahead the thread keeps the ring ("buffer" options, in params.json's order). A longer one rides out longer
// stalls and spikes and delays notes by as much; it cannot help a sound that needs more than one core all along.
constexpr uint32_t kBufferFrames[] = {768, 1536, 2304, 3072};
constexpr const char *kBufferLabels[] = {"17 ms", "35 ms", "52 ms", "70 ms"};
constexpr int kBuffers = 4;
constexpr int kLoadWindow = 44100 / 4; // frames the load is averaged over
constexpr int kRtPriority = 15;        // MPC's audio threads: SCHED_RR 20
constexpr uint32_t kMidiSlots = 256;   // power of two
constexpr int kMidiMax = 510;
constexpr uint32_t kPressSlots = 64;   // power of two
constexpr size_t kMaxBanks = 255, kMaxTones = 128, kMaxSyxFile = 1 << 20;
constexpr int kFavSlots = 32;           // PRESET menu entries (fixed: MPC reads the program count once)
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

struct Tone {
	std::string name;
	uint8_t data[D110CoreNative::kToneRecord]; // as in Tone Temporary: the 10-character name first
};

struct Bank {
	std::string file;                             // file name in d111-sysex
	std::vector<std::vector<uint8_t>> messages;   // every Roland SysEx message, in file order
	std::vector<Tone> tones;                      // the Tone Memory records among them
};

// A favorite: ROM timbre `index` (1..128) when `file` is empty, else tone `index` (1..) of that bank.
struct Fav {
	std::string file;
	int index = 0;
	std::string name; // the tone's name, for the menu and to find it again if the file changed
};

// The favorites, shared by every instance of the plugin. One line each in the file: "rom <1..128>", or
// "syx <tab> file <tab> tone number <tab> tone name".
struct Favorites {
	std::mutex m;
	std::string path;        // "": not loaded
	std::vector<Fav> list;   // in the order they were added
	std::mutex fileM;        // one writer at a time
} g_favs;

bool sameFav(const Fav &a, const Fav &b) { return a.file == b.file && a.index == b.index; }

void loadFavorites(const std::string &path) {
	std::lock_guard<std::mutex> lock(g_favs.m);
	if (g_favs.path == path) return; // already in memory, possibly ahead of a file still being written
	g_favs.path = path;
	g_favs.list.clear();
	FILE *f = std::fopen(path.c_str(), "r");
	if (!f) return;
	char line[600];
	while (std::fgets(line, sizeof line, f)) {
		std::string l = line;
		while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
		Fav v;
		if (std::sscanf(l.c_str(), "rom %d", &v.index) == 1) {
			if (v.index < 1 || v.index > 128) continue;
		} else if (l.compare(0, 4, "syx\t") == 0) {
			const size_t a = l.find('\t', 4), b = a == std::string::npos ? a : l.find('\t', a + 1);
			if (b == std::string::npos) continue;
			v.file = l.substr(4, a - 4);
			v.index = std::atoi(l.c_str() + a + 1);
			v.name = l.substr(b + 1);
			if (v.file.empty() || v.index < 1) continue;
		} else {
			continue;
		}
		bool have = false;
		for (const Fav &o : g_favs.list) have |= sameFav(o, v);
		if (!have && int(g_favs.list.size()) < kFavSlots) g_favs.list.push_back(v);
	}
	std::fclose(f);
}

void saveFavorites() {
	std::lock_guard<std::mutex> file(g_favs.fileM);
	std::string path, text = "# Di-111 favorites\n";
	{
		std::lock_guard<std::mutex> lock(g_favs.m);
		path = g_favs.path;
		for (const Fav &v : g_favs.list)
			text += v.file.empty() ? "rom " + std::to_string(v.index) + "\n"
			                       : "syx\t" + v.file + "\t" + std::to_string(v.index) + "\t" + v.name + "\n";
	}
	const std::string tmp = path + ".tmp";
	FILE *f = std::fopen(tmp.c_str(), "w");
	if (!f) { std::fprintf(stderr, "[di111] cannot write %s\n", tmp.c_str()); return; }
	const bool ok = std::fputs(text.c_str(), f) >= 0;
	if (std::fclose(f) != 0 || !ok || std::rename(tmp.c_str(), path.c_str()) != 0)
		std::fprintf(stderr, "[di111] cannot write %s\n", path.c_str());
}

// Slot (1..kFavSlots) of a sound, 0 if it is not a favorite.
int favoriteSlot(const Fav &v) {
	std::lock_guard<std::mutex> lock(g_favs.m);
	for (size_t i = 0; i < g_favs.list.size(); ++i)
		if (sameFav(g_favs.list[i], v)) return int(i) + 1;
	return 0;
}

// The favorite in a slot; index 0 if the slot is empty.
Fav favoriteAt(int slot) {
	std::lock_guard<std::mutex> lock(g_favs.m);
	return slot >= 1 && slot <= int(g_favs.list.size()) ? g_favs.list[size_t(slot) - 1] : Fav();
}

// Adds or removes a sound. Returns whether the list changed.
bool editFavorites(const Fav &v, bool add) {
	std::lock_guard<std::mutex> lock(g_favs.m);
	for (size_t i = 0; i < g_favs.list.size(); ++i) {
		if (!sameFav(g_favs.list[i], v)) continue;
		if (add) return false;
		g_favs.list.erase(g_favs.list.begin() + long(i));
		return true;
	}
	if (!add || int(g_favs.list.size()) >= kFavSlots) return false;
	g_favs.list.push_back(v);
	return true;
}

struct Inst {
	// Writes the favorites file: an SD card write must not hold up the host's call. Started on the first edit.
	std::thread saver;
	std::mutex saveM;
	std::condition_variable saveCv;
	bool saveDirty = false, saveQuit = false;   // guarded by saveM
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
	std::atomic<int> buffer{0};     // index into kBufferFrames
	std::atomic<bool> resetStats{false};
	std::atomic<int> peakLoad{0};   // percent of a core, in steps of 10: MPC redraws the page at every change of text

	MidiMsg fifo[kMidiSlots];
	std::atomic<uint32_t> mw{0}, mr{0};   // written by midi(), read by the emulator thread

	std::vector<float> ring;        // kRingFrames x (L, R)
	std::atomic<uint32_t> rw{0}, rr{0};   // frame counters: written by the emulator thread, read by render()
	std::vector<float> l, r;

	std::vector<Bank> banks;         // read in create(), never changed afterwards
	std::atomic<int> bank{0};        // 0: the ROM; n: banks[n - 1]
	std::atomic<int> romInst{1};     // 1..128: the last ROM timbre chosen
	std::atomic<int> loadReq{0};     // a bank to send whole (b_syx_load), taken by the emulator thread
	std::atomic<int> loadLeft{0};    // messages still to send, for the status readout
	int loading = 0, loadFrames = 0; // emulator thread: the bank being sent, frames before its next message
	size_t loadPos = 0;
	int assignFrames = 0;            // emulator thread: frames before fixAssignModes() after a Program Change
	std::atomic<int> inst{1};        // 1..128: the timbre, or the tone of the bank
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

// The Roland SysEx messages of a .syx file, or of a Standard MIDI File (where F0 is followed by a length).
std::vector<std::vector<uint8_t>> sysexMessages(const std::vector<uint8_t> &d) {
	std::vector<std::vector<uint8_t>> out;
	for (size_t i = 0; i + 1 < d.size(); ++i) {
		if (d[i] != 0xF0) continue;
		size_t from = i + 1, end = 0;
		if (d[from] == 0x41) {
			for (end = from; end < d.size() && d[end] < 0x80; ++end) {}
			if (end >= d.size() || d[end] != 0xF7) continue;
		} else {
			size_t n = 0;
			while (from < d.size() && (d[from] & 0x80)) n = (n << 7) | (d[from++] & 0x7f);
			if (from >= d.size()) break;
			n = (n << 7) | d[from++];
			if (n < 2 || from + n > d.size() || d[from] != 0x41 || d[from + n - 1] != 0xF7) continue;
			end = from + n - 1;
		}
		std::vector<uint8_t> m{0xF0};
		m.insert(m.end(), d.begin() + long(from), d.begin() + long(end) + 1);
		out.push_back(std::move(m));
		i = end;
	}
	return out;
}

// The tones a DT1 message writes into Tone Memory (64 slots of 256 bytes from 08 00 00). A tone is the first 246
// bytes of its slot: dumps send either those alone or the whole slot, several slots sometimes in one message.
void addTones(const std::vector<uint8_t> &m, std::vector<Tone> &tones) {
	constexpr uint32_t kBase = 0x08 << 14, kRec = D110CoreNative::kToneMemRecord;
	if (m.size() < 10 + D110CoreNative::kToneRecord || m[3] != 0x16 || m[4] != 0x12) return;
	const uint32_t at = (uint32_t(m[5]) << 14) | (uint32_t(m[6]) << 7) | m[7];
	if (at < kBase || (at - kBase) % kRec) return;
	uint32_t sum = 0;
	for (size_t i = 5; i + 1 < m.size(); ++i) sum += m[i]; // address, data and checksum add up to 0 mod 128
	if (sum & 0x7f) return;
	const size_t len = m.size() - 10;
	for (size_t off = 0; off + D110CoreNative::kToneRecord <= len && at - kBase + off < 64 * kRec && tones.size() < kMaxTones; off += kRec) {
		Tone t;
		std::memcpy(t.data, m.data() + 8 + off, sizeof t.data);
		for (int c = 0; c < 10 && t.data[c] >= 32 && t.data[c] < 127; ++c) t.name += char(t.data[c]);
		while (!t.name.empty() && t.name.back() == ' ') t.name.pop_back();
		if (t.name.empty()) continue;
		bool have = false;
		for (const Tone &o : tones) have |= !std::memcmp(o.data, t.data, sizeof t.data);
		if (!have) tones.push_back(t);
	}
}

void loadBanks(const std::string &dir, std::vector<Bank> &banks) {
	DIR *d = opendir(dir.c_str());
	if (!d) return;
	std::vector<std::string> names;
	while (const dirent *e = readdir(d)) {
		std::string n = e->d_name, low = n;
		for (char &c : low) c = char(std::tolower(uint8_t(c)));
		const std::string ext = low.size() > 4 ? low.substr(low.size() - 4) : "";
		if (n[0] != '.' && (ext == ".syx" || ext == ".mid") && n.find_first_of("\t\n") == std::string::npos)
			names.push_back(n);
	}
	closedir(d);
	std::sort(names.begin(), names.end(), [](const std::string &a, const std::string &b) {
		return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
		                                    [](char x, char y) { return std::tolower(uint8_t(x)) < std::tolower(uint8_t(y)); });
	});
	for (const std::string &n : names) {
		std::vector<uint8_t> data;
		if (banks.size() >= kMaxBanks || !readFile(dir + "/" + n, data) || data.size() > kMaxSyxFile) continue;
		Bank b;
		b.file = n;
		b.messages = sysexMessages(data);
		for (const auto &m : b.messages) addTones(m, b.tones);
		if (!b.messages.empty()) banks.push_back(std::move(b));
	}
}

// What the selector points at, as a favorite (index 0: a bank without tones).
Fav currentSound(const Inst *in) {
	const int b = in->bank.load(), i = in->inst.load();
	Fav v;
	if (b == 0) { v.index = i; return v; }
	const Bank &k = in->banks[size_t(b) - 1];
	if (i < 1 || i > int(k.tones.size())) return v;
	v.file = k.file;
	v.index = i;
	v.name = k.tones[size_t(i) - 1].name;
	return v;
}

// Finds a favorite's bank and tone, by number if the name still matches, else by name.
bool findFav(const Inst *in, const Fav &v, int &bank, int &index) {
	if (v.index <= 0) return false;
	if (v.file.empty()) { bank = 0; index = v.index; return true; }
	for (size_t b = 0; b < in->banks.size(); ++b) {
		const Bank &k = in->banks[b];
		if (k.file != v.file) continue;
		bank = int(b) + 1;
		if (v.index <= int(k.tones.size()) && k.tones[size_t(v.index) - 1].name == v.name) { index = v.index; return true; }
		for (size_t i = 0; i < k.tones.size(); ++i)
			if (k.tones[i].name == v.name) { index = int(i) + 1; return true; }
		return false;
	}
	return false;
}

// The engine applies a Program Change from its own timbre memory, and the RAM mirror only sends what changed in the
// firmware's RAM: back from a bank tone to the same timbre, the Part's assign mode stayed wrong in the engine. Once
// the firmware has had time to load the timbre, give the engine that one byte of Timbre Temporary (a write past
// offset 2 reloads no timbre in munt, so sounding notes are left alone).
constexpr int kAssignFrames = 44100 / 5;

void engineMidi(Inst *in, const uint8_t *m, int len) {
	in->eng.midi(m, len);
	if ((m[0] & 0xF0) == 0xC0) in->assignFrames = kAssignFrames;
}

void fixAssignModes(Inst *in) {
	std::vector<uint8_t> ram(D110CoreNative::kRamSize);
	if (!in->eng.core().getRam(ram.data())) return;
	for (int part = 0; part < 8; ++part) {
		const int at = part * D110CoreNative::kTimbreTempRecord + 5;
		uint8_t msg[D110CoreNative::kMaxSysexBytes];
		const int n = D110CoreNative::buildDt1Message(D110CoreNative::kSysexTimbreTemp, at, ram.data() + D110CoreNative::kRamTimbreTemp + at, 1, msg);
		if (n > 0) in->eng.synth()->playSysexNow(msg, MT32Emu::Bit32u(n));
	}
}

// Makes the Part on `chan` play the selected sound. Emulator thread (or inline).
void applySound(Inst *in) {
	const int chan = in->chan.load(), b = in->bank.load(), i = in->inst.load();
	if (b == 0) {
		const uint8_t pc[2] = {uint8_t(0xC0 | (chan - 1)), uint8_t(i - 1)};
		engineMidi(in, pc, 2);
		return;
	}
	const Bank &k = in->banks[size_t(b) - 1];
	if (chan < 2 || chan > 9 || i < 1 || i > int(k.tones.size())) return; // only Parts 1..8 (factory channels) take a tone
	constexpr int kPiece = 123;
	uint8_t msg[D110CoreNative::kMaxSysexBytes];
	for (int off = 0; off < D110CoreNative::kToneRecord; off += kPiece) {
		const int n = D110CoreNative::buildDt1Message(D110CoreNative::kSysexToneTemp, (chan - 2) * D110CoreNative::kToneRecord + off,
		                                              k.tones[size_t(i) - 1].data + off, std::min(kPiece, D110CoreNative::kToneRecord - off), msg);
		if (n > 0) in->eng.midi(msg, n);
	}
}

void readNames(Inst *in);

// Sends a bank's messages one at a time, at the pace of a MIDI cable plus a gap for the firmware.
void stepLoad(Inst *in, int frames) {
	if (const int req = in->loadReq.exchange(0)) {
		in->loading = req;
		in->loadPos = 0;
		in->loadFrames = 0;
	}
	if (!in->loading || (in->loadFrames -= frames) > 0) return;
	const Bank &k = in->banks[size_t(in->loading) - 1];
	if (in->loadPos < k.messages.size()) {
		const auto &m = k.messages[in->loadPos++];
		in->eng.midi(m.data(), int(m.size()));
		in->loadFrames = int(m.size()) * 44100 / 3125 + 44100 / 50;
		in->loadLeft.store(int(k.messages.size() - in->loadPos) + 1);
	} else { // the last one has had its time: the timbres may have new names, and the dump may have changed the part
		in->loading = 0;
		in->loadLeft.store(0);
		readNames(in);
		applySound(in);
	}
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

void saverThread(Inst *in) {
	std::unique_lock<std::mutex> lock(in->saveM);
	for (;;) {
		in->saveCv.wait(lock, [in] { return in->saveDirty || in->saveQuit; });
		if (!in->saveDirty) return; // quitting, everything written
		in->saveDirty = false;
		lock.unlock();
		saveFavorites();
		lock.lock();
	}
}

void requestSave(Inst *in) {
	{
		std::lock_guard<std::mutex> lock(in->saveM);
		in->saveDirty = true;
	}
	if (!in->saver.joinable()) in->saver = std::thread(saverThread, in);
	in->saveCv.notify_one();
}

void drainMidi(Inst *in) {
	uint32_t r = in->mr.load(std::memory_order_relaxed);
	const uint32_t w = in->mw.load(std::memory_order_acquire);
	while (r != w) {
		const MidiMsg &m = in->fifo[r & (kMidiSlots - 1)];
		engineMidi(in, m.d, m.len);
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
		applySound(in);
		in->resetStats.store(true);
	}
	stepLoad(in, frames);
	if (in->assignFrames > 0 && (in->assignFrames -= frames) <= 0) fixAssignModes(in);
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

// Flush denormals to zero on this thread: the wrapper does it for the host's audio thread only (vst2_wrap.c), and
// slow float paths cost tens of times more on ARM.
void flushDenormals() {
#if defined(__aarch64__)
	uint64_t cr;
	__asm__ __volatile__("mrs %0, fpcr" : "=r"(cr));
	__asm__ __volatile__("msr fpcr, %0" : : "r"(cr | (1u << 24)));
#elif defined(__arm__) && defined(__VFP_FP__)
	uint32_t cr;
	__asm__ __volatile__("vmrs %0, fpscr" : "=r"(cr));
	__asm__ __volatile__("vmsr fpscr, %0" : : "r"(cr | (1u << 24)));
#endif
}

// SCHED_FIFO, or back to a normal thread. False if the system refuses.
bool setRealtime(bool on) {
	sched_param sp{};
	sp.sched_priority = on ? fastcores::rt_priority(kRtPriority) : 0;
	const int err = pthread_setschedparam(pthread_self(), on ? SCHED_FIFO : SCHED_OTHER, &sp);
	if (err) std::fprintf(stderr, "[di111] no real-time priority: %s\n", std::strerror(err));
	return !err;
}

int64_t threadCpuNs() {
	timespec t{};
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
	return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

void emuThread(Inst *in) {
	fastcores::pin_this_thread(); // before anything starts its own workers: they inherit the mask
	flushDenormals();
	if (!in->eng.start(std::move(in->roms), 44100.0)) {
		in->startError = in->eng.lastError();
		in->failed.store(true, std::memory_order_release);
		return;
	}
	readNames(in);
	bool realtime = setRealtime(true); // only now: the boot must not hold a core at real-time priority
	const bool allowed = realtime;
	in->ready.store(true, std::memory_order_release);
	uint32_t chunks = 0, logged = 0, minFill = kRingFrames;
	int64_t windowNs = 0;
	int windowFrames = 0;
	float l[kChunk], r[kChunk];
	while (!in->stop.load(std::memory_order_relaxed)) {
		const uint32_t w = in->rw.load(std::memory_order_relaxed);
		const uint32_t fill = w - in->rr.load(std::memory_order_acquire);
		if (in->primed.load(std::memory_order_relaxed) && fill < minFill) minFill = fill;
		if (fill >= kBufferFrames[in->buffer.load(std::memory_order_relaxed)]) {
			drainMidi(in);
			in->primed.store(true, std::memory_order_relaxed);
			usleep(1000);
			continue;
		}
		const int64_t t0 = threadCpuNs();
		step(in, l, r, kChunk);
		windowNs += threadCpuNs() - t0;
		windowFrames += kChunk;
		if (in->resetStats.exchange(false)) {
			in->peakLoad.store(0);
			in->dropouts.store(0);
			logged = 0;
			windowNs = 0;
			windowFrames = 0;
		} else if (windowFrames >= kLoadWindow) {
			const int load = int(double(windowNs) * 44100.0 / (double(windowFrames) * 1e7));
			const int rounded = (load + 5) / 10 * 10;
			if (rounded > in->peakLoad.load()) in->peakLoad.store(rounded);
			windowNs = 0;
			windowFrames = 0;
			// An overloaded thread never sleeps: at real-time priority it would starve MPC's screen and MIDI threads
			// on its core. Run as a normal thread until the load is down again.
			if (allowed && (load >= 95 ? realtime : !realtime && load < 80)) {
				setRealtime(load < 95);
				realtime = load < 95;
			}
		}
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
	loadFavorites(dir + "/favorites.txt");
	loadBanks(dir + "/../d111-sysex", in->banks);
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
	if (in->saver.joinable()) {
		{
			std::lock_guard<std::mutex> lock(in->saveM);
			in->saveQuit = true;
		}
		in->saveCv.notify_one();
		in->saver.join();
	}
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
	if ((m[0] & 0xF0) == 0xC0 && len > 1) { // keep the selector in step: a Program Change selects a ROM timbre
		in->bank.store(0);
		in->inst.store((m[1] & 127) + 1);
		in->romInst.store((m[1] & 127) + 1);
		in->resetStats.store(true);
	}
	if (in->inlineMode) {
		if (in->ready.load()) engineMidi(in, m, len);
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
	} else if (!std::strcmp(key, "buffer")) {
		const int i = std::atoi(val); // an option's index, like "chan"
		if (i >= 0 && i < kBuffers && i != in->buffer.load()) {
			in->buffer.store(i);
			in->resetStats.store(true);
		}
	} else if (!std::strcmp(key, "inst")) {
		const int b = in->bank.load();
		int n = std::atoi(val);
		const int max = b == 0 ? 128 : int(in->banks[size_t(b) - 1].tones.size());
		if (n > max) n = max;
		if (n < 1) return;
		in->inst.store(n);
		if (b == 0) in->romInst.store(n);
		in->instSeq.fetch_add(1, std::memory_order_release);
	} else if (!std::strcmp(key, "bank")) {
		int b = std::atoi(val);
		if (b > int(in->banks.size())) b = int(in->banks.size());
		if (b < 0 || b == in->bank.load()) return;
		in->inst.store(b == 0 ? in->romInst.load() : 1);
		in->bank.store(b);
		in->instSeq.fetch_add(1, std::memory_order_release);
	} else if (!std::strcmp(key, "fav")) { // a pick in the PRESET menu; 0 and empty slots change nothing
		// A slot's content changes with the list, so a program number a host saved with a project must not override
		// the project's instrument: ignore picks while still booting, which is when a project is loaded.
		int b = 0, n = 0;
		if (!in->ready.load() || !findFav(in, favoriteAt(std::atoi(val)), b, n)) return;
		if (b == in->bank.load() && n == in->inst.load()) return;
		in->inst.store(n);
		in->bank.store(b);
		if (b == 0) in->romInst.store(n);
		in->instSeq.fetch_add(1, std::memory_order_release);
	} else if (!std::strcmp(key, "b_fav_add") || !std::strcmp(key, "b_fav_del")) {
		const Fav v = currentSound(in);
		if (std::atof(val) > 0.5 && v.index > 0 && editFavorites(v, key[6] == 'a')) requestSave(in);
	} else if (!std::strcmp(key, "b_syx_load")) {
		if (std::atof(val) > 0.5 && in->ready.load() && in->bank.load() > 0) in->loadReq.store(in->bank.load());
	} else if (!std::strcmp(key, "state")) { // a saved project: what get_param("state") wrote
		int g, c, n;
		if (std::sscanf(val, "gain=%d chan=%d inst=%d", &g, &c, &n) != 3) return;
		if (g >= 0 && g <= 100) in->gain.store(g);
		if (c >= 1 && c <= 16) in->chan.store(c);
		// Projects saved by 0.2.0 stop here. " rom=" and " bank=" (last: a file name may hold spaces) follow.
		const char *r = std::strstr(val, " rom="), *b = std::strstr(val, " bank=");
		int rom = r ? std::atoi(r + 5) : n, bank = 0;
		if (b)
			for (size_t i = 0; i < in->banks.size(); ++i)
				if (in->banks[i].file == b + 6) bank = int(i) + 1;
		if (rom < 1 || rom > 128) rom = 1;
		const char *bf = std::strstr(val, " buf="); // absent before 0.4.0
		const int buffer = bf ? std::atoi(bf + 5) : 0;
		in->buffer.store(buffer >= 0 && buffer < kBuffers ? buffer : 0);
		in->romInst.store(rom);
		const int max = bank ? int(in->banks[size_t(bank) - 1].tones.size()) : 128;
		in->inst.store(bank == 0 ? rom : (n >= 1 && n <= max ? n : 1));
		in->bank.store(bank);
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
	if (!std::strcmp(key, "chan")) { // must be the option's exact label (params.json)
		const int c = in->chan.load();
		if (c >= 2 && c <= 9) return std::snprintf(buf, size_t(n), "%d Part %d", c, c - 1);
		return std::snprintf(buf, size_t(n), c == 10 ? "%d Rhythm" : "%d (none)", c);
	}
	if (!std::strcmp(key, "buffer")) return std::snprintf(buf, size_t(n), "%s", kBufferLabels[in->buffer.load()]);
	if (!std::strcmp(key, "fav")) return std::snprintf(buf, size_t(n), "%d", favoriteSlot(currentSound(in)));
	if (!std::strcmp(key, "b_syx_load")) return std::snprintf(buf, size_t(n), "0");
	if (!std::strncmp(key, "b_fav_", 6)) return std::snprintf(buf, size_t(n), "0");
	if (!std::strncmp(key, "fav:", 4)) { // the PRESET menu entries
		const int slot = std::atoi(key + 4);
		if (slot == 0) return std::snprintf(buf, size_t(n), "Not a favorite");
		const Fav v = favoriteAt(slot);
		if (!v.index) return std::snprintf(buf, size_t(n), "%02d -", slot);
		if (!v.file.empty()) return std::snprintf(buf, size_t(n), "%02d %s", slot, v.name.c_str());
		std::lock_guard<std::mutex> lock(in->text);
		return std::snprintf(buf, size_t(n), "%02d %s", slot, in->names[v.index - 1]);
	}
	if (!std::strcmp(key, "state")) {
		const int b = in->bank.load();
		return std::snprintf(buf, size_t(n), "gain=%d chan=%d inst=%d rom=%d buf=%d%s%s", in->gain.load(), in->chan.load(), in->inst.load(),
		                     in->romInst.load(), in->buffer.load(), b ? " bank=" : "", b ? in->banks[size_t(b) - 1].file.c_str() : "");
	}
	if (!std::strcmp(key, "inst")) return std::snprintf(buf, size_t(n), "%d", in->inst.load());
	if (!std::strcmp(key, "bank")) return std::snprintf(buf, size_t(n), "%d", in->bank.load());
	if (!std::strcmp(key, "bank_display")) {
		const int b = in->bank.load();
		if (!b) return std::snprintf(buf, size_t(n), "ROM");
		std::string f = in->banks[size_t(b) - 1].file;
		f.resize(f.size() - 4);
		return std::snprintf(buf, size_t(n), "%s", f.c_str());
	}
	if (!std::strcmp(key, "lcd1") || !std::strcmp(key, "lcd2")) {
		std::lock_guard<std::mutex> lock(in->text);
		const char *t = in->lcd[key[3] - '1'];
		return std::snprintf(buf, size_t(n), "%s", *t ? t : " ");
	}
	// "inst_display": the name of the current one; "inst:<n>": the name of timbre n.
	const bool cur = !std::strcmp(key, "inst_display");
	if (cur && in->bank.load()) {
		const Fav v = currentSound(in);
		if (!v.index) return std::snprintf(buf, size_t(n), "No tones in file");
		return std::snprintf(buf, size_t(n), "%s%d %s", favoriteSlot(v) ? "* " : "", v.index, v.name.c_str());
	}
	if (cur || !std::strncmp(key, "inst:", 5)) {
		const int i = cur ? in->inst.load() : std::atoi(key + 5);
		Fav v;
		v.index = i;
		const char *mark = cur && favoriteSlot(v) ? "* " : "";
		std::lock_guard<std::mutex> lock(in->text);
		if (i < 1 || i > 128 || !in->names[i - 1][0]) return -1;
		return std::snprintf(buf, size_t(n), "%s%s", mark, in->names[i - 1]);
	}
	for (const auto &b : kButtons)
		if (!std::strcmp(key, b.key)) return std::snprintf(buf, size_t(n), "0");
	if (!std::strcmp(key, "status")) {
		if (!in->romError.empty()) return std::snprintf(buf, size_t(n), "%s", in->romError.c_str());
		if (in->failed.load(std::memory_order_acquire)) return std::snprintf(buf, size_t(n), "%s", in->startError.c_str());
		if (!in->ready.load(std::memory_order_acquire)) return std::snprintf(buf, size_t(n), "Booting");
		const uint32_t d = in->dropouts.load();
		if (const int left = in->loadLeft.load()) return std::snprintf(buf, size_t(n), "Loading, %d left", left);
		const int c = in->chan.load();
		if (in->bank.load() && (c < 2 || c > 9)) return std::snprintf(buf, size_t(n), "Pick a Part channel");
		const int load = in->peakLoad.load();
		if (d) return std::snprintf(buf, size_t(n), "Load %d%%, %u dropouts", load, d);
		if (load) return std::snprintf(buf, size_t(n), "Ready, load %d%%", load);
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
