#include "D110SequencerTrackerPanel.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "../D110Keyboard.h"
#include "../UiTheme.h"
#include "SequencerTransportMenu.h"
#include "D110TransportMenus.h"

using d110seq::QuantizeGrid;
using d110seq::D110SequencerEngine;

namespace {
constexpr float kRowH = 15.0f;
constexpr float kRowNumW = 52.0f;
constexpr float kHeaderH = 30.0f;
constexpr float kBarThickness = 10.0f;
constexpr float kPad = 4.0f;
constexpr float kBtnRowH = 24.0f;
constexpr float kCharW = 7.2f; // monospaced cell font
constexpr int kMaxLanes = 8;
constexpr double kEps = 1.0e-6;

struct GridDef {
	QuantizeGrid grid;
	const char *label;
	double beats;
};
const GridDef kGridDefs[] = {
	{QuantizeGrid::quarter, "1/4", 1.0},
	{QuantizeGrid::eighth, "1/8", 0.5},
	{QuantizeGrid::eighthTriplet, "1/8T", 1.0 / 3.0},
	{QuantizeGrid::sixteenth, "1/16", 0.25},
	{QuantizeGrid::sixteenthTriplet, "1/16T", 1.0 / 6.0},
	{QuantizeGrid::thirtySecond, "1/32", 0.125},
};

const GridDef &gridDef(QuantizeGrid g) {
	for (const auto &d : kGridDefs)
		if (d.grid == g) return d;
	return kGridDefs[3];
}

long long tickOf(double beat) { return static_cast<long long>(std::llround(beat * 960.0)); }

// "C-4", "C#4": always three characters, middle C (60) being octave 4 as in the grid view.
juce::String noteText(int note) {
	static const char *const names[] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
	return juce::String(names[note % 12]) + juce::String(note / 12 - 1);
}

juce::String trackTitle(const D110SequencerEngine &eng, int t) {
	const auto custom = eng.getTrackName(t);
	if (custom.isNotEmpty()) return custom;
	if (t == D110SequencerEngine::kRhythmTrack) return "RHYTHM";
	if (t < D110SequencerEngine::kNumTracks) return "PART " + juce::String(t + 1);
	return "TRACK " + juce::String(t + 1);
}

void paintButton(juce::Graphics &g, juce::Rectangle<float> b, const juce::String &label, bool active, bool enabled) {
	const auto &pal = d110ui::palette();
	auto fill = active ? pal.seqActiveFill : pal.seqInactiveFill;
	auto text = active ? pal.seqActiveText : pal.seqInactiveText;
	if (!enabled) {
		fill = fill.withAlpha(0.35f);
		text = text.withAlpha(0.35f);
	}
	g.setColour(fill);
	g.fillRect(b.reduced(2.0f));
	g.setColour(text);
	float size = juce::jlimit(8.0f, 13.0f, b.getHeight() * 0.5f);
	const float avail = b.getWidth() - 8.0f;
	const float wide = float(juce::GlyphArrangement::getStringWidthInt(juce::Font(juce::FontOptions(size)), label));
	if (wide > avail && avail > 0.0f) size = juce::jmax(6.5f, size * avail / wide);
	g.setFont(juce::FontOptions(size));
	g.drawText(label, b, juce::Justification::centred);
}

// Value of a digit key, including the unshifted top row of an AZERTY keyboard and the keypad.
int digitOf(const juce::KeyPress &key) {
	const int code = key.getKeyCode();
	if (code >= juce::KeyPress::numberPad0 && code <= juce::KeyPress::numberPad9)
		return code - juce::KeyPress::numberPad0;
	const juce::juce_wchar c = key.getTextCharacter();
	if (c >= '0' && c <= '9') return int(c - '0');
	static const juce::juce_wchar azerty[] = {0x00E0, '&', 0x00E9, '"', '\'', '(', '-', 0x00E8, '_', 0x00E7};
	for (int i = 0; i < 10; ++i)
		if (c == azerty[i]) return i;
	return -1;
}
} // namespace

D110SequencerTrackerPanel::D110SequencerTrackerPanel(D110SequencerHost &p) : processor(p) {
	minLanes.fill(1);
	setWantsKeyboardFocus(true);
	for (auto *bar : {&vBar, &hBar}) {
		addAndMakeVisible(*bar);
		bar->setAutoHide(false);
		bar->setWantsKeyboardFocus(false);
		bar->addListener(this);
	}
	startTimerHz(30);
}

D110SequencerTrackerPanel::~D110SequencerTrackerPanel() {
	stopAudition();
	vBar.removeListener(this);
	hBar.removeListener(this);
}

D110SequencerEngine &D110SequencerTrackerPanel::engine() const { return processor.getSequencer(); }

// ---------------------------------------------------------------- rows

double D110SequencerTrackerPanel::stepBeats() const { return gridDef(gridChoice).beats; }

int D110SequencerTrackerPanel::rowsPerBar() const {
	return juce::jmax(1, int(std::ceil(engine().barLengthBeats() / stepBeats() - kEps)));
}

// Rows restart on every bar line, so a bar length that isn't a whole number of steps (7/8 on a
// 1/4 grid) gets one short last row instead of drifting.
double D110SequencerTrackerPanel::rowStart(int row) const {
	const int perBar = rowsPerBar();
	return double(row / perBar) * engine().barLengthBeats() + double(row % perBar) * stepBeats();
}

int D110SequencerTrackerPanel::rowAtBeat(double beat) const {
	const double barLen = engine().barLengthBeats();
	const int perBar = rowsPerBar();
	const int bar = juce::jmax(0, int(std::floor(beat / barLen + kEps)));
	const int step = int(std::floor((beat - double(bar) * barLen) / stepBeats() + 1.0e-4));
	return bar * perBar + juce::jlimit(0, perBar - 1, step);
}

int D110SequencerTrackerPanel::totalRows() const {
	return juce::jmax(engine().getBarCount() + 1, engine().getCurrentBar()) * rowsPerBar();
}

// ---------------------------------------------------------------- columns

std::vector<D110SequencerTrackerPanel::NoteInfo> D110SequencerTrackerPanel::allNotes(int track) const {
	return engine().eventsInBarRange(track, 1, engine().getBarCount() + 1);
}

