#pragma once

#include <array>

#include <juce_gui_basics/juce_gui_basics.h>

#include "D110SequencerEngine.h"

// The transport row's own dialogs/menus (time signature, tempo, METRO mode+volume) - shared by
// every view that has a copy of this row (SequencerPanel, SequencerGridPanel), so they can't
// drift the way they had (Alan's report, 2026-09-22): Grid's own copies were missing Tap Tempo,
// "Custom..." time signature and the whole METRO right-click menu (so metronome volume could
// only be set from Classic). `owner` just anchors each popup/dialog (withTargetComponent(),
// mouse position) - same "captures this/owner for the async callback" convention the rest of
// this codebase already uses for popups, not a new risk.
namespace transport {

using d110seq::D110SequencerEngine;

struct TimeSig {
	int num, den;
};
inline const std::array<TimeSig, 6> &timeSigPresets() {
	static const std::array<TimeSig, 6> presets{{{4, 4}, {3, 4}, {6, 8}, {2, 4}, {5, 4}, {7, 8}}};
	return presets;
}

inline void cycleTimeSignature(D110SequencerEngine &eng) {
	const auto &presets = timeSigPresets();
	size_t idx = 0;
	for (size_t i = 0; i < presets.size(); ++i)
		if (presets[i].num == eng.getTimeSigNumerator() && presets[i].den == eng.getTimeSigDenominator()) {
			idx = i;
			break;
		}
	idx = (idx + 1) % presets.size();
	eng.setTimeSignature(presets[idx].num, presets[idx].den);
}

inline void promptForTimeSignature(D110SequencerEngine &eng, juce::Component &owner, std::function<void()> onChanged) {
	auto *aw = new juce::AlertWindow("Time signature", "Enter a custom time signature (1-32 over 1-32).",
	                                  juce::AlertWindow::NoIcon);
	aw->addTextEditor("num", juce::String(eng.getTimeSigNumerator()), "Numerator:");
	aw->addTextEditor("den", juce::String(eng.getTimeSigDenominator()), "Denominator:");
	aw->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
	aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
	juce::ignoreUnused(owner);
	aw->enterModalState(true, juce::ModalCallbackFunction::create([&eng, aw, onChanged](int result) {
		if (result == 1) {
			const int num = aw->getTextEditorContents("num").getIntValue();
			const int den = aw->getTextEditorContents("den").getIntValue();
			if (num >= 1 && den >= 1) eng.setTimeSignature(num, den);
			if (onChanged) onChanged();
		}
		delete aw;
	}));
}

inline void showTimeSignatureMenu(D110SequencerEngine &eng, juce::Component &owner, std::function<void()> onChanged) {
	const auto &presets = timeSigPresets();
	juce::PopupMenu m;
	for (size_t i = 0; i < presets.size(); ++i) {
		const bool current =
			presets[i].num == eng.getTimeSigNumerator() && presets[i].den == eng.getTimeSigDenominator();
		m.addItem(int(i) + 1, juce::String(presets[i].num) + "/" + juce::String(presets[i].den), true, current);
	}
	m.addSeparator();
	const int customItemId = int(presets.size()) + 1;
	m.addItem(customItemId, "Custom...");

	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&owner).withMousePosition(),
	                [&eng, &owner, customItemId, onChanged](int result) {
		if (result == customItemId) { promptForTimeSignature(eng, owner, onChanged); return; }
		const auto &p = timeSigPresets();
		if (result < 1 || result > int(p.size())) return;
		eng.setTimeSignature(p[size_t(result - 1)].num, p[size_t(result - 1)].den);
		if (onChanged) onChanged();
	});
}

// TAP used to be its own permanent panel button (Alan's request, 2026-08-22) - lives in this
// dialog now. addCustomComponent(), not addButton(): every addButton() exits the AlertWindow's
// modal state on click, but tapping several times in a row needs the dialog to stay open and
// the BPM field to keep updating live.
inline void promptForTempo(D110SequencerEngine &eng, juce::Component &owner, std::function<void()> onChanged) {
	auto *aw = new juce::AlertWindow("Set tempo", "Enter a tempo in BPM (20-300), or tap the beat.",
	                                  juce::AlertWindow::NoIcon);
	aw->addTextEditor("bpm", juce::String(eng.getTempo(), 1), "BPM:");

	auto *tapButton = new juce::TextButton("Tap");
	tapButton->setSize(80, 24);
	tapButton->onClick = [&eng, aw] {
		eng.registerTapTempo();
		if (auto *editor = aw->getTextEditor("bpm"))
			editor->setText(juce::String(eng.getTempo(), 1), juce::dontSendNotification);
	};
	aw->addCustomComponent(tapButton);

	aw->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
	aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
	juce::ignoreUnused(owner);
	aw->enterModalState(true, juce::ModalCallbackFunction::create([&eng, aw, tapButton, onChanged](int result) {
		if (result == 1) {
			const double bpm = aw->getTextEditorContents("bpm").getDoubleValue();
			if (bpm > 0.0) eng.setTempo(bpm);
			if (onChanged) onChanged();
		}
		delete tapButton; // addCustomComponent() takes no ownership - see its own doc comment
		delete aw;
	}));
}

