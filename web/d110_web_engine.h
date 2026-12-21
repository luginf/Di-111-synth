// Di-111 web engine: the firmware core (D110CoreNative) wired to the sound engine (munt) with
// no JUCE and no file system, so the same C++ compiles natively (tests) and to WebAssembly.
//
// This is the bridge PluginProcessor.cpp does inline (openSynthIfReady(), the MIDI forwarding in
// handleIncomingMidiMessage()/forwardMidiToFirmware(), the drains at the top of processBlock()):
//   - every MIDI message goes to the firmware (core.pushMidi) as on the real unit;
//   - notes are voiced by the firmware (popNoteEvent -> playMsgOnPart), everything else also goes
//     straight to the sound engine;
//   - SysEx the firmware mirrors from its RAM reaches the engine before the notes of that block.
// MIDI is applied at the start of each render() call (a Web Audio quantum is 128 frames, ~2.7 ms).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Source/native/D110CoreNative.h"
#include <mt32emu/mt32emu.h>

namespace d110web {

class Engine {
public:
	struct Roms {
		std::vector<uint8_t> firmware; // d-110.v1.10.ic19.bin, 32768 bytes
		std::vector<uint8_t> presets;  // r15179873-lh5310-97.ic12.bin, 131072 bytes
		std::vector<uint8_t> cgrom;    // msm6222b-01.bin, 4096 bytes
		std::vector<uint8_t> control;  // assembled control ROM image for munt (ctrl_d110_v1.10.bin)
		std::vector<uint8_t> pcm;      // assembled PCM ROM image for munt (pcm_d110.bin)
		std::vector<uint8_t> boss;     // optional BOSS reverb ROM
	};

	Engine();
	~Engine();

	// rams/memcs: a saved battery RAM / memory card (32768 bytes each) or empty for a factory-fresh
	// instrument. Returns false and sets lastError() on a bad ROM.
	bool start(Roms roms, double sampleRate, std::vector<uint8_t> rams = {}, std::vector<uint8_t> memcs = {});
	void stop();
	bool isRunning() const { return running_; }
	const std::string &lastError() const { return lastError_; }

	void midi(const uint8_t *bytes, int len);
	// Renders `frames` stereo frames (non-interleaved output) and advances the firmware by the same
	// amount of time.
	void render(float *left, float *right, int frames);

	D110CoreNative &core() { return core_; }
	MT32Emu::Synth *synth() { return synth_.get(); }

private:
	void drainFirmware();

	D110CoreNative core_;
	std::unique_ptr<MT32Emu::ArrayFile> controlFile_, pcmFile_;
	const MT32Emu::ROMImage *controlImage_ = nullptr;
	const MT32Emu::ROMImage *pcmImage_ = nullptr;
	std::unique_ptr<MT32Emu::Synth> synth_;
	std::unique_ptr<MT32Emu::SampleRateConverter> converter_;
	std::vector<uint8_t> controlBytes_, pcmBytes_, bossBytes_;
	std::vector<float> interleaved_;
	double sampleRate_ = 48000.0;
	bool running_ = false;
	std::string lastError_;
};

} // namespace d110web