D110SequencerTrackerPanel::TrackColumns D110SequencerTrackerPanel::columnsFor(int track) const {
	TrackColumns out;
	auto notes = allNotes(track);
	// Chords read low to high, left to right.
	std::stable_sort(notes.begin(), notes.end(), [](const NoteInfo &a, const NoteInfo &b) {
		if (tickOf(a.startBeat) != tickOf(b.startBeat)) return a.startBeat < b.startBeat;
		return a.note < b.note;
	});
	std::array<double, kMaxLanes> busyUntil;
	std::array<int, kMaxLanes> lastRow;
	busyUntil.fill(0.0);
	lastRow.fill(-1);
	int used = 1;
	for (const auto &n : notes) {
		const double end = n.startBeat + (n.durationBeats > 0.0 ? n.durationBeats : stepBeats());
		Placed placed;
		placed.info = n;
		placed.row = rowAtBeat(n.startBeat);
		placed.endRow = juce::jmax(placed.row + 1, rowAtBeat(end));
		auto isFree = [&](int lane) { return busyUntil[size_t(lane)] <= n.startBeat + kEps && lastRow[size_t(lane)] < placed.row; };
		int lane = -1;
		const auto hint = laneHints.find({track, tickOf(n.startBeat), n.note});
		if (hint != laneHints.end() && isFree(hint->second)) lane = hint->second;
		for (int l = 0; lane < 0 && l < kMaxLanes; ++l)
			if (isFree(l)) lane = l;
		if (lane < 0) continue; // more than kMaxLanes at once: the grid view still shows them
		busyUntil[size_t(lane)] = end;
		lastRow[size_t(lane)] = placed.row;
		placed.lane = lane;
		used = juce::jmax(used, lane + 1);
		out.notes.push_back(placed);
	}
	out.lanes = juce::jlimit(1, kMaxLanes, juce::jmax(used, minLanes[size_t(track)]));
	return out;
}

void D110SequencerTrackerPanel::rebuildColumns() {
	columns.clear();
	for (int t = 0; t < engine().activeTrackCount(); ++t) columns.push_back(columnsFor(t));
	cursorTrack = juce::jlimit(0, int(columns.size()) - 1, cursorTrack);
	cursorLane = juce::jlimit(0, columns[size_t(cursorTrack)].lanes - 1, cursorLane);
}

const D110SequencerTrackerPanel::Placed *D110SequencerTrackerPanel::noteStartingAt(const TrackColumns &c, int row,
                                                                            int lane) const {
	for (const auto &p : c.notes)
		if (p.row == row && p.lane == lane) return &p;
	return nullptr;
}

float D110SequencerTrackerPanel::rowHeight() const { return std::round(kRowH * zoom); }

float D110SequencerTrackerPanel::charWidth() const { return kCharW * zoom; }

void D110SequencerTrackerPanel::syncZoom() {
	const float wanted = float(processor.getTrackerZoom()) / 100.0f;
	if (juce::exactlyEqual(wanted, zoom)) return;
	zoom = wanted;
	if (getWidth() <= 0) return;
	buildLayout();
	rebuildColumns();
	scrollToCursor();
}

void D110SequencerTrackerPanel::stepZoom(int delta) {
	int index = 0;
	for (int i = 0; i < int(kZooms.size()); ++i)
		if (kZooms[size_t(i)] <= processor.getTrackerZoom()) index = i;
	processor.setTrackerZoom(kZooms[size_t(juce::jlimit(0, int(kZooms.size()) - 1, index + delta))]);
	syncZoom();
}

float D110SequencerTrackerPanel::laneWidth() const { return charWidth() * 7.0f + 8.0f * zoom; }

float D110SequencerTrackerPanel::trackWidth(int track) const {
	return float(columns[size_t(track)].lanes) * laneWidth() + 6.0f;
}

float D110SequencerTrackerPanel::trackX(int track) const {
	float x = 0.0f;
	for (int t = 0; t < track; ++t) x += trackWidth(t);
	return x;
}

int D110SequencerTrackerPanel::visibleRows() const { return juce::jmax(1, int(rowsBounds.getHeight() / rowHeight())); }

void D110SequencerTrackerPanel::updateScrollBar() {
	if (columns.empty()) return;
	vBar.setRangeLimits(0.0, double(totalRows() + visibleRows()), juce::dontSendNotification);
	vBar.setCurrentRange(double(scrollRow), double(visibleRows()), juce::dontSendNotification);
	const float width = trackX(int(columns.size()));
	scrollX = juce::jlimit(0.0f, juce::jmax(0.0f, width - rowsBounds.getWidth() + kRowNumW * zoom), scrollX);
	hBar.setRangeLimits(0.0, double(juce::jmax(width, rowsBounds.getWidth() - kRowNumW * zoom)), juce::dontSendNotification);
	hBar.setCurrentRange(double(scrollX), double(rowsBounds.getWidth() - kRowNumW * zoom), juce::dontSendNotification);
}

// The cursor row stays in the middle (tracker habit); sideways, only as much as needed.
void D110SequencerTrackerPanel::scrollToCursor() {
	if (columns.empty()) return;
	scrollRow = cursorRow;
	const float left = trackX(cursorTrack) + float(cursorLane) * laneWidth();
	const float view = rowsBounds.getWidth() - kRowNumW * zoom;
	if (left < scrollX) scrollX = left;
	else if (left + laneWidth() > scrollX + view) scrollX = left + laneWidth() - view;
	updateScrollBar();
	repaint();
}

void D110SequencerTrackerPanel::scrollBarMoved(juce::ScrollBar *bar, double newRangeStart) {
	if (bar == &hBar) scrollX = float(newRangeStart);
	else scrollRow = juce::roundToInt(newRangeStart);
	repaint();
}

// ---------------------------------------------------------------- layout

void D110SequencerTrackerPanel::addButton(juce::Rectangle<float> bounds, std::function<juce::String()> label,
                                      std::function<void()> onClick, std::function<bool()> active,
                                      std::function<bool()> enabled, std::function<void()> onRightClick) {
	Button b;
	b.bounds = bounds;
	b.label = std::move(label);
	b.onClick = std::move(onClick);
	b.active = std::move(active);
	b.enabled = std::move(enabled);
	b.onRightClick = std::move(onRightClick);
	buttons.push_back(std::move(b));
}

void D110SequencerTrackerPanel::showBarMenu() {
	juce::PopupMenu m;
	m.addItem("First bar", [this] { engine().gotoBar(1); repaint(); });
	m.addItem("Last bar", [this] { engine().gotoBar(engine().getBarCount()); repaint(); });
	if (onBarMenuButtonExtra) {
		m.addSeparator();
		onBarMenuButtonExtra(m);
	}
	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition());
}

void D110SequencerTrackerPanel::toggleRecord() {
	auto &e = engine();
	if (e.isRecording()) { e.stopRecording(); return; }
	e.armTrack(cursorTrack);
	processor.onTrackArmed(cursorTrack);
	e.startRecording();
}