inline void promptForMetronomeVolume(D110SequencerEngine &eng, juce::Component &owner, std::function<void()> onChanged) {
	auto *aw = new juce::AlertWindow("Set metronome volume", "Enter a volume percentage (0-150).",
	                                  juce::AlertWindow::NoIcon);
	aw->addTextEditor("vol", juce::String(juce::roundToInt(eng.getMetronomeVolume() * 100.0f)), "Volume %:");
	aw->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
	aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
	juce::ignoreUnused(owner);
	aw->enterModalState(true, juce::ModalCallbackFunction::create([&eng, aw, onChanged](int result) {
		if (result == 1) {
			// setMetronomeVolume() itself clamps to 0-150 - no need to duplicate that here,
			// only to guard against an unparsable/empty field silently zeroing the volume.
			const juce::String text = aw->getTextEditorContents("vol").trim();
			if (text.containsOnly("0123456789.-")) eng.setMetronomeVolume(text.getFloatValue() / 100.0f);
			if (onChanged) onChanged();
		}
		delete aw;
	}));
}

inline void showMetronomeModeMenu(D110SequencerEngine &eng, juce::Component &owner, std::function<void()> onChanged) {
	using d110seq::MetronomeMode;
	const auto current = eng.getMetronomeMode();

	juce::PopupMenu m;
	m.addItem(1, "Visual only - LED strip, no click", true, current == MetronomeMode::visualOnly);
	m.addItem(2, "Audio only - click, no LED strip", true, current == MetronomeMode::audioOnly);
	m.addItem(3, "Both", true, current == MetronomeMode::both);
	m.addSeparator();
	m.addItem(4, "Use rhythm channel (MIDI ch. 10) instead of the click sound", true,
	          eng.getMetronomeUseChannel10());
	m.addItem(5, "Only while recording, not during plain playback", true, eng.getMetronomeRecordOnly());

	// Result codes 10-15 index into this same array on the way back out; 20 is "Set volume..."
	// (an exact percentage instead of only these 6 presets).
	static constexpr float kVolumePresets[] = { 0.25f, 0.5f, 0.75f, 1.0f, 1.25f, 1.5f };
	static constexpr const char *kVolumeLabels[] = { "25%", "50%", "75%", "100%", "125%", "150%" };
	const float currentVolume = eng.getMetronomeVolume();
	juce::PopupMenu volumeMenu;
	volumeMenu.addItem(20, "Set volume...");
	volumeMenu.addSeparator();
	for (int i = 0; i < 6; ++i)
		volumeMenu.addItem(10 + i, kVolumeLabels[i], true, std::abs(currentVolume - kVolumePresets[i]) < 0.01f);
	m.addSubMenu("Volume", volumeMenu);

	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&owner).withMousePosition(),
	                [&eng, &owner, onChanged](int result) {
		using d110seq::MetronomeMode;
		if (result == 20) { promptForMetronomeVolume(eng, owner, onChanged); return; }
		if (result >= 10 && result < 16) {
			eng.setMetronomeVolume(kVolumePresets[result - 10]);
			if (onChanged) onChanged();
			return;
		}
		switch (result) {
			case 1: eng.setMetronomeMode(MetronomeMode::visualOnly); break;
			case 2: eng.setMetronomeMode(MetronomeMode::audioOnly); break;
			case 3: eng.setMetronomeMode(MetronomeMode::both); break;
			case 4: eng.setMetronomeUseChannel10(!eng.getMetronomeUseChannel10()); break;
			case 5: eng.setMetronomeRecordOnly(!eng.getMetronomeRecordOnly()); break;
			default: return;
		}
		if (onChanged) onChanged();
	});
}

} // namespace transport
