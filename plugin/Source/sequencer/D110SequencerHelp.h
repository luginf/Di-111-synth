#pragma once

#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "SequencerViewMenu.h"

// The in-app help: one page on how Nonet Sequencer works, then one per view with its mouse and
// keyboard controls. An overlay covering the window rather than a dialog, so it also works on
// Android. Keep the text in step with the views when their controls change.
class D110SequencerHelp : public juce::Component {
public:
	D110SequencerHelp();

	// Opens on the page of the view currently showing.
	void show(seqview::View view);
	void close();

	void paint(juce::Graphics &) override;
	void resized() override;
	bool keyPressed(const juce::KeyPress &) override;

private:
	void selectPage(int page);

	std::vector<std::unique_ptr<juce::TextButton>> tabs;
	juce::TextButton closeButton{"CLOSE"};
	juce::TextEditor text;
	int current = 0;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(D110SequencerHelp)
};