void D110SequencerTrackerPanel::buildLayout() {
	buttons.clear();
	builtTrackCount = engine().activeTrackCount();

	// ---- row 1: the transport, at the same columns as the other views
	auto full = getLocalBounds().toFloat();
	auto transportRow = full.removeFromTop(juce::jmin(40.0f, full.getHeight() * 0.22f));
	const float tw = transportRow.getWidth();
	auto colT = [&](float frac, float widthFrac) {
		return juce::Rectangle<float>(transportRow.getX() + tw * frac, transportRow.getY(), tw * widthFrac - 4.0f,
		                              transportRow.getHeight());
	};
	addButton(colT(0.000f, 0.060f), [] { return juce::String("STOP"); },
	          [this] { engine().stop(); processor.midiPanic(); }, [this] { return !engine().isPlaying(); }, {},
	          [this] { d110seq::showTransportMenu(processor); });
	addButton(colT(0.060f, 0.060f), [] { return juce::String("PLAY"); }, [this] { engine().play(); },
	          [this] { return engine().isPlaying() && !engine().isRecording(); }, {},
	          [this] { d110seq::showTransportMenu(processor, [this] { engine().gotoBar(1); engine().play(); repaint(); }); });
	addButton(colT(0.120f, 0.060f), [] { return juce::String("REC"); }, [this] { toggleRecord(); },
	          [this] { return engine().isRecording(); });
	tempoBounds = colT(0.185f, 0.100f);
	addButton(colT(0.288f, 0.064f),
	          [this] {
		          return juce::String(engine().getTimeSigNumerator()) + "/" + juce::String(engine().getTimeSigDenominator());
	          },
	          [this] { transport::cycleTimeSignature(engine()); }, {}, {},
	          [this] { transport::showTimeSignatureMenu(engine(), *this, [this] { repaint(); }); });
	addButton(colT(0.360f, 0.120f), [] { return juce::String("METRO"); },
	          [this] { engine().setMetronomeEnabled(!engine().getMetronomeEnabled()); },
	          [this] { return engine().getMetronomeEnabled(); }, {},
	          [this] { transport::showMetronomeModeMenu(engine(), *this, [this] { repaint(); }); });
	addButton(colT(0.485f, 0.130f),
	          [this] {
		          const int bars = engine().getPrecountBars();
		          return bars == 0 ? juce::String("PRECOUNT OFF") : "PRECOUNT " + juce::String(bars);
	          },
	          [this] { engine().setPrecountBars((engine().getPrecountBars() + 1) % 3); },
	          [this] { return engine().getPrecountBars() > 0; });
	addButton(colT(0.620f, 0.090f),
	          [this] {
		          switch (engine().getLoopMode()) {
			          case d110seq::LoopMode::off: return juce::String("LOOP OFF");
			          case d110seq::LoopMode::bar: return juce::String("LOOP: BAR");
			          case d110seq::LoopMode::punch: return juce::String("LOOP: PUNCH");
		          }
		          return juce::String();
	          },
	          [this] {
		          auto &e = engine();
		          switch (e.getLoopMode()) {
			          case d110seq::LoopMode::off: e.setLoopMode(d110seq::LoopMode::bar); break;
			          case d110seq::LoopMode::bar: e.setLoopMode(d110seq::LoopMode::punch); break;
			          case d110seq::LoopMode::punch: e.setLoopMode(d110seq::LoopMode::off); break;
		          }
	          },
	          [this] { return engine().getLoopMode() != d110seq::LoopMode::off; });
	addButton(colT(0.715f, 0.045f), [] { return juce::String("<"); },
	          [this] { engine().gotoBar(juce::jmax(1, engine().getCurrentBar() - 1)); }, {}, {},
	          [this] { engine().gotoBar(1); });
	barReadoutBounds = colT(0.763f, 0.148f);
	addButton(colT(0.915f, 0.040f), [] { return juce::String(">"); },
	          [this] {
		          auto &e = engine();
		          e.gotoBar(juce::jmin(e.getBarCount() + 1, e.getCurrentBar() + 1));
	          },
	          {}, {}, [this] { engine().gotoBar(engine().getBarCount()); });
	builtWithBarMenu = bool(onBarMenuButtonExtra);
	if (builtWithBarMenu)
		addButton(colT(0.958f, 0.042f), [] { return juce::String::fromUTF8("\xe2\x98\xb0"); }, // U+2630
		          [this] { showBarMenu(); });

	auto area = full.reduced(kPad, 2.0f);
	auto row2 = area.removeFromTop(kBtnRowH);
	auto row3 = area.removeFromTop(kBtnRowH);
	area.removeFromTop(2.0f);

	auto col = [](juce::Rectangle<float> row, float frac, float widthFrac) {
		return juce::Rectangle<float>(row.getX() + row.getWidth() * frac, row.getY(), row.getWidth() * widthFrac - 3.0f,
		                              row.getHeight());
	};

	// ---- row 2: how typing behaves
	addButton(col(row2, 0.000f, 0.100f), [this] { return "GRID " + juce::String(gridDef(gridChoice).label); },
	          [this] { showGridMenu(); });
	addButton(col(row2, 0.100f, 0.090f), [this] { return "STEP " + juce::String(editStep); },
	          [this] { showStepMenu(); });
	addButton(col(row2, 0.190f, 0.090f), [this] { return "LEN " + juce::String(lengthRows); },
	          [this] { showLengthMenu(); });
	addButton(col(row2, 0.280f, 0.095f), [this] { return "VEL " + juce::String(defaultVelocity); },
	          [this] { showVelocityMenu(); });
	// OCT: click goes up, right-click (or hold) down, wrapping around.
	addButton(col(row2, 0.375f, 0.095f), [this] { return "OCT " + juce::String(baseNote / 12 - 1); },
	          [this] { baseNote = baseNote >= 84 ? 12 : baseNote + 12; }, {}, {},
	          [this] { baseNote = baseNote <= 12 ? 84 : baseNote - 12; });
	addButton(col(row2, 0.470f, 0.090f), [] { return juce::String("EDIT"); }, [this] { editMode = !editMode; },
	          [this] { return editMode; });
	addButton(col(row2, 0.560f, 0.080f), [] { return juce::String("OFF"); }, [this] { enterNoteOff(); }, {},
	          [this] { return editMode; });
	addButton(col(row2, 0.640f, 0.080f), [] { return juce::String("DEL"); }, [this] { deleteAtCursor(); }, {},
	          [this] { return editMode; });
	addButton(col(row2, 0.720f, 0.070f), [] { return juce::String("-COL"); },
	          [this] {
		          if (columns.empty()) return;
		          auto &m = minLanes[size_t(cursorTrack)];
		          m = juce::jmax(1, columns[size_t(cursorTrack)].lanes - 1);
		          rebuildColumns();
		          scrollToCursor();
	          });
	addButton(col(row2, 0.790f, 0.070f), [] { return juce::String("+COL"); },
	          [this] {
		          if (columns.empty()) return;
		          minLanes[size_t(cursorTrack)] = juce::jmin(kMaxLanes, columns[size_t(cursorTrack)].lanes + 1);
		          rebuildColumns();
		          scrollToCursor();
	          });
	addButton(col(row2, 0.860f, 0.070f), [] { return juce::String("UNDO"); },
	          [this] { engine().undo(); afterEdit(); }, {}, [this] { return engine().canUndo(); });
	addButton(col(row2, 0.930f, 0.070f), [] { return juce::String("REDO"); },
	          [this] { engine().redo(); afterEdit(); }, {}, [this] { return engine().canRedo(); });

	// ---- row 3: song slots, the tracker's size and a pointer to the help
	for (int slot = 0; slot < D110SequencerEngine::kNumSongSlots; ++slot)
		addButton(col(row3, float(slot) * 0.045f, 0.045f), [slot] { return juce::String(slot + 1); },
		          [this, slot] { stopAudition(); engine().selectSongSlot(slot); afterEdit(); },
		          [this, slot] { return engine().getCurrentSongSlot() == slot; });
	addButton(col(row3, 0.195f, 0.115f), [this] { return "SIZE " + juce::String(processor.getTrackerZoom()) + "%"; },
	          [this] { showSizeMenu(); });
	hintBounds = col(row3, 0.320f, 0.680f);

	// ---- the pattern
	auto hArea = area.removeFromBottom(kBarThickness);
	auto vArea = area.removeFromRight(kBarThickness);
	headerBounds = area.removeFromTop(std::round(kHeaderH * zoom));
	rowsBounds = area;
	vBar.setBounds(vArea.withTrimmedTop(headerBounds.getHeight()).toNearestInt());
	hBar.setBounds(hArea.withTrimmedLeft(kRowNumW * zoom).withTrimmedRight(kBarThickness).toNearestInt());
}

