#include "D110SequencerHelp.h"

#include "../UiTheme.h"

namespace {
struct Page {
	const char *title;
	const char *body;
};

const Page kPages[] = {
{"BASICS", R"(D-110 SEQUENCER - HOW IT WORKS

A D-20 style multitrack MIDI sequencer in a drawer under the keyboard. It plays the D-110
emulator and records what you play on the on-screen keyboard or on a MIDI controller. It is
only in the Standalone app.

TRACKS
9 tracks: Part 1-8 on MIDI channels 2-9, and Rhythm on channel 10 (the D-110 factory
layout). MUTE silences a track, SOLO plays only the soloed ones.

SONGS
4 song slots (the buttons 1-4) hold 4 independent songs.

TRANSPORT
STOP also sends a MIDI panic. PLAY starts from the current bar. REC records into the armed
track, after the PRECOUNT bars. LOOP can repeat the current bar, or the punch-in to
punch-out range (which also limits what gets recorded).

THE FOUR VIEWS
Right-click the panel, then Sequencer, or use the Sequencer view item in the UTILITY tab.
All four edit the same song, so switch whenever you like.
  Classic   one row per track, mouse driven. Recording, files, bar operations.
  Retro     a small LCD and 9 buttons, fully usable from the keyboard.
  Grid      piano roll, one track and one bar at a time.
  Tracker   rows going down in time, tracks side by side, notes typed.

ON-SCREEN KEYBOARD
Click the keys, or right-click it for: PC keyboard input (QWERTY / AZERTY), MIDI channel,
note hold, velocity, size.

QUANTIZE
HARD moves recorded notes onto the grid for good. SOFT keeps the recording as played and
snaps it during playback only. It is in the UTILITY tab, and in the Classic view's menu.

HELP: F1 (or right-click the panel, then Sequencer help). Esc or F1 closes it.
)"},

{"CLASSIC", R"(CLASSIC VIEW

TO RECORD
  1. Arm a track (the round button on its row).
  2. Press REC. Play after the precount.
  3. Press STOP.
The record mode button chooses: overdub (adds), replace (erases only the span you
recorded), or replace to end.

TRACK ROW
  MUTE / SOLO / ARM
  Channel readout (click)     MIDI channel, Program Change ("*" = one is set)
  Right-click on the row      rename, quantize, clear, delete / copy / transpose bars,
                              program / CC change, edit the events of the current bar

TRANSPORT AND BARS
  Right-click STOP            MIDI panic
  Right-click PLAY            play from bar 1
  < >                         previous / next bar (right-click: first / last)
  Drag BAR or BPM up / down   change it
  BAR right-click or the menu button: go to bar, punch in / out, bar operations on all
                              tracks
  Right-click BPM             type a tempo, tap tempo
  Right-click 4/4             time signature
  Right-click METRO           visual / audio, MIDI channel 10, volume, recording only

STEP RECORDING (note by note, no tempo)
  Arm a track, press STEP, then play notes or chords: each is written when released and the
  cursor moves on. STEP 1/x sets the length, DOT dots it, REST leaves a silence, BACK
  removes the last step.

FILES AND SONGS
  LOAD / SAVE                 the current song as a .mid file
  Right-click LOAD / SAVE     all 4 songs (.midiseq)
  Right-click a slot 1-4      copy the current song into it
  NEW                         empty the current song
  UNDO / REDO                 right-click to see what it would do

Right-click above the track rows: extra tracks (then pages 1-9 and 10-16).
On a touch screen, hold instead of right-clicking.
)"},

{"RETRO", R"(RETRO VIEW

Everything is on the LCD, driven by 9 buttons: STOP, PLAY, REC, four arrows, ENTER, BACK.

KEYS (click the view first)
  Arrows                      move
  Return                      ENTER
  Backspace                   BACK
  8 2 4 6                     up, down, left, right (digit row, can be changed)
  9 / 7                       ENTER / BACK
Change them in OPTIONS > KEY BINDINGS, inside the LCD menu.

MOVING AROUND
  Up / Down                   choose a line
  Left / Right                choose the action shown on that line, or change its value
  ENTER                       run it, or open the sub-menu
  BACK                        go back. While playing or recording, it stops first.

Track lines offer REC, STEP, PLAY, SOLO, MUTE, COPY, CLEAR, UNDO, REDO and MORE (rename,
channel, quantize, program change, bar operations, event list).

STOP twice goes back to the starting point (PRECOUNT/LOOP > STARTING POINT).

OPTIONS also holds FILE, LCD LINES (2 or 4) and UNDO / REDO lists.
)"},

{"GRID", R"(GRID VIEW (PIANO ROLL)

One track, one bar. Pitches go up the side, steps across, velocities underneath.

TRACK AND BAR
  1-8, R                      choose the track
  < >  and BAR                move between bars. LOOP: BAR repeats the one on screen.
  REC                         records into the chosen track

MOUSE
  Click an empty cell         add a note (drag right to make it longer)
  Click a note                remove it
  Drag a note                 move it
  Drag its right edge         resize it
  Right-click                 delete
  Middle button               move / resize ignoring the grid
  Velocity lane               drag a stick up or down
  Piano keys                  click to hear, drag to scroll
  Wheel                       scroll the pitches
  Ctrl + wheel                row height (also the ROW button)

GRID sets the step (OFF = free position), LEN the length of a new note, VEL its velocity.
)"},

{"TRACKER", R"(TRACKER VIEW

Time runs down, one row per step (GRID). Tracks sit side by side, each with one or more
columns of "note velocity". Click a cell to put the cursor there.

READING A COLUMN
  C-4 100                     a note and its velocity
  |                           still sounding
  ===                         the note ends here
  >                           the note is not exactly on the row (played live)

TYPING NOTES (QWERTY / AZERTY: the on-screen keyboard's layout setting)
  Bottom row Z S X D C ...    one octave   (AZERTY: W S X D C ...)
  Top row Q 2 W 3 E ...       the octave above   (AZERTY: A, e-acute, Z, " ...)
  1  or  &  (also =)          note off: end the column's previous note here
  Delete                      erase the note
  Backspace                   go back one step and erase
  Insert                      add a note column to the track
  0-9 on the velocity side    type a velocity (1-127)
Notes can also be played on a MIDI controller or the on-screen keyboard; keys held
together make a chord on one row.

MOVING
  Arrows                      row / field / column / track
  Page Up / Down              one bar
  Home / End                  start / end of the bar
  Tab, Shift + Tab            next / previous track
  Space                       play / stop
  Esc                         edit on / off (off: keys only make sound)

SETTINGS
  Ctrl + Up / Down            octave (also the OCT button)
  Ctrl + Left / Right         edit step: rows the cursor jumps after a note (STEP)
  Ctrl + wheel, Ctrl + / -    bigger or smaller tracker (also SIZE)
  Ctrl + Z, Ctrl + Y          undo, redo

  LEN                         length of a new note, in rows
  VEL                         velocity of a typed note
  +COL / -COL                 add or remove a note column

HEADERS
  Click a name to choose the track; M mutes it, S solos it.

MOUSE
  Right-click a note          delete it
  Wheel or drag               scroll; Shift + wheel scrolls sideways

At most 8 simultaneous notes per track are shown here.
)"},
};
constexpr int kNumPages = int(sizeof(kPages) / sizeof(kPages[0]));
} // namespace

D110SequencerHelp::D110SequencerHelp() {
	setWantsKeyboardFocus(true);
	for (int i = 0; i < kNumPages; ++i) {
		auto tab = std::make_unique<juce::TextButton>(kPages[i].title);
		tab->setWantsKeyboardFocus(false);
		tab->onClick = [this, i] { selectPage(i); };
		addAndMakeVisible(*tab);
		tabs.push_back(std::move(tab));
	}
	closeButton.setWantsKeyboardFocus(false);
	closeButton.onClick = [this] { close(); };
	addAndMakeVisible(closeButton);
	text.setMultiLine(true);
	text.setReadOnly(true);
	text.setCaretVisible(false);
	text.setScrollbarsShown(true);
	text.onEscapeKey = [this] { close(); };
	addAndMakeVisible(text);
}

void D110SequencerHelp::show(seqview::View view) {
	// Page 0 is the basics, then one per view in the order of the Sequencer menu.
	selectPage(1 + static_cast<int>(view));
	setVisible(true);
	toFront(false);
	grabKeyboardFocus();
}

void D110SequencerHelp::close() { setVisible(false); }

void D110SequencerHelp::selectPage(int page) {
	current = juce::jlimit(0, kNumPages - 1, page);
	const auto &pal = d110ui::palette(); // read here: the theme can change while the app runs
	for (int i = 0; i < int(tabs.size()); ++i) {
		const bool on = i == current;
		tabs[size_t(i)]->setColour(juce::TextButton::buttonColourId, on ? pal.seqActiveFill : pal.seqInactiveFill);
		tabs[size_t(i)]->setColour(juce::TextButton::textColourOffId, on ? pal.seqActiveText : pal.seqInactiveText);
	}
	closeButton.setColour(juce::TextButton::buttonColourId, pal.seqInactiveFill);
	closeButton.setColour(juce::TextButton::textColourOffId, pal.seqInactiveText);
	text.setColour(juce::TextEditor::backgroundColourId, pal.box);
	text.setColour(juce::TextEditor::textColourId, pal.label);
	text.setColour(juce::TextEditor::outlineColourId, pal.boxBorder);
	// Monospaced: the pages are laid out in columns.
	text.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
	text.clear();
	text.setText(kPages[current].body, false);
	text.setCaretPosition(0);
	repaint();
}

void D110SequencerHelp::paint(juce::Graphics &g) { g.fillAll(d110ui::palette().panelBg); }

void D110SequencerHelp::resized() {
	auto area = getLocalBounds().reduced(8);
	auto bar = area.removeFromTop(30);
	closeButton.setBounds(bar.removeFromRight(80));
	bar.removeFromRight(12);
	const int w = juce::jmin(110, bar.getWidth() / kNumPages);
	for (auto &tab : tabs) tab->setBounds(bar.removeFromLeft(w).withTrimmedRight(4));
	area.removeFromTop(8);
	text.setBounds(area);
}

// Everything is swallowed, so no key reaches the view hidden underneath.
bool D110SequencerHelp::keyPressed(const juce::KeyPress &key) {
	if (key.isKeyCode(juce::KeyPress::escapeKey) || key.isKeyCode(juce::KeyPress::F1Key)) close();
	else if (key.isKeyCode(juce::KeyPress::leftKey)) selectPage(current - 1);
	else if (key.isKeyCode(juce::KeyPress::rightKey)) selectPage(current + 1);
	return true;
}
