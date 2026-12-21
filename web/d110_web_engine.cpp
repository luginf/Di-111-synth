#include "d110_web_engine.h"

#include <cstring>

namespace d110web {

namespace {
// Same value as D110AudioProcessor::kExtendedPartialCount.
constexpr MT32Emu::Bit32u kExtendedPartialCount = 128;
} // namespace

Engine::Engine() = default;
Engine::~Engine() { stop(); }

void Engine::stop() {
	running_ = false;
	core_.stop();
	converter_.reset();
	synth_.reset();
	if (controlImage_ != nullptr) MT32Emu::ROMImage::freeROMImage(controlImage_);
	if (pcmImage_ != nullptr) MT32Emu::ROMImage::freeROMImage(pcmImage_);
	controlImage_ = pcmImage_ = nullptr;
	controlFile_.reset();
	pcmFile_.reset();
}

bool Engine::start(Roms roms, double sampleRate, std::vector<uint8_t> rams, std::vector<uint8_t> memcs) {
	stop();
	sampleRate_ = sampleRate;
	controlBytes_ = std::move(roms.control);
	pcmBytes_ = std::move(roms.pcm);
	bossBytes_ = std::move(roms.boss);

	controlFile_ = std::make_unique<MT32Emu::ArrayFile>(controlBytes_.data(), controlBytes_.size());
	pcmFile_ = std::make_unique<MT32Emu::ArrayFile>(pcmBytes_.data(), pcmBytes_.size());
	controlImage_ = MT32Emu::ROMImage::makeROMImage(controlFile_.get());
	pcmImage_ = MT32Emu::ROMImage::makeROMImage(pcmFile_.get());
	if (controlImage_->getROMInfo() == nullptr) { lastError_ = "Control ROM not recognised (unexpected size/checksum)."; stop(); return false; }
	if (pcmImage_->getROMInfo() == nullptr) { lastError_ = "PCM ROM not recognised (unexpected size/checksum)."; stop(); return false; }

	synth_ = std::make_unique<MT32Emu::Synth>();
	// Before open(): see openSynthIfReady() in PluginProcessor.cpp.
	if (!bossBytes_.empty())
		synth_->setBossReverbROM(bossBytes_.data(), static_cast<MT32Emu::Bit32u>(bossBytes_.size()));
	if (!synth_->open(*controlImage_, *pcmImage_, kExtendedPartialCount, MT32Emu::AnalogOutputMode_COARSE, false)) {
		lastError_ = "Synth failed to open with these ROM files.";
		stop();
		return false;
	}
	// The D-110 pans the other way round from the MT-32 (confirmed on a real unit).
	synth_->setReversedStereoEnabled(true);
	synth_->setReverbEnabled(true);
	converter_ = std::make_unique<MT32Emu::SampleRateConverter>(*synth_, sampleRate_, MT32Emu::SamplerateConversionQuality_GOOD);

	const bool virgin = rams.empty();
	if (!core_.startFromMemory(std::move(roms.firmware), std::move(roms.presets), std::move(roms.cgrom),
	                           std::move(rams), std::move(memcs))) {
		lastError_ = "Could not start the firmware: " + core_.lastStartError();
		stop();
		return false;
	}
	core_.setStuckPolicy(D110CoreNative::StuckPolicy::La32Ramps);
	if (virgin) core_.factoryReset();
	lastError_.clear();
	running_ = true;
	return true;
}

void Engine::midi(const uint8_t *bytes, int len) {
	if (!running_ || len <= 0) return;
	const uint8_t status = bytes[0];
	// Clock and active sensing say nothing the panel can show (see forwardMidiToFirmware()).
	if (status == 0xF8 || status == 0xFE) return;

	core_.pushMidi(bytes, len);

	if (status == 0xF0) {
		synth_->playSysex(bytes, static_cast<MT32Emu::Bit32u>(len));
		return;
	}
	const uint8_t type = status & 0xF0;
	// Notes (and poly aftertouch) are voiced by the firmware and reach the engine through
	// popNoteEvent(); sending them here as well would play every note twice.
	if (type == 0x80 || type == 0x90 || type == 0xA0) return;
	const MT32Emu::Bit32u msg = status | (len > 1 ? MT32Emu::Bit32u(bytes[1]) << 8 : 0)
	                          | (len > 2 ? MT32Emu::Bit32u(bytes[2]) << 16 : 0);
	synth_->playMsg(msg);
}

void Engine::drainFirmware() {
	// Parameters first, then notes - playSysexNow acts immediately, like playMsgOnPart, so the
	// order of this loop is the order the engine sees them (see processBlock()).
	MT32Emu::Bit8u sysex[D110CoreNative::kMaxSysexBytes];
	while (const int len = core_.popSysex(sysex))
		synth_->playSysexNow(sysex, static_cast<MT32Emu::Bit32u>(len));
	D110CoreNative::NoteEvent ev;
	while (core_.popNoteEvent(ev)) {
		if (ev.part > 8) continue;
		synth_->playMsgOnPart(ev.part, ev.on ? 0x9 : 0x8, ev.note, ev.velocity);
	}
	// Rhythm voices that finished: the firmware ignores their key-off, so tell it (frees its LA32 slots).
	MT32Emu::Bit8u endedKey;
	while (synth_->popEndedRhythmPoly(endedKey)) core_.rhythmVoiceEnded(endedKey);
}

void Engine::render(float *left, float *right, int frames) {
	if (!running_ || frames <= 0) {
		for (int i = 0; i < frames; ++i) left[i] = right[i] = 0.0f;
		return;
	}
	drainFirmware();
	if (static_cast<int>(interleaved_.size()) < frames * 2) interleaved_.resize(size_t(frames) * 2);
	converter_->getOutputSamples(interleaved_.data(), static_cast<unsigned int>(frames));
	for (int i = 0; i < frames; ++i) {
		left[i] = interleaved_[size_t(i) * 2];
		right[i] = interleaved_[size_t(i) * 2 + 1];
	}
	// At the end of the block, as in the plugin: what this block's MIDI queued is processed now and
	// surfaces on the next call (the fixed one-block latency).
	core_.runForSeconds(double(frames) / sampleRate_);
}

} // namespace d110web