void D110SequencerTrackerPanel::resized() {
	zoom = float(processor.getTrackerZoom()) / 100.0f;
	buildLayout();
	rebuildColumns();
	scrollToCursor();
}

void D110SequencerTrackerPanel::visibilityChanged() {
	if (!isVisible()) {
		stopAudition();
		heldEntryNotes.clear();
		return;
	}
	processor.takeNoteEntries(); // whatever was played while another view was up
	lastBar = -1;
	focusPending = true;
}

// ---------------------------------------------------------------- cursor

void D110SequencerTrackerPanel::setCursorRow(int row, bool followWithTransport) {
	auto &eng = engine();
	// One bar past the last one is reachable, and typing there extends the song.
	const int last = (eng.getBarCount() + 1) * rowsPerBar() - 1;
	cursorRow = juce::jlimit(0, juce::jmax(0, juce::jmax(last, cursorRow)), row);
	velocityTyped.clear();
	// The bar under the cursor is the engine's current bar, so PLAY and LOOP: BAR act on it.
	if (followWithTransport && !eng.isPlaying()) {
		const int bar = barOfRow(cursorRow);
		if (bar != eng.getCurrentBar()) eng.gotoBar(bar);
		lastBar = eng.getCurrentBar();
	}
	scrollToCursor();
}

void D110SequencerTrackerPanel::moveRow(int delta) {
	if (engine().isPlaying()) return; // the playhead owns the cursor
	setCursorRow(cursorRow + delta, true);
}

// Left/right walks note -> velocity -> next column -> next track.
void D110SequencerTrackerPanel::moveColumn(int delta) {
	if (columns.empty()) return;
	cursorField += delta;
	if (cursorField > 1) {
		cursorField = 0;
		if (++cursorLane >= columns[size_t(cursorTrack)].lanes) {
			if (cursorTrack + 1 >= int(columns.size())) { --cursorLane; cursorField = 1; }
			else { selectTrack(cursorTrack + 1); cursorLane = 0; }
		}
	} else if (cursorField < 0) {
		cursorField = 1;
		if (--cursorLane < 0) {
			if (cursorTrack == 0) { cursorLane = 0; cursorField = 0; }
			else { selectTrack(cursorTrack - 1); cursorLane = columns[size_t(cursorTrack)].lanes - 1; }
		}
	}
	velocityTyped.clear();
	scrollToCursor();
}

void D110SequencerTrackerPanel::selectTrack(int track) {
	const int next = juce::jlimit(0, engine().activeTrackCount() - 1, track);
	if (next == cursorTrack) return;
	stopAudition();
	cursorTrack = next;
	cursorLane = 0;
	velocityTyped.clear();
	// So a controller or the on-screen keyboard sounds on the track being written.
	if (editMode) processor.onTrackArmed(cursorTrack);
}

// ---------------------------------------------------------------- audition

void D110SequencerTrackerPanel::audition(int note, int velocity) {
	stopAudition();
	auditionNote = juce::jlimit(0, 127, note);
	auditionTrack = cursorTrack;
	auditionOffAt = juce::Time::getMillisecondCounter() + 250;
	processor.auditionTrackNote(auditionTrack, auditionNote, juce::jlimit(1, 127, velocity), true);
}

void D110SequencerTrackerPanel::stopAudition() {
	if (auditionNote < 0) return;
	processor.auditionTrackNote(auditionTrack, auditionNote, 0, false);
	auditionNote = -1;
}

// ---------------------------------------------------------------- editing

bool D110SequencerTrackerPanel::findNote(int track, double start, int note, NoteInfo &out) const {
	for (const auto &n : allNotes(track))
		if (n.note == note && tickOf(n.startBeat) == tickOf(start)) {
			out = n;
			return true;
		}
	return false;
}

// Looked up afresh by (start, pitch): event indices move with every edit.
void D110SequencerTrackerPanel::setNoteEnd(int track, double start, int note, double newEnd) {
	NoteInfo n;
	if (findNote(track, start, note, n)) engine().updateNoteEvent(track, n.index, n.startBeat, newEnd, n.note, n.velocity);
}

void D110SequencerTrackerPanel::afterEdit() {
	rebuildColumns();
	updateScrollBar();
	repaint();
}

