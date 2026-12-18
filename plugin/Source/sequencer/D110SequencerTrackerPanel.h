#pragma once

#include <array>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "D110SequencerEngine.h"
#include "D110SequencerHost.h"

// Tracker-style view of the sequencer (FastTracker2 / Renoise habits): time runs down in rows
// (one row = one GRID step), tracks sit side by side, each with one or more note columns
// showing "pitch velocity", and everything can be typed. Same engine, same note primitives and
// the same one-undo-checkpoint-per-edit rule as SequencerGridPanel.
//
// The engine stores notes with a start and a length, not tracker columns, so columns are worked
// out on the fly: a note takes the first column that is free when it starts (the column it was
// typed into is remembered for this session). "===" marks the row where a note ends. Notes that
// don't sit on a row (live takes) show on the row they fall in, marked with '>', and editing
// their pitch or velocity leaves their timing alone.
//
// Notes can be typed on the computer keyboard (the same two-row layout as the on-screen
// Keyboard, QWERTY or AZERTY) or played on a MIDI controller / the on-screen keyboard (see
// D110SequencerHost::takeNoteEntries()), chords included.
class D110SequencerTrackerPanel : public juce::Component, private juce::Timer, private juce::ScrollBar::Listener {
public:
	explicit D110SequencerTrackerPanel(D110SequencerHost &);
	~D110SequencerTrackerPanel() override;

	// Same contract as D110SequencerGridPanel::onBarMenuButtonExtra: set, a bar-menu button (☰)
	// appears in the transport row's last column, holding first/last bar plus whatever this
	// appends (the desktop plugin puts the MIDI file / song slot / snapshot actions there).
	std::function<void(juce::PopupMenu &)> onBarMenuButtonExtra;

	void paint(juce::Graphics &) override;
	void resized() override;
	void mouseDown(const juce::MouseEvent &) override;
	void mouseDrag(const juce::MouseEvent &) override;
	void mouseUp(const juce::MouseEvent &) override;
	void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
	bool keyPressed(const juce::KeyPress &) override;
	void visibilityChanged() override;

	// The keys a window may forward here while something else holds the focus: cursor movement,
	// transport and undo. Typed notes are deliberately left out - the on-screen Keyboard plays
	// those itself, and forwarding them too would write each one twice.
	bool navigationKeyPressed(const juce::KeyPress &);

	static constexpr float kRefH = 347.0f;

	// Set by a window that can cover this view (the help): while true, played notes are
	// dropped instead of being written where nobody sees them.
	std::function<bool()> isCovered;

	// The sizes offered (percent), here and in the OPTIONS menu.
	static constexpr std::array<int, 5> kZooms{100, 125, 150, 200, 250};

private:
	void timerCallback() override;
	void scrollBarMoved(juce::ScrollBar *, double newRangeStart) override;

	d110seq::D110SequencerEngine &engine() const;
	using NoteInfo = d110seq::D110SequencerEngine::NoteEventInfo;

	struct Button {
		juce::Rectangle<float> bounds;
		std::function<juce::String()> label;
		std::function<bool()> active;
		std::function<bool()> enabled;
		std::function<void()> onClick;
		std::function<void()> onRightClick;
	};

	// One track's notes laid out into columns, for the rows of the whole song.
	struct Placed {
		NoteInfo info;
		int row = 0;    // row the note starts in
		int endRow = 0; // row its end falls in (the "===" row)
		int lane = 0;
	};
	struct TrackColumns {
		std::vector<Placed> notes;
		int lanes = 1;
	};

	void buildLayout();
	void addButton(juce::Rectangle<float>, std::function<juce::String()> label, std::function<void()> onClick,
	               std::function<bool()> active = {}, std::function<bool()> enabled = {},
	               std::function<void()> onRightClick = {});

	// ---- row <-> time
	double stepBeats() const;
	int rowsPerBar() const;
	double rowStart(int row) const;
	int rowAtBeat(double beat) const;
	int barOfRow(int row) const { return row / rowsPerBar() + 1; } // 1-indexed
	int totalRows() const; // the song plus one empty bar to write into

	// ---- columns
	TrackColumns columnsFor(int track) const;
	void rebuildColumns();
	const Placed *noteStartingAt(const TrackColumns &, int row, int lane) const;
	float laneWidth() const;
	float trackX(int track) const; // left edge in unscrolled coordinates
	float trackWidth(int track) const;
	int visibleRows() const;
	void scrollToCursor();
	void updateScrollBar();

	// ---- cursor
	void moveRow(int delta);
	void setCursorRow(int row, bool followWithTransport);
	void moveColumn(int delta);
	void selectTrack(int track);

	// ---- editing
	void enterNote(int note, int velocity);
	void enterNoteOff();
	void deleteAtCursor();
	void typeVelocityDigit(int digit);
	bool findNote(int track, double start, int note, NoteInfo &out) const;
	std::vector<NoteInfo> allNotes(int track) const;
	void setNoteEnd(int track, double start, int note, double newEnd);
	void afterEdit();
	void audition(int note, int velocity);
	void stopAudition();
	void drainNoteEntries();

	void showGridMenu();
	void showStepMenu();
	void showLengthMenu();
	void showVelocityMenu();
	void toggleRecord();
	void showSizeMenu();
	// Picks up the host's size (this view's controls, OPTIONS, or the settings file).
	void syncZoom();
	void stepZoom(int delta);
	float rowHeight() const;
	float charWidth() const;

	D110SequencerHost &processor;

	// ---- view state (UI only, not persisted)
	int cursorRow = 0;
	int cursorTrack = 0;
	int cursorLane = 0;
	int cursorField = 0; // 0 = note, 1 = velocity
	d110seq::QuantizeGrid gridChoice = d110seq::QuantizeGrid::sixteenth;
	int editStep = 1;  // rows the cursor jumps after an entry
	int lengthRows = 1;
	int defaultVelocity = 100;
	int baseNote = 48; // note of the lowest typing key (Z / W)
	bool editMode = true;
	juce::String velocityTyped;
	std::array<int, d110seq::D110SequencerEngine::kMaxTracks> minLanes;
	// Column a note was typed into, keyed by (track, start tick, pitch).
	std::map<std::tuple<int, long long, int>, int> laneHints;

	std::vector<TrackColumns> columns;
	float zoom = 1.0f;
	int scrollRow = 0; // row shown at the vertical centre
	float scrollX = 0.0f;
	int lastBar = -1;
	int builtTrackCount = 0;
	bool builtWithBarMenu = false;
	void showBarMenu();

	std::set<int> heldEntryNotes; // played notes still down: the cursor moves when all are up
	int chordRow = 0;
	int chordTrack = 0;
	int lanesBeforeChord = 1;
	bool focusPending = true;

	int auditionNote = -1;
	int auditionTrack = 0;
	juce::uint32 auditionOffAt = 0;

	std::vector<Button> buttons;
	juce::Rectangle<float> tempoBounds, barReadoutBounds, hintBounds, headerBounds, rowsBounds;
	juce::ScrollBar vBar{true}, hBar{false};

	int dragFromRow = -1; // cursor row when a drag on the pattern started
	bool tempoDragging = false;
	float tempoDownY = 0.0f;
	double tempoStart = 0.0;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(D110SequencerTrackerPanel)
};
