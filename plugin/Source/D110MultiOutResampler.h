// Host-rate conversion for the multi-output render path.
//
// MT32Emu::SampleRateConverter only drives Synth::render(), the plain stereo mix. The six
// individual outputs come from Synth::renderD110MultiOutput(), which produces samples at the
// engine's own rate: handed to the host unconverted, they play at the wrong pitch whenever the
// host does not run at that rate.
//
// This runs the eight channels (MIX L/R + 6 mono) through munt's own resampler, as four
// stereo streams fed by one shared render of the synth. All four are built the same way and
// asked for the same lengths, so they consume their input in lockstep.
#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include <mt32emu/mt32emu.h>

// Internal to munt, but part of the static library we link, and the same model
// SampleRateConverter builds for the stereo path.
#include "../../munt/mt32emu/src/srchelper/srctools/include/ResamplerModel.h"

class D110MultiOutResampler {
public:
	D110MultiOutResampler(MT32Emu::Synth &useSynth, double targetSampleRate)
		: synth(useSynth), mix(kRunFrames * 2), individual(kRunFrames * 6) {
		for (auto &stream : streams) {
			stream.owner = this;
			stream.fifo.resize(kFifoFrames * 2);
			stream.model = &SRCTools::ResamplerModel::createResamplerModel(
				stream, synth.getStereoOutputSampleRate(), targetSampleRate,
				SRCTools::ResamplerModel::GOOD);
		}
	}

	~D110MultiOutResampler() {
		for (auto &stream : streams)
			SRCTools::ResamplerModel::freeResamplerModel(*stream.model, stream);
	}

	D110MultiOutResampler(const D110MultiOutResampler &) = delete;
	D110MultiOutResampler &operator=(const D110MultiOutResampler &) = delete;

	// numFrames at the host rate. mixStereo is interleaved; a null entry in individualOut
	// means that output is not connected. Does not allocate.
	void getOutputSamples(float *mixStereo, float *const (&individualOut)[6], unsigned int numFrames) {
		for (unsigned int i = 0; i < 6; ++i) connected[i] = individualOut[i] != nullptr;

		float pair[kBlockFrames * 2];
		for (unsigned int done = 0; done < numFrames;) {
			const unsigned int frames = std::min(numFrames - done, kBlockFrames);
			streams[0].model->getOutputSamples(mixStereo + done * 2, frames);
			for (unsigned int s = 1; s < 4; ++s) {
				streams[s].model->getOutputSamples(pair, frames);
				for (unsigned int side = 0; side < 2; ++side) {
					float *out = individualOut[(s - 1) * 2 + side];
					if (out == nullptr) continue;
					for (unsigned int f = 0; f < frames; ++f) out[done + f] = pair[f * 2 + side];
				}
			}
			done += frames;
		}
	}

private:
	static constexpr unsigned int kBlockFrames = 256;  // host frames per resampler turn
	static constexpr unsigned int kRunFrames = 4096;   // most frames rendered in one go
	static constexpr unsigned int kFifoFrames = 16384; // engine frames waiting per stream

	struct Stream : SRCTools::FloatSampleProvider {
		D110MultiOutResampler *owner = nullptr;
		SRCTools::FloatSampleProvider *model = nullptr;
		std::vector<float> fifo; // interleaved stereo
		unsigned int start = 0, count = 0; // in frames

		void getOutputSamples(float *out, unsigned int frames) override {
			while (frames > 0) {
				// Render only what is asked for: rendering ahead would delay the MIDI
				// events that processBlock() applies between two calls.
				if (count == 0) owner->render(std::min(frames, kRunFrames));
				const unsigned int n = std::min(frames, count);
				std::memcpy(out, fifo.data() + start * 2, n * 2 * sizeof(float));
				out += n * 2;
				frames -= n;
				start += n;
				count -= n;
			}
		}

		float *append(unsigned int frames) {
			if (start + count + frames > kFifoFrames) {
				std::memmove(fifo.data(), fifo.data() + start * 2, count * 2 * sizeof(float));
				start = 0;
			}
			float *tail = fifo.data() + (start + count) * 2;
			count += frames;
			return tail;
		}
	};

	void render(unsigned int frames) {
		MT32Emu::D110MultiOutputStreams out = {};
		out.mixStereo = mix.data();
		for (unsigned int i = 0; i < 6; ++i)
			out.individualMono[i] = connected[i] ? individual.data() + i * kRunFrames : nullptr;
		synth.renderD110MultiOutput(out, frames);

		std::memcpy(streams[0].append(frames), mix.data(), frames * 2 * sizeof(float));
		for (unsigned int s = 1; s < 4; ++s) {
			float *tail = streams[s].append(frames);
			for (unsigned int side = 0; side < 2; ++side) {
				const float *source = out.individualMono[(s - 1) * 2 + side];
				for (unsigned int f = 0; f < frames; ++f)
					tail[f * 2 + side] = source != nullptr ? source[f] : 0.0f;
			}
		}
	}

	MT32Emu::Synth &synth;
	std::vector<float> mix, individual;
	bool connected[6] = {};
	std::array<Stream, 4> streams;
};