// Writes `note` into the cursor's cell. An existing note there changes pitch and velocity and
// keeps its timing. A new one lasts LEN rows, and cuts whatever was still sounding in its
// column or on its own pitch (same-pitch overlaps would cut each other on playback anyway).
void D110SequencerTrackerPanel::enterNote(int note, int velocity) {
	if (columns.empty() || note < 0 || note > 127) return;
	auto &eng = engine();
	const auto &column = columns[size_t(cursorTrack)];
	const Placed *existing = noteStartingAt(column, cursorRow, cursorLane);
	const double start = existing != nullptr ? existing->info.startBeat : rowStart(cursorRow);
	const int oldNote = existing != nullptr ? existing->info.note : -1;

	double end = existing != nullptr ? start + (existing->info.durationBeats > 0.0 ? existing->info.durationBeats : stepBeats())
	                                 : rowStart(cursorRow + lengthRows);

	struct Cut { double start; int note; };
	std::vector<Cut> cuts;
	for (const auto &n : allNotes(cursorTrack)) {
		if (n.note != note || (oldNote == n.note && tickOf(n.startBeat) == tickOf(start))) continue;
		if (std::abs(n.startBeat - start) < kEps) return; // that pitch already starts here
		if (n.startBeat < start && n.startBeat + n.durationBeats > start + kEps) cuts.push_back({n.startBeat, n.note});
		if (n.startBeat > start) end = juce::jmin(end, n.startBeat);
	}
	if (existing == nullptr)
		for (const auto &p : column.notes)
			if (p.lane == cursorLane && p.info.startBeat < start && p.info.startBeat + p.info.durationBeats > start + kEps
			    && p.info.note != note)
				cuts.push_back({p.info.startBeat, p.info.note});
	if (end <= start + kEps) return;

	const bool replacing = existing != nullptr;
	eng.pushUndoSnapshot("Tracker: note");
	// Cut first, write second: same-pitch notes overlapping, even briefly, would get their
	// note-offs paired wrongly.
	for (const auto &c : cuts) setNoteEnd(cursorTrack, c.start, c.note, start);
	NoteInfo old;
	if (!replacing) eng.addNote(cursorTrack, start, end, note, velocity);
	else if (findNote(cursorTrack, start, oldNote, old))
		eng.updateNoteEvent(cursorTrack, old.index, start, end, note, velocity);
	laneHints[{cursorTrack, tickOf(start), note}] = cursorLane;
	afterEdit();
}

// "===" here: the column's previous note now ends at this row (shorter or longer).
void D110SequencerTrackerPanel::enterNoteOff() {
	if (!editMode || columns.empty()) return;
	const double at = rowStart(cursorRow);
	const Placed *previous = nullptr;
	for (const auto &p : columns[size_t(cursorTrack)].notes)
		if (p.lane == cursorLane && p.row < cursorRow) previous = &p;
	if (previous == nullptr) return;
	const double start = previous->info.startBeat;
	const int note = previous->info.note;
	for (const auto &n : allNotes(cursorTrack))
		if (n.note == note && n.startBeat > start + kEps && n.startBeat < at - kEps) return; // would overlap it
	engine().pushUndoSnapshot("Tracker: note off");
	setNoteEnd(cursorTrack, start, note, at);
	afterEdit();
	moveRow(editStep);
}

void D110SequencerTrackerPanel::deleteAtCursor() {
	if (!editMode || columns.empty()) return;
	if (const Placed *p = noteStartingAt(columns[size_t(cursorTrack)], cursorRow, cursorLane)) {
		engine().pushUndoSnapshot("Tracker: delete note");
		engine().deleteNoteEvent(cursorTrack, p->info.index);
		afterEdit();
	}
	moveRow(editStep);
}

// Decimal velocity, up to three digits, applied as it's typed.
void D110SequencerTrackerPanel::typeVelocityDigit(int digit) {
	if (columns.empty()) return;
	const Placed *p = noteStartingAt(columns[size_t(cursorTrack)], cursorRow, cursorLane);
	if (p == nullptr) return;
	const auto info = p->info;
	if (velocityTyped.isEmpty()) engine().pushUndoSnapshot("Tracker: velocity");
	velocityTyped += juce::String(digit);
	const int velocity = juce::jlimit(1, 127, velocityTyped.getIntValue());
	const double end = info.startBeat + (info.durationBeats > 0.0 ? info.durationBeats : stepBeats());
	engine().updateNoteEvent(cursorTrack, info.index, info.startBeat, end, info.note, velocity);
	const bool full = velocityTyped.length() >= 3;
	afterEdit();
	if (full) moveRow(editStep);
}

// Notes played on a controller or the on-screen keyboard. Those held together form a chord on
// one row, side by side, and the cursor moves on once they're all released.
void D110SequencerTrackerPanel::drainNoteEntries() {
	const auto entries = processor.takeNoteEntries();
	auto &eng = engine();
	if ((isCovered && isCovered()) || !editMode || eng.isRecording() || eng.isStepRecording() || columns.empty()) {
		heldEntryNotes.clear();
		return;
	}
	if (!entries.empty()) rebuildColumns(); // fresh note indices
	for (const auto &e : entries) {
		if (e.velocity > 0) {
			if (heldEntryNotes.count(e.note) != 0) continue; // e.g. the same key sent on 16 channels
			if (heldEntryNotes.empty()) {
				chordRow = cursorRow;
				lanesBeforeChord = minLanes[size_t(cursorTrack)];
				chordTrack = cursorTrack;
			}
			else if (cursorRow == chordRow) {
				if (cursorLane + 1 >= kMaxLanes) continue;
				minLanes[size_t(cursorTrack)] = juce::jmax(minLanes[size_t(cursorTrack)], cursorLane + 2);
				rebuildColumns();
				++cursorLane;
			}
			heldEntryNotes.insert(e.note);
			cursorField = 0;
			enterNote(e.note, e.velocity);
		} else if (heldEntryNotes.erase(e.note) != 0 && heldEntryNotes.empty()) {
			cursorLane = 0;
			minLanes[size_t(chordTrack)] = lanesBeforeChord;
			rebuildColumns();
			moveRow(editStep);
			scrollToCursor();
		}
	}
}

// ---------------------------------------------------------------- keyboard

bool D110SequencerTrackerPanel::navigationKeyPressed(const juce::KeyPress &key) {
	auto &eng = engine();
	const auto mods = key.getModifiers();
	const int code = key.getKeyCode();
	const juce::juce_wchar c = juce::CharacterFunctions::toLowerCase(key.getTextCharacter());

	if (mods.isCommandDown()) {
		if (code == 'z' || code == 'Z') {
			if (mods.isShiftDown()) eng.redo();
			else eng.undo();
			afterEdit();
			return true;
		}
		if (code == 'y' || code == 'Y') { eng.redo(); afterEdit(); return true; }
		if (code == juce::KeyPress::upKey) { baseNote = juce::jmin(84, baseNote + 12); repaint(); return true; }
		if (code == juce::KeyPress::downKey) { baseNote = juce::jmax(12, baseNote - 12); repaint(); return true; }
		if (code == juce::KeyPress::rightKey) { editStep = juce::jmin(16, editStep + 1); repaint(); return true; }
		if (code == juce::KeyPress::leftKey) { editStep = juce::jmax(0, editStep - 1); repaint(); return true; }
		if (code == '+' || code == '=' || code == juce::KeyPress::numberPadAdd) { stepZoom(1); return true; }
		if (code == '-' || code == juce::KeyPress::numberPadSubtract) { stepZoom(-1); return true; }
		return false;
	}
	if (code == juce::KeyPress::upKey) { moveRow(-1); return true; }
	if (code == juce::KeyPress::downKey) { moveRow(1); return true; }
	if (code == juce::KeyPress::leftKey) { moveColumn(-1); return true; }
	if (code == juce::KeyPress::rightKey) { moveColumn(1); return true; }
	if (code == juce::KeyPress::pageUpKey) { moveRow(-rowsPerBar()); return true; }
	if (code == juce::KeyPress::pageDownKey) { moveRow(rowsPerBar()); return true; }
	if (code == juce::KeyPress::homeKey) { moveRow(-(cursorRow % rowsPerBar())); return true; }
	if (code == juce::KeyPress::endKey) { moveRow(rowsPerBar() - 1 - cursorRow % rowsPerBar()); return true; }
	if (code == juce::KeyPress::tabKey) {
		selectTrack(cursorTrack + (mods.isShiftDown() ? -1 : 1));
		cursorField = 0;
		scrollToCursor();
		return true;
	}
	if (code == juce::KeyPress::spaceKey) {
		if (eng.isPlaying()) { eng.stop(); processor.midiPanic(); }
		else eng.play();
		repaint();
		return true;
	}
	if (code == juce::KeyPress::escapeKey || c == juce::juce_wchar(27)) { editMode = !editMode; repaint(); return true; }
	return false;
}

bool D110SequencerTrackerPanel::keyPressed(const juce::KeyPress &key) {
	rebuildColumns(); // fresh note indices, whatever else edited the song since the last paint
	if (navigationKeyPressed(key)) return true;
	if (key.getModifiers().isCommandDown() || key.getModifiers().isAltDown()) return false;
	const int code = key.getKeyCode();

	if (code == juce::KeyPress::deleteKey) { deleteAtCursor(); return true; }
	if (code == juce::KeyPress::backspaceKey) {
		moveRow(-juce::jmax(1, editStep));
		const int row = cursorRow;
		deleteAtCursor();
		if (!engine().isPlaying()) setCursorRow(row, true);
		return true;
	}
	if (code == juce::KeyPress::insertKey) {
		if (!columns.empty()) {
			minLanes[size_t(cursorTrack)] = juce::jmin(kMaxLanes, columns[size_t(cursorTrack)].lanes + 1);
			afterEdit();
		}
		return true;
	}

	if (cursorField == 1) {
		const int digit = digitOf(key);
		if (digit >= 0) {
			if (editMode) typeVelocityDigit(digit);
			return true;
		}
		return false;
	}

	const juce::juce_wchar c = juce::CharacterFunctions::toLowerCase(key.getTextCharacter());
	// Note off: the key left of the note layout's digits ('1', or '&' on AZERTY), or '='.
	if (c == '1' || c == '&' || c == '=') { enterNoteOff(); return true; }

	const int semitone = D110Keyboard::semitoneForPcKey(c, processor.getKeyboardPcLayout() == 1);
	if (semitone < 0) return false;
	const int note = juce::jlimit(0, 127, baseNote + semitone);
	audition(note, defaultVelocity);
	if (editMode) {
		enterNote(note, defaultVelocity);
		moveRow(editStep);
	}
	return true;
}

// ---------------------------------------------------------------- menus

void D110SequencerTrackerPanel::showGridMenu() {
	juce::PopupMenu m;
	int id = 1;
	for (const auto &d : kGridDefs) m.addItem(id++, juce::String(d.label) + " per row", true, d.grid == gridChoice);
	juce::Component::SafePointer<D110SequencerTrackerPanel> safe(this);
	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [safe](int result) {
		if (safe == nullptr || result <= 0) return;
		// Stay on the same moment of the song.
		const double beat = safe->rowStart(safe->cursorRow);
		safe->gridChoice = kGridDefs[result - 1].grid;
		safe->cursorRow = safe->rowAtBeat(beat);
		safe->afterEdit();
		safe->scrollToCursor();
	});
}

void D110SequencerTrackerPanel::showStepMenu() {
	juce::PopupMenu m;
	for (int s : {0, 1, 2, 3, 4, 8, 16}) m.addItem(s + 1, juce::String(s) + (s == 1 ? " row" : " rows"), true, s == editStep);
	juce::Component::SafePointer<D110SequencerTrackerPanel> safe(this);
	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [safe](int result) {
		if (safe == nullptr || result <= 0) return;
		safe->editStep = result - 1;
		safe->repaint();
	});
}

void D110SequencerTrackerPanel::showLengthMenu() {
	juce::PopupMenu m;
	for (int len : {1, 2, 3, 4, 6, 8, 12, 16}) m.addItem(len, juce::String(len) + (len == 1 ? " row" : " rows"), true, len == lengthRows);
	juce::Component::SafePointer<D110SequencerTrackerPanel> safe(this);
	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [safe](int result) {
		if (safe == nullptr || result <= 0) return;
		safe->lengthRows = result;
		safe->repaint();
	});
}

void D110SequencerTrackerPanel::showVelocityMenu() {
	juce::PopupMenu m;
	for (int v : {127, 112, 100, 90, 80, 64, 48, 32, 16}) m.addItem(v, juce::String(v), true, v == defaultVelocity);
	juce::Component::SafePointer<D110SequencerTrackerPanel> safe(this);
	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [safe](int result) {
		if (safe == nullptr || result <= 0) return;
		safe->defaultVelocity = result;
		safe->repaint();
	});
}

void D110SequencerTrackerPanel::showSizeMenu() {
	juce::PopupMenu m;
	for (int z : kZooms) m.addItem(z, juce::String(z) + "%", true, z == processor.getTrackerZoom());
	juce::Component::SafePointer<D110SequencerTrackerPanel> safe(this);
	m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [safe](int result) {
		if (safe == nullptr || result <= 0) return;
		safe->processor.setTrackerZoom(result);
		safe->syncZoom();
	});
}

// ---------------------------------------------------------------- timer

void D110SequencerTrackerPanel::timerCallback() {
	if (!isShowing()) return;
	// Shown at startup, before there was a window to take the focus from.
	if (focusPending) {
		focusPending = false;
		grabKeyboardFocus();
	}
	syncZoom();
	auto &eng = engine();
	if (auditionNote >= 0 && juce::Time::getMillisecondCounter() >= auditionOffAt) stopAudition();
	bool changed = false;
	if (eng.activeTrackCount() != builtTrackCount || bool(onBarMenuButtonExtra) != builtWithBarMenu) {
		buildLayout();
		changed = true;
	}
	drainNoteEntries();

	const int bar = eng.getCurrentBar();
	if (eng.isPlaying()) {
		const int row = rowAtBeat(eng.getPositionBeats());
		if (row != cursorRow) {
			cursorRow = row;
			velocityTyped.clear();
			changed = true;
		}
		lastBar = bar;
	} else if (bar != lastBar) { // moved from the transport buttons or another view
		lastBar = bar;
		if (barOfRow(cursorRow) != bar) cursorRow = (bar - 1) * rowsPerBar();
		changed = true;
	}
	if (changed || eng.isRecording() || eng.isStepRecording()) {
		rebuildColumns();
		scrollToCursor();
	}
}

// ---------------------------------------------------------------- painting

void D110SequencerTrackerPanel::paint(juce::Graphics &g) {
	const auto &pal = d110ui::palette();
	auto &eng = engine();
	g.fillAll(pal.panelBg);

	// Another view or an import may have edited the song since the columns were last built.
	rebuildColumns();

	for (const auto &b : buttons)
		paintButton(g, b.bounds, b.label(), b.active && b.active(), !b.enabled || b.enabled());
	paintButton(g, tempoBounds, juce::String(eng.getTempo(), 1) + " BPM", false, true);
	paintButton(g, barReadoutBounds,
	            "BAR " + juce::String(eng.getCurrentBar()) + "/" + juce::String(eng.getBarCount()), eng.isPrecounting(),
	            true);
	g.setColour(pal.dim);
	g.setFont(juce::FontOptions(10.0f));
	g.drawText("F1: keys and how it all works", hintBounds, juce::Justification::centredLeft);

	const juce::Font mono(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f * zoom, juce::Font::plain));
	const float x0 = rowsBounds.getX() + kRowNumW * zoom - scrollX;
	const float clipX = rowsBounds.getX() + kRowNumW * zoom;

	// ---- track headers: name, channel, M and S
	g.saveState();
	g.reduceClipRegion(headerBounds.withLeft(clipX).toNearestInt());
	for (int t = 0; t < int(columns.size()); ++t) {
		juce::Rectangle<float> head(x0 + trackX(t), headerBounds.getY(), trackWidth(t) - 2.0f, headerBounds.getHeight() - 2.0f);
		g.setColour(t == cursorTrack ? pal.seqActiveFill : pal.seqInactiveFill);
		g.fillRect(head);
		g.setColour(t == cursorTrack ? pal.seqActiveText : pal.seqInactiveText);
		g.setFont(juce::FontOptions(10.0f * zoom));
		auto top = head.removeFromTop(head.getHeight() * 0.5f);
		g.drawText(trackTitle(eng, t), top.reduced(2.0f, 0.0f), juce::Justification::centred);
		auto bottom = head;
		auto solo = bottom.removeFromRight(14.0f * zoom);
		auto mute = bottom.removeFromRight(14.0f * zoom);
		g.drawText("ch " + juce::String(eng.channelForTrack(t)), bottom.reduced(2.0f, 0.0f), juce::Justification::centredLeft);
		auto flag = [&](juce::Rectangle<float> r, const char *text, bool on) {
			if (on) {
				g.setColour(pal.seqMetroDownbeat);
				g.fillRect(r.reduced(1.0f));
			}
			g.setColour(on ? pal.panelBg : (t == cursorTrack ? pal.seqActiveText : pal.seqInactiveText).withAlpha(0.6f));
			g.drawText(text, r, juce::Justification::centred);
		};
		flag(mute, "M", eng.isTrackMuted(t));
		flag(solo, "S", eng.isTrackSoloed(t));
	}
	g.restoreState();

	// ---- rows
	g.saveState();
	g.reduceClipRegion(rowsBounds.toNearestInt());
	g.setColour(pal.box);
	g.fillRect(rowsBounds);

	const int shown = visibleRows() + 1;
	const int first = scrollRow - visibleRows() / 2;
	const int perBar = rowsPerBar();
	const int perBeat = juce::jmax(1, juce::roundToInt(4.0 / double(eng.getTimeSigDenominator()) / stepBeats()));
	const int playRow = eng.isPlaying() ? rowAtBeat(eng.getPositionBeats()) : -1;
	auto rowY = [&](int row) { return rowsBounds.getY() + float(row - first) * rowHeight(); };

	for (int row = juce::jmax(0, first); row < juce::jmin(totalRows(), first + shown); ++row) {
		const juce::Rectangle<float> line(rowsBounds.getX(), rowY(row), rowsBounds.getWidth(), rowHeight());
		const int inBar = row % perBar;
		if (inBar % perBeat == 0) {
			g.setColour(pal.dim.withAlpha(inBar == 0 ? 0.22f : 0.09f));
			g.fillRect(line);
		}
		if (row == playRow || row == cursorRow) {
			g.setColour(row == playRow ? pal.seqMetroDownbeat.withAlpha(0.28f) : pal.value.withAlpha(0.14f));
			g.fillRect(line);
		}
		g.setFont(mono);
		g.setColour(inBar == 0 ? pal.label : pal.dim);
		g.drawText(juce::String(barOfRow(row)) + ":" + juce::String(inBar + 1).paddedLeft('0', 2),
		           juce::Rectangle<float>(rowsBounds.getX(), rowY(row), kRowNumW * zoom - 6.0f, rowHeight()),
		           juce::Justification::centredRight);
	}

	g.reduceClipRegion(rowsBounds.withLeft(clipX).toNearestInt());
	for (int t = 0; t < int(columns.size()); ++t) {
		const float left = x0 + trackX(t);
		if (left > rowsBounds.getRight() || left + trackWidth(t) < clipX) continue;
		const auto &column = columns[size_t(t)];
		g.setColour(pal.boxBorder);
		g.fillRect(left + trackWidth(t) - 2.0f, rowsBounds.getY(), 1.0f, rowsBounds.getHeight());

		for (int lane = 0; lane < column.lanes; ++lane) {
			const float x = left + float(lane) * laneWidth() + 4.0f;
			for (int row = juce::jmax(0, first); row < juce::jmin(totalRows(), first + shown); ++row) {
				const Placed *note = noteStartingAt(column, row, lane);
				const Placed *ending = nullptr;
				bool held = false;
				for (const auto &p : column.notes) {
					if (p.lane != lane) continue;
					if (p.endRow == row) ending = &p;
					if (p.row < row && row < p.endRow) held = true;
				}
				const juce::Rectangle<float> noteCell(x, rowY(row), charWidth() * 3.0f, rowHeight());
				const juce::Rectangle<float> velCell(x + charWidth() * 4.0f, rowY(row), charWidth() * 3.0f, rowHeight());

				if (t == cursorTrack && lane == cursorLane && row == cursorRow) {
					g.setColour(editMode ? pal.value.withAlpha(0.45f) : pal.dim.withAlpha(0.35f));
					g.fillRect(cursorField == 0 ? noteCell.expanded(1.0f, 0.0f) : velCell.expanded(1.0f, 0.0f));
				}
				g.setFont(mono);
				if (note != nullptr) {
					g.setColour(eng.isTrackMuted(t) ? pal.dim : pal.value);
					g.drawText(noteText(note->info.note), noteCell, juce::Justification::centredLeft);
					if (std::abs(note->info.startBeat - rowStart(row)) > 1.0e-3)
						g.drawText(">", juce::Rectangle<float>(x + charWidth() * 3.0f, rowY(row), charWidth(), rowHeight()),
						           juce::Justification::centred);
					g.setColour(pal.label);
					g.drawText(juce::String(note->info.velocity).paddedLeft('0', 3), velCell, juce::Justification::centredLeft);
				} else if (ending != nullptr && !held) {
					g.setColour(pal.dim);
					g.drawText("===", noteCell, juce::Justification::centredLeft);
				} else {
					g.setColour(pal.dim.withAlpha(held ? 1.0f : 0.65f));
					g.drawText(held ? " | " : "---", noteCell, juce::Justification::centredLeft);
					g.drawText("...", velCell, juce::Justification::centredLeft);
				}
			}
		}
	}
	g.restoreState();
}

// ---------------------------------------------------------------- mouse

void D110SequencerTrackerPanel::mouseDown(const juce::MouseEvent &e) {
	grabKeyboardFocus();
	tempoDragging = false;
	const auto p = e.position;
	auto &eng = engine();

	for (const auto &b : buttons) {
		if (!b.bounds.contains(p)) continue;
		if (b.enabled && !b.enabled()) return;
		if (e.mods.isPopupMenu()) {
			if (b.onRightClick) b.onRightClick();
		} else if (b.onClick) {
			b.onClick();
		}
		repaint();
		return;
	}
	auto promptTempo = [this] { transport::promptForTempo(engine(), *this, [this] { repaint(); }); };
	if (tempoBounds.contains(p)) {
		if (e.mods.isPopupMenu()) { promptTempo(); return; }
		tempoDragging = true;
		tempoDownY = p.y;
		tempoStart = eng.getTempo();
		return;
	}
	if (columns.empty()) return;
	rebuildColumns();

	const float x = p.x - (rowsBounds.getX() + kRowNumW * zoom) + scrollX;
	int track = -1;
	float left = 0.0f;
	for (int t = 0; t < int(columns.size()); ++t) {
		if (x >= left && x < left + trackWidth(t)) { track = t; break; }
		left += trackWidth(t);
	}

	if (headerBounds.contains(p)) {
		if (track < 0 || p.x < rowsBounds.getX() + kRowNumW * zoom) return;
		const bool lowerHalf = p.y > headerBounds.getCentreY();
		const float fromRight = left + trackWidth(track) - 2.0f - x;
		if (lowerHalf && fromRight < 14.0f * zoom) eng.setTrackSoloed(track, !eng.isTrackSoloed(track));
		else if (lowerHalf && fromRight < 28.0f * zoom) eng.setTrackMuted(track, !eng.isTrackMuted(track));
		else {
			selectTrack(track);
			scrollToCursor();
		}
		repaint();
		return;
	}

	if (!rowsBounds.contains(p)) return;
	dragFromRow = -1;
	const int row = scrollRow - visibleRows() / 2 + int((p.y - rowsBounds.getY()) / rowHeight());
	if (row < 0 || row >= totalRows()) return;
	if (track >= 0 && p.x >= rowsBounds.getX() + kRowNumW * zoom) {
		selectTrack(track);
		const int lanes = columns[size_t(track)].lanes;
		cursorLane = juce::jlimit(0, lanes - 1, int((x - left) / laneWidth()));
		cursorField = (x - left - float(cursorLane) * laneWidth()) > charWidth() * 4.0f + 2.0f ? 1 : 0;
	}
	velocityTyped.clear();
	if (!eng.isPlaying()) setCursorRow(row, true);
	if (e.mods.isPopupMenu()) {
		// Right-click erases the note under the pointer, as in the grid view.
		if (const Placed *note = noteStartingAt(columns[size_t(cursorTrack)], row, cursorLane)) {
			eng.pushUndoSnapshot("Tracker: delete note");
			eng.deleteNoteEvent(cursorTrack, note->info.index);
			afterEdit();
		}
	}
	if (!e.mods.isPopupMenu()) dragFromRow = cursorRow;
	repaint();
}

void D110SequencerTrackerPanel::mouseDrag(const juce::MouseEvent &e) {
	// Dragging the pattern scrolls it (a touchscreen has no wheel).
	if (dragFromRow >= 0 && !engine().isPlaying() && std::abs(e.getDistanceFromDragStartY()) > 6)
		setCursorRow(dragFromRow - juce::roundToInt(float(e.getDistanceFromDragStartY()) / rowHeight()), true);
	if (!tempoDragging) return;
	engine().setTempo(tempoStart + std::round((tempoDownY - e.position.y) * 0.5f));
	repaint();
}

void D110SequencerTrackerPanel::mouseUp(const juce::MouseEvent &) {
	tempoDragging = false;
	dragFromRow = -1;
}

void D110SequencerTrackerPanel::mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &wheel) {
	if (tempoBounds.contains(e.position)) {
		engine().setTempo(engine().getTempo() + (wheel.deltaY > 0 ? 1.0 : -1.0));
		repaint();
		return;
	}
	const float delta = std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
	if (juce::exactlyEqual(delta, 0.0f)) return;
	if (e.mods.isCtrlDown()) {
		stepZoom(delta > 0 ? 1 : -1);
		return;
	}
	if (e.mods.isShiftDown() || std::abs(wheel.deltaX) > std::abs(wheel.deltaY)) {
		scrollX += delta > 0 ? -laneWidth() : laneWidth();
		updateScrollBar();
		repaint();
		return;
	}
	moveRow(delta > 0 ? -2 : 2);
}
