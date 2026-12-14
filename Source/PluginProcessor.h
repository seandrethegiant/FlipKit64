#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "TimeStretch.h"
#include "ExternalMidi.h"
#include "Song.h"
#include "Decks.h"
#include <atomic>
#include <memory>
#include <vector>
#include <functional>

// ---------------------------------------------------------------------------------------------
// TempoPAD Z-1 layout (learned from the controller): 8x8, row 0 = top.
// Left 4 columns: notes 36..67 counting up from the bottom row; right 4 columns: 68..99.
// ---------------------------------------------------------------------------------------------
namespace PadLayout
{
    constexpr int rows = 8, cols = 8, numPads = rows * cols;
    inline int noteFor (int row, int col)
    {
        return col < 4 ? 36 + (7 - row) * 4 + col
                       : 68 + (7 - row) * 4 + (col - 4);
    }
    inline int padIndex (int row, int col) { return row * cols + col; }
    inline int noteForPad (int pad) { return noteFor (pad / cols, pad % cols); }
    inline int padForNote (int note) { for (int p = 0; p < numPads; ++p) if (noteForPad (p) == note) return p; return -1; }
}

// One loaded sample.
struct SampleData
{
    juce::File file;
    juce::AudioBuffer<float> audio;   // always 2 channels
    double sampleRate = 44100.0;
};
using SamplePtr = std::shared_ptr<const SampleData>;

enum class LayerMode { RoundRobin = 0, Velocity, Random };
// One-shot: plays to the end. Hold: plays while the pad is held (one step from the sequencer).
// Toggle: one press starts it, the next press stops it.
// Scratch: the pad is a record on a turntable. A hit plays it from the start (the cue); the platter
// (on screen, or a learned knob / strip / jog wheel) moves it by hand, forwards and backwards, and Cut mutes it.
enum class PlayMode { OneShot = 0, Hold, Toggle, Scratch };

// Turntable feel for Scratch pads.
namespace Scratch
{
    constexpr double secondsPerTurn = 1.8;      // a 33 1/3 rpm record: one turn of the platter is 1.8 s of audio
    constexpr double handSmoothMs = 6.0;        // the hand's movement is smoothed twice by this (platter weight)
    constexpr double motorMs = 25.0;            // let go: the slipmat drags the record back up to speed this quickly
    constexpr double midiLetGoMs = 250.0;       // a knob or strip that stops moving for this long counts as let go
    constexpr double idleStopSec = 1.5;         // a record parked at its end with nobody touching it stops
    constexpr double midiSpan = 0.9;            // seconds of audio across a whole knob / strip (half a turn)
    constexpr double tickSeconds = secondsPerTurn / 128.0;   // a jog wheel or endless encoder click
    // Learned controls: (type << 16) | (channel << 8) | number, 0 = none.
    enum PlatterType { platterCC = 1, platterRelative = 4, platterBend = 5, platterRelative64 = 6 };
    enum CutType { cutCC = 1, cutNote = 2 };
    inline int code (int type, int channel, int number) { return (type << 16) | (channel << 8) | number; }
    // A crossfader-style curve: shut at the bottom, fully open a little way up.
    inline float faderGain (int value) { return juce::jlimit (0.0f, 1.0f, (float) (value - 3) / 10.0f); }
}

// Immutable snapshot of a pad. The editor builds a new one and swaps it in; the audio thread
// only ever reads snapshots, so no locks are needed while playing.
// Envelope segment shape, 0..1 over t = 0..1. Curve +1 rises fast then levels off (like a natural decay),
// -1 starts slow, 0 is a straight line. Curve +1 on a decay to 0 matches the old exponential Decay knob.
inline float envCurveK (float curve) { return -6.9f * curve; }
inline float envShape (float t, float curve)
{
    const float k = envCurveK (curve);
    if (std::abs (k) < 1.0e-3f) return t;
    return (std::exp (k * t) - 1.0f) / (std::exp (k) - 1.0f);
}

struct PadState
{
    juce::String name;
    float gain = 1.0f;                 // linear
    LayerMode mode = LayerMode::RoundRobin;
    std::vector<SamplePtr> layers;     // velocity mode: first = softest

    // sound shaping (MPC-style "program edit")
    float pan = 0.0f;                  // -1 .. 1
    float tune = 0.0f;                 // semitones -24 .. 24
    float fine = 0.0f;                 // cents -100 .. 100
    float start = 0.0f, end = 1.0f;    // region within each sample, 0..1
    // ADSR envelope. Sustain 100% = plays the whole region (the old "decay off"). The release runs when a
    // Hold pad is let go, a Toggle pad is stopped or a Keys note ends; one-shot hits just play out.
    float attackMs = 0.0f;             // 0 .. 2000
    float decayMs = 300.0f;            // 10 .. 5000
    float sustain = 1.0f;              // 0 .. 1
    float releaseMs = 100.0f;          // 5 .. 5000
    float curveA = 0.0f, curveD = 0.7f, curveR = 0.8f;   // -1 .. 1: + = fast start, - = slow start, 0 = straight
    float fadeOutMs = 0.0f;            // fade at the end of the region (0 = just a click-free edge)
    float cutoff = 20000.0f;           // Hz, 20000 = filter off
    float reso = 0.0f;                 // 0 .. 1
    bool reverse = false;
    // Time stretch: on = the sample's length and pitch are separate. Tune / Keys then change pitch only, and
    // the length follows `stretch` (2 = twice as long), times srcBpm / host tempo when `stretchSync` is on.
    bool stretchOn = false;
    bool stretchSync = false;
    float stretch = 1.0f;              // 0.25 .. 4
    float srcBpm = 0.0f;               // tempo the sample was made at (0 = unknown, sync does nothing)
    bool mono = false;                 // retrigger cuts the previous hit of this pad
    int choke = 0;                     // 0 = none, 1..8: pads in the same group cut each other
    PlayMode play = PlayMode::OneShot;

    void resetEnvelope() { const PadState d; attackMs = d.attackMs; decayMs = d.decayMs; sustain = d.sustain;
                           releaseMs = d.releaseMs; curveA = d.curveA; curveD = d.curveD; curveR = d.curveR; }
    bool filterOff() const { return cutoff >= 19999.0f; }
};
using PadPtr = std::shared_ptr<const PadState>;

// ---------------------------------------------------------------------------------------------
// Sequencer data. Plain atomics so the editor can edit while the audio thread plays.
// ---------------------------------------------------------------------------------------------
namespace Seq
{
    constexpr int numPatterns = 8, maxSteps = 64;

    // When a step plays, counted in loops of its pattern since the transport's start (Elektron-style trig conditions).
    enum Cond : uint8_t { always = 0, of2a, of2b, of4a, of4b, of4c, of4d, fillOnly, notFill, numConds };
    inline bool condPasses (int c, long long loop, bool fill)
    {
        switch (c)
        {
            case of2a: return loop % 2 == 0;   case of2b: return loop % 2 == 1;
            case of4a: return loop % 4 == 0;   case of4b: return loop % 4 == 1;
            case of4c: return loop % 4 == 2;   case of4d: return loop % 4 == 3;
            case fillOnly: return fill;        case notFill: return ! fill;
            default: return true;
        }
    }
    inline const char* condName (int c)
    {
        static const char* names[] = { "Every loop", "1st of 2", "2nd of 2", "1st of 4", "2nd of 4", "3rd of 4", "4th of 4", "Only in fills", "Not in fills" };
        return names[juce::jlimit (0, (int) numConds - 1, c)];
    }
    inline const char* condShort (int c)
    {
        static const char* names[] = { "", "1:2", "2:2", "1:4", "2:4", "3:4", "4:4", "F", "!F" };
        return names[juce::jlimit (0, (int) numConds - 1, c)];
    }
}

// Keys tracks: melodic lanes that play one pad's sound pitched across the keyboard.
namespace Keys
{
    constexpr int numTracks = 4;
    constexpr int lowNote = 24, highNote = 107;          // piano roll range (C0..B6 with middle C = C3)
    struct Note { uint8_t pitch, step, len, vel; };       // step and len in the lane's steps
    using NoteList = std::vector<Note>;
    using NotesPtr = std::shared_ptr<const NoteList>;     // immutable once made; swapped whole
    inline bool sameNotes (const NotesPtr& a, const NotesPtr& b)
    {
        const size_t na = a ? a->size() : 0, nb = b ? b->size() : 0;
        if (na != nb) return false;
        for (size_t i = 0; i < na; ++i)
        {
            const auto& x = (*a)[i]; const auto& y = (*b)[i];
            if (x.pitch != y.pitch || x.step != y.step || x.len != y.len || x.vel != y.vel) return false;
        }
        return true;
    }

    // Scales for highlighting and snapping (semitone masks from the root).
    constexpr int numScales = 8;
    inline const char* scaleName (int s)
    {
        static const char* n[] = { "Chromatic", "Major", "Minor", "Dorian", "Mixolydian", "Minor pentatonic", "Major pentatonic", "Blues" };
        return n[juce::jlimit (0, numScales - 1, s)];
    }
    inline bool inScale (int s, int root, int pitch)
    {
        static const int masks[] = { 0xFFF, 0xAB5, 0x5AD, 0x6AD, 0x6B5, 0x4A9, 0x295, 0x4E9 };
        const int pc = ((pitch - root) % 12 + 12) % 12;
        return (masks[juce::jlimit (0, numScales - 1, s)] >> pc) & 1;
    }
}

// One Keys track's notes inside a pattern, with its own length and step size.
struct KeysLane
{
    std::atomic<int> length { 16 };
    std::atomic<int> stepsPer2Beats { 4 };                // 1/8 by default (16 steps = 2 bars)
    Keys::NotesPtr notes;                                 // nullptr = empty; use get / set
    double stepLength() const { return 2.0 / juce::jmax (1, stepsPer2Beats.load()); }
    Keys::NotesPtr get() const { return std::atomic_load (&notes); }
    void set (Keys::NotesPtr n) { std::atomic_store (&notes, std::move (n)); }
    void reset() { length = 16; stepsPer2Beats = 4; set (nullptr); }
};

struct PatternData
{
    std::atomic<int> length { 16 };          // steps (16/32/48/64)
    std::atomic<int> stepsPer2Beats { 8 };   // steps in two beats: 2 = 1/4, 3 = 1/4T, 4 = 1/8, 6 = 1/8T, 8 = 1/16, 12 = 1/16T, 16 = 1/32
    double stepLength() const { return 2.0 / juce::jmax (1, stepsPer2Beats.load()); }   // in beats
    std::atomic<uint8_t> vel[PadLayout::numPads][Seq::maxSteps];      // 0 = off
    std::atomic<uint8_t> ratchet[PadLayout::numPads][Seq::maxSteps];  // 1..4 hits per step
    std::atomic<uint8_t> chance[PadLayout::numPads][Seq::maxSteps];   // 1..100 percent
    std::atomic<uint8_t> cond[PadLayout::numPads][Seq::maxSteps];     // Seq::Cond
    std::atomic<uint8_t> nudge[PadLayout::numPads][Seq::maxSteps];    // 128 = on the grid; 78..178 = -50..+50 % of a step

    KeysLane lanes[Keys::numTracks];

    PatternData() { clear(); }
    void clear() { clearDrums(); for (auto& l : lanes) l.reset(); }
    void clearDrums()
    {
        for (int p = 0; p < PadLayout::numPads; ++p)
            for (int s = 0; s < Seq::maxSteps; ++s) { vel[p][s].store (0); resetStep (p, s); }
    }
    void resetStep (int p, int s)               // everything but velocity back to plain
    {
        ratchet[p][s].store (1); chance[p][s].store (100); cond[p][s].store (0); nudge[p][s].store (128);
    }
    void setStep (int p, int s, uint8_t v) { vel[p][s].store (v); resetStep (p, s); }
    void copyStep (int p, int s, const PatternData& o, int op, int os)
    {
        vel[p][s].store (o.vel[op][os].load()); ratchet[p][s].store (o.ratchet[op][os].load());
        chance[p][s].store (o.chance[op][os].load()); cond[p][s].store (o.cond[op][os].load());
        nudge[p][s].store (o.nudge[op][os].load());
    }
    void copyFrom (const PatternData& o)
    {
        length.store (o.length.load()); stepsPer2Beats.store (o.stepsPer2Beats.load());
        for (int p = 0; p < PadLayout::numPads; ++p)
            for (int s = 0; s < Seq::maxSteps; ++s) copyStep (p, s, o, p, s);
        for (int t = 0; t < Keys::numTracks; ++t)
        {
            lanes[t].length.store (o.lanes[t].length.load());
            lanes[t].stepsPer2Beats.store (o.lanes[t].stepsPer2Beats.load());
            lanes[t].set (o.lanes[t].get());
        }
    }
    bool sameAs (const PatternData& o) const
    {
        if (length.load() != o.length.load() || stepsPer2Beats.load() != o.stepsPer2Beats.load()) return false;
        for (int t = 0; t < Keys::numTracks; ++t)
            if (lanes[t].length.load() != o.lanes[t].length.load() || lanes[t].stepsPer2Beats.load() != o.lanes[t].stepsPer2Beats.load()
                 || ! Keys::sameNotes (lanes[t].get(), o.lanes[t].get()))
                return false;
        for (int p = 0; p < PadLayout::numPads; ++p)
            for (int s = 0; s < Seq::maxSteps; ++s)
                if (vel[p][s].load() != o.vel[p][s].load() || (vel[p][s].load() > 0
                     && (ratchet[p][s].load() != o.ratchet[p][s].load() || chance[p][s].load() != o.chance[p][s].load()
                         || cond[p][s].load() != o.cond[p][s].load() || nudge[p][s].load() != o.nudge[p][s].load())))
                    return false;
        return true;
    }
    bool padHasSteps (int pad) const
    {
        for (int s = 0; s < Seq::maxSteps; ++s) if (vel[pad][s].load() > 0) return true;
        return false;
    }
};

class PadRomplerProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    PadRomplerProcessor();
    ~PadRomplerProcessor() override;

    // AudioProcessor
    void prepareToPlay (double sampleRate, int blockSize) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "FlipKit64"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // ---- Pads (message thread)
    PadPtr getPad (int index) const;
    void setPad (int index, PadPtr newState);
    void updatePad (int index, const std::function<void (PadState&)>& change);
    void assignFiles (int index, const juce::Array<juce::File>& files, bool append);
    void assignRegion (int index, const SamplePtr& sample, float start, float end, const juce::String& name);
    void removeLayer (int index, int layer);
    void moveLayer (int index, int layer, int delta);
    void clearPad (int index);
    SamplePtr loadSample (const juce::File& file);

    // Auditioning from the editor
    void triggerPad (int index, float velocity, bool held = false);   // held: a Hold pad plays until releasePad
    void releasePad (int index);
    void auditionRelease (int index);       // let go of a pad's sounds whatever its play mode (envelope "Hear it")
    void stopAllSounds() { stopSoundsReq = true; }   // fade out every pad and Keys sound (Stop, Esc)
    void clearAllPads();
    void newKit();                                   // pads, patterns and Keys tracks back to empty
    void previewFile (const juce::File& file);                 // load into the browser player and play
    void previewRegion (const SamplePtr& sample, float start, float end, const PadState* shape = nullptr);
    SamplePtr saveEdited (const SampleData& audio, const juce::String& name);   // writes a WAV beside the recordings, loads it

    // Browser player: one file at a time, with play / pause / stop / seek / loop.
    void playerLoad (const SamplePtr& sample, bool autoPlay);
    void playerPlay();
    void playerPause();
    void playerStop();                                         // fades out, back to the start
    void playerSeek (double fraction);
    void playerSetLoop (bool shouldLoop) { playerLoop = shouldLoop; }
    bool playerLooping() const { return playerLoop.load(); }
    bool playerIsPlaying() const { return playerPlaying.load(); }
    SamplePtr playerSampleRef() const { return playerHold; }
    double playerPositionFraction() const;

    // Kits
    bool saveKit (const juce::File& file);
    bool loadKit (const juce::File& file);

    // ---- Sequencer (editor reads/writes these directly)
    PatternData patterns[Seq::numPatterns];
    std::atomic<int> currentPattern { 0 };
    std::atomic<int> queuedPattern { -1 };       // switches at the next pattern start while playing
    std::atomic<float> swing { 50.0f };          // 50 (straight) .. 75 percent
    std::atomic<bool> seqRecord { false };       // live-record incoming pad hits into the pattern
    std::atomic<bool> fillOn { false };          // "Fill" held/latched: fill-only steps play, not-in-fill steps rest
    std::atomic<int> rollDiv { 0 };              // Roll: 0 = off, else repeats per beat (2 = 1/8, 4 = 1/16, 8 = 1/32)
    int captureToPattern();                      // message thread: last loop of pad playing -> current pattern; -1 if stopped
    std::atomic<uint32_t> kitLoads { 0 };        // bumped when a kit or project replaces the patterns (editor resets undo)
    std::atomic<bool> internalPlaying { false }; // own transport when LUNA isn't playing
    std::atomic<double> internalBpm { 120.0 };
    std::atomic<int> playStep { -1 };            // for the editor's playhead (-1 = stopped)
    std::atomic<bool> hostPlaying { false };
    std::atomic<double> hostBpm { 120.0 };
    void selectPattern (int p);

    // ---- Song mode: a chain of patterns (rows of pattern x repeats), locked to the transport.
    Song::Data song;
    std::atomic<bool> songMode { false };        // on = the song plays instead of the current pattern
    std::atomic<bool> songLoop { true };         // at the end: back to row 1, or (off) the sequencer stops
    std::atomic<int> songRow { -1 };             // row playing (editor), -1 = none
    std::atomic<int> songCursor { 0 };           // row the song starts from when Play is pressed here (editor sets it)
    std::atomic<double> seqOrigin { 0.0 };       // beat where the playing row began (0 outside song mode)
    Song::Snapshot songSnapshot() const;         // the song with every row's length, as it is now
    double patternBeats (int p) const;           // one pass of pattern p's drums, in beats
    double transportPpq() const { return lastPpqEnd.load(); }   // where the transport is (-1 = stopped)

    // ---- Keys tracks (settings shared by all patterns; the notes live in each pattern's lanes)
    struct KeysTrack
    {
        std::atomic<int> sourcePad { -1 };       // the pad whose sound (and shaping) this track plays
        std::atomic<int> root { 60 };            // the note the sample sounds at unpitched (60 = C3)
        std::atomic<bool> mono { false };
        std::atomic<float> glideMs { 0.0f };     // mono only: slide into the next note
        std::atomic<float> level { 1.0f };
        std::atomic<int> sliceCount { 0 };       // >0: slice mode - key root+i plays the pad i notes above sourcePad, unpitched
        std::atomic<int> midiChannel { 0 };      // 1..16: also send the notes to the MIDI out device (0 = off)
        std::atomic<bool> midiSound { false };   // with MIDI out on: still play the pad's sound here too
        juce::String name;                       // message thread
    };
    KeysTrack keysTracks[Keys::numTracks];
    std::atomic<int> keysInput { -1 };           // track that pad notes play (-1 = pads play drums)
    std::atomic<int> scaleRoot { 0 }, scaleType { 0 };
    std::atomic<int> keysStep[Keys::numTracks];  // playhead per track for the editor (-1 = stopped)
    Keys::NotesPtr makeNotes (Keys::NoteList);   // message thread: every note list is made here
    void triggerKey (int track, int pitch, float velocity);   // audition from the editor
    void resetKeysTracks();
    void drainKeyRecordings();                   // message thread: live-recorded notes -> lanes
    std::atomic<uint32_t> keysRecorded { 0 };    // bumped when recorded notes land (editor repaints)

    // ---- MIDI out: Keys tracks with a channel set play a hardware synth (e.g. an M-Vave FM-1)
    ExternalMidi extMidi;
    std::atomic<bool> midiClockOut { false };    // also send MIDI clock + Start / Stop to the device
    bool setMidiOutDevice (const juce::String& name);   // message thread; "" = none. false = couldn't open it
    juce::String midiOutWanted;                  // message thread: the device the kit asked for (kept if it's missing)
    void midiOutPanic() { midiPanicReq = true; } // note-offs for everything sounding on the device

    // ---- TempoPAD modes: the controller's own mode buttons switch what its pads do in FlipKit64.
    // Drum/Key (channel 1 notes) = play pads, User (channel 3 notes) = toggle steps for the selected
    // pad, Easy (Synido's short SysEx per pad) = top row picks patterns, the rest play.
    // Play / Stop / Record arrive as MMC when the controller's MMC button is on.
    enum CtrlMode { ctrlNone = 0, ctrlPads, ctrlSteps, ctrlPatterns };
    std::atomic<bool> tempoPadModes { true };
    std::atomic<int> ctrlMode { ctrlNone };
    std::atomic<int> stepTarget { 0 };          // pad that Steps-mode presses write to
    // Easy mode is the only mode where the TempoPAD takes live pad colours, so FlipKit64 decides
    // what its pads do there: 0 = top row picks patterns, rest play; 1 = all play; 2 = steps.
    std::atomic<int> easyLayout { 0 };
    std::atomic<int> velocityMode { 0 };         // pads played live: 0 as played, 1 lighter touch, 2 full level

    // TempoPAD Play / Stop / Record when they don't send MMC (MMC off, or a mode that sends them as CCs).
    // Each: (type << 16) | (channel << 8) | number; type 1 = CC, 2 = note; channel 0 = any; 0 = not set.
    enum TransportButton { tbStop = 0, tbPlay, tbRecord, numTransportButtons };
    static int transportCode (int type, int channel, int number) { return (type << 16) | (channel << 8) | number; }
    static constexpr int defaultStopCode = (1 << 16) | 127;    // Synido's default: Stop = CC 127
    std::atomic<int> transportMsg[numTransportButtons] { { defaultStopCode }, { 0 }, { 0 } };
    std::atomic<int> transportLearn { -1 };      // a button waiting to be taught: the next CC or note becomes it
    // ---- MIDI learn for pads: teach any controller's pads to FlipKit64's 64 pads.
    std::atomic<int> padLearn { -1 };            // pad waiting for its note: the next note-on becomes it
    std::atomic<int> padLearned { 0 };           // bumped each time a pad is taught (the editor follows)
    int getPadNote (int pad) const;              // note that plays this pad, or -1
    void setPadNote (int pad, int note);         // note < 0 unmaps the pad; a note plays one pad only
    void resetPadNotes();                        // back to the TempoPAD layout
    bool padNotesAreDefault() const;
    std::atomic<int> lastMidiCode { 0 };         // the last CC / note received (shown while teaching)
    void transportAction (int button, bool hostIsPlaying);

    // ---- Scratch: Scratch pads are records. One "deck" at a time: the Scratch pad hit last, or selected.
    // The editor's platter and Cut button, and learned MIDI controls, all move the deck's record.
    std::atomic<int> scratchDeck { -1 };         // pad the platter moves (-1 = none yet)
    void scratchMove (double seconds);           // editor: the platter turned by this much audio (+ = forwards)
    std::atomic<bool> scratchHand { false };     // editor: the mouse is holding the platter
    std::atomic<bool> scratchCutButton { false };// editor: Cut held (sound muted)
    // Learned controls come in sets: set 0 moves whichever deck you last clicked (and the Scratch pads),
    // set 1 always deck A, set 2 always deck B (a DJ controller's two jogs, or two knobs on a keyboard).
    static constexpr int numControlSets = 3;
    std::atomic<int> platterMsgs[numControlSets] {};   // learned platter control (Scratch::code), 0 = none
    std::atomic<int> touchMsgs[numControlSets] {};     // its touch sensor (see scratchTouchMsg)
    std::atomic<int> searchMsgs[numControlSets] {};    // search knob (an endless / jog CC, or an ordinary knob CC)
    std::atomic<int> sectionMsgs[numControlSets] {};   // section knob: a section per click (or per 4 steps of an ordinary knob)
    std::atomic<int>& scratchPlatterMsg = platterMsgs[0];
    std::atomic<int>& searchKnobMsg = searchMsgs[0];
    std::atomic<int>& sectionKnobMsg = sectionMsgs[0];
    std::atomic<int> scratchLearnSet { 0 };      // which set the next learned control goes into
    std::atomic<int> scratchCutMsg { 0 };        // learned cut control (fader CC or a pad/button note)
    std::atomic<float> scratchSensitivity { 1.0f };   // how far the record moves for a learned control
    enum ScratchLearn { learnNone = 0, learnPlatter, learnPlatterJog, learnCut, learnSearch, learnSearchAbs, learnSection, learnSectionAbs,
                        learnTouch, learnTurn };
    // A jog wheel's touch sensor (a note, or a CC that's on while touched): the record is held exactly while
    // it's touched, and let go the moment the finger comes off. Without one, a jog counts as let go once it
    // stops moving for scratchLetGoMs.
    std::atomic<int>& scratchTouchMsg = touchMsgs[0];   // Scratch::code (cutNote / cutCC, channel, number); 0 = none
    std::atomic<float> scratchLetGoMs { (float) Scratch::midiLetGoMs };
    // How many steps one full turn of the learned jog wheel sends (FlipKit64 then turns the record once):
    // set by turning it once (learnTurn, counting into scratchTurnCount).
    std::atomic<int> scratchTicksPerTurn { 128 };
    std::atomic<int> scratchTurnCount { 0 };
    std::atomic<int> scratchLearn { learnNone }; // next CC / pitch bend / note becomes this control
    std::atomic<int> scratchLearned { 0 };       // bumped each time one is taught
    // Audio thread: each control set's state. The search knob moves its deck by whole bars: one bar per click of
    // an endless knob, or per step of an ordinary knob.
    struct ControlState
    {
        int lastAbs = -1;                        // the platter's last absolute value (CC 0..127, bend 0..16383), -1 = none yet
        juce::int64 handUntil = 0;               // sampleClock: the platter counts as held until then
        bool touched = false;                    // its touch sensor is touched
        double move = 0.0;                       // platter movement this block, seconds
        int searchLast = -1;                     // an ordinary search knob's last value
        int sectionLast = -1, sectionSum = 0;    // the same for the section knob
    };
    ControlState ctl[numControlSets];
    // Read by the editor (platter drawing): where the deck's record is.
    std::atomic<bool> scratchLive { false };     // the deck has a record playing or held
    std::atomic<double> scratchPosSec { 0.0 };   // seconds from the cue (region start), in play direction
    std::atomic<double> scratchLenSec { 0.0 };   // length of the region, seconds
    std::atomic<float> scratchCutLevel { 1.0f }; // 0 = muted by Cut

    // ---- Decks: two whole tracks with a crossfader (the Decks tab). When a deck has the focus,
    // the learned platter and Cut move that deck instead of the Scratch pad.
    Decks::Engine decks;
    // The Decks tab is showing: the TempoPAD's top three rows drive the decks (left half A, right half B):
    //   row 1  drums  bass   vocals        other
    //   row 2  guitar piano  instrumental  acapella
    //   row 3  play   cue    sync          TAP (left half) / Pad mixer (right half)
    //   rows 4-5  hot cues 1-8 (empty: set it; set: jump there and play)
    //   row 6  loops of 1, 2, 4, 8 beats (the same again: off)
    // The rows below still play the pads.
    std::atomic<bool> decksView { false };
    static constexpr int deckPadRows = 6;
    static constexpr int loopSizes[4] = { 1, 2, 4, 8 };
    bool deckPad (int pad);                               // a pad press on the Decks tab: true = it was a deck control
    // (row 3, far right: the Pad mixer; row 3, column 4: TAP, the deck in focus or the master tempo)

    // ---- Pad mixer (Decks tab): the whole TempoPAD becomes a mixer.
    //   columns 1-8, rows 1-7: A volume, A filter, A vocals, A music, B volume, B filter, B vocals, B music
    //   row 8: the crossfader across the first 7 pads (A ... B), and the last pad goes back to the deck controls
    // Press a pad to send a fader to that height; it glides there. Filters light outwards from the middle row (off):
    // up high-passes, down low-passes. Pressing the lowest pad of a fader that's already there turns it off.
    std::atomic<bool> mixerView { false };
    static constexpr int mixerFaderRows = 7;
    enum MixerColumn { mixVolA = 0, mixFilterA, mixVocalsA, mixMusicA, mixVolB, mixFilterB, mixVocalsB, mixMusicB, mixCross, mixCount };
    static constexpr double mixerGlideSec = 0.12;
    float mixerValue (int column) const;                 // now: 0..1 (filters -1..1)
    static bool mixerBipolar (int column) { return column == mixFilterA || column == mixFilterB; }
    static float mixerLevelForRow (int column, int row); // what pressing this row of a fader means
    bool loadDeck (int deck, const juce::File& file);     // message thread: reads the whole file (not cached)
    SamplePtr readTrack (const juce::File& file);         // any thread: decode a whole track

    // Troubleshooting log (TempoPAD... > Write a MIDI log): incoming MIDI and how long each sound lasts.
    struct LogEvent
    {
        enum Kind : uint8_t { midi = 1, soundStart, soundRelease, soundEnd, soundStolen };
        juce::int64 clock = 0;     // samples since start
        uint8_t kind = 0, bytes[3] {};
        int size = 0, track = -1, pad = -1;
        float a = 0.0f, b = 0.0f;  // start: gain, semis   end/release: seconds since start, level
        juce::int64 gate = 0;
        int how = 0;               // end: 0 end of sample, 1 faded out after release, 2 cut short (choke / steal / stop)
    };
    std::atomic<bool> midiLog { false };
    juce::AbstractFifo logFifo { 2048 };
    LogEvent logBuf[2048];
    double logRate() const { return hostRate; }
    void logEvent (const LogEvent& e) noexcept
    {
        if (! midiLog.load (std::memory_order_relaxed)) return;
        int s1, n1, s2, n2;
        logFifo.prepareToWrite (1, s1, n1, s2, n2);
        if (n1 > 0) { logBuf[s1] = e; logFifo.finishedWrite (1); }
    }
    std::atomic<bool> padLights { true };       // send pad colours to the TempoPAD (Easy mode)
    std::atomic<bool> samplerView { false };    // Sampler tab open: Easy-mode presses pick slices (editor reads samplerPress)
    std::atomic<int> samplerPressPad { -1 };
    std::atomic<uint32_t> samplerPresses { 0 };
    std::unique_ptr<class PadLights> lights;
    std::atomic<int> lastStepEdit { -1 };
    std::atomic<uint32_t> stepEdits { 0 };      // bumped on each Steps-mode edit (editor repaints)

    // ---- Recording / resampling
    enum RecState { recIdle = 0, recArmed, recRecording, recFinished };
    std::atomic<int> recState { recIdle };
    std::atomic<int> recSource { 0 };            // 0 = FlipKit64's own output, 1 = audio input
    std::atomic<float> recThreshold { 0.0f };    // linear; 0 = start immediately
    std::atomic<int> recPos { 0 };
    std::atomic<int> recMax { 1 };               // recording buffer length in samples (pad lights' time bar)
    std::atomic<float> recInputLevel { 0.0f };   // meter for the editor
    bool armRecording (double maxSeconds = 60.0);
    void stopRecording();
    juce::File saveRecording();                  // call after recFinished; returns the WAV written
    bool inputBusAvailable() const;
    double getHostRate() const { return hostRate; }

    // ---- Tap chop: play a sample and turn pad hits into chop points
    enum TapMode { tapOff = 0, tapMarkers, tapPads };
    struct TapEvent { int pad; double pos; };    // pos = sample position in the source sample
    std::atomic<int> tapMode { tapOff };
    std::atomic<bool> tapPlaying { false };
    std::atomic<double> tapPos { 0.0 };          // playhead (source samples) for the editor
    std::atomic<bool> tapReachedEnd { false };
    void startTap (const SamplePtr& s, double startSample);
    void stopTap() { tapPlaying = false; }
    int popTapEvents (TapEvent* out, int max);   // message thread

    juce::File browserRoot;
    juce::AudioFormatManager formats;
    std::atomic<float> masterGain { 0.8f };

    // Hit indicators for the editor (set by audio thread, cleared by editor)
    std::atomic<uint32_t> hitCounter[PadLayout::numPads] {};
    // Taps from the TempoPAD's TAP pad (Decks tab), for the editor to count: which deck (-1 = the master tempo)
    // and when (that deck's track time, or the clock in seconds). One writer (the audio thread), one reader.
    struct PadTap { int deck; double time; };
    struct PadTaps
    {
        static constexpr int size = 32;
        PadTap items[size] {};
        std::atomic<int> written { 0 };
        int read = 0;                                  // editor side
        void push (PadTap t) { const int w = written.load (std::memory_order_relaxed); items[w % size] = t; written.store (w + 1, std::memory_order_release); }
        bool pop (PadTap& t)
        {
            const int w = written.load (std::memory_order_acquire);
            if (read >= w) return false;
            if (w - read > size) read = w - size;      // fell behind: the oldest are gone
            t = items[read % size]; ++read;
            return true;
        }
    } padTaps;
    std::function<void()> onPadsChanged;   // editor refresh hook

    static juce::File recordingsFolder();

    std::unique_ptr<juce::XmlElement> kitToXml() const;
    void kitFromXml (const juce::XmlElement& xml);

private:
    void timerCallback() override;          // frees retired snapshots off the audio thread

    // A hit to start this block: a pad, or (track >= 0) a Keys note; velocity < 0 = that key's note-off.
    // gate = samples the note sounds (-1 = held until its note-off).
    struct Hit { int pos; int pad; float velocity; int track = -1; int pitch = 0; juce::int64 gate = 0; };
    void handleHit (int padIndex, float velocity, juce::int64 gate = 0);
    void padRelease (int padIndex);
    std::atomic<bool> stopSoundsReq { false };
    bool wasRunning = false;
    void handleKeyHit (int track, int pitch, float velocity, juce::int64 gate);
    bool keysMidi (int track, int pitch, float velocity, juce::int64 gate, int pos);   // false = don't play it here
    std::atomic<bool> midiPanicReq { false };
    bool clockWasRunning = false;
    long long lastClockTick = -1;              // last MIDI clock sent (24 per beat), so none goes out twice
    juce::String midiOutPendingOpen;             // set by kitFromXml (any thread), opened on the timer
    juce::SpinLock midiOutPendingLock;
    std::atomic<bool> midiOutPending { false };
    void releaseKey (int track, int pitch);
    int chooseLayer (int padIndex, const PadState& pad, float velocity);
    struct Voice;
    Voice* startVoice (const SamplePtr& s, const PadState* pad, float gain, int padIndex, float start = 0.0f, float end = 1.0f,
                       int keysTrack = -1, double semis = 0.0, juce::int64 gate = 0);
    void scheduleKeys (double ppq0, double ppqPerSample, int numSamples, Hit* hits, int& numHits, int maxHits);
    std::vector<Keys::NotesPtr> noteRegistry;    // message thread: keeps every list alive until nothing uses it

    // Live-recorded keys (audio thread -> message thread)
    struct KeyDown { int track = -1; double ppq = -1.0; float vel = 0.0f; int pattern = 0; double origin = 0.0; };
    KeyDown keyDown[128];
    struct KeyRec { int track, pattern, pitch; double on, off; float vel; };
    juce::AbstractFifo keyRecFifo { 256 };
    KeyRec keyRecBuf[256];
    void renderVoices (juce::AudioBuffer<float>& buffer, int start, int count);
    void scheduleSequencer (double ppq0, double ppqPerSample, int numSamples, Hit* hits, int& numHits, int maxHits);
    // One pattern's drum steps from 'origin' (step 0) for at most maxK steps (-1 = forever), hits inside [ppq0, ppq1).
    void schedulePatternSteps (const PatternData& pat, double origin, long long maxK, long long seed,
                               double ppq0, double ppqPerSample, int numSamples, Hit* hits, int& numHits, int maxHits);
    void scheduleLanes (const PatternData& pat, double origin, double until, double ppq0, double ppqPerSample, int numSamples,
                        Hit* hits, int& numHits, int maxHits, bool showPlayhead);
    void songBlock (double ppq0, double ppq1);   // song mode: which row plays now; stops at the end if not looping

    // 0..99, fixed for a given step occurrence (so a ratchet's repeats agree), different every loop.
    uint64_t rollSeed = (uint64_t) juce::Random::getSystemRandom().nextInt64();
    int stepRoll (long long k, int pad) const
    {
        uint64_t h = (uint64_t) k * 0x9E3779B97F4A7C15ull ^ ((uint64_t) pad + 1) * 0xC2B2AE3D27D4EB4Full ^ rollSeed;
        h ^= h >> 31; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 29;
        return (int) (h % 100);
    }

    std::shared_ptr<const PadState> pads[PadLayout::numPads];
    std::atomic<int> noteToPad[128];             // incoming note -> pad (-1 = none); MIDI learn edits this
    int defaultNoteToPad[128];                   // the TempoPAD layout (its Easy-mode SysEx always uses this)

    // Roll (audio thread only): pads currently held down
    struct Held { bool on = false; float vel = 0.0f; double pressPpq = -1.0; double nextSample = 0.0; };
    Held held[PadLayout::numPads];
    juce::int64 sampleClock = 0;

    // Capture: the most recent pad hits played while the sequencer runs (audio thread writes, editor reads)
    struct CapHit { std::atomic<double> ppq { 0.0 }; std::atomic<int> pad { 0 }; std::atomic<float> vel { 0.0f }; };
    static constexpr int capSize = 1024;
    CapHit capLog[capSize];
    std::atomic<uint32_t> capCount { 0 };
    std::atomic<double> lastPpqEnd { -1.0 };     // transport position at the end of the last block, -1 = stopped

    // voices
    struct Voice
    {
        SamplePtr sample;          // keeps sample alive while playing
        double pos = 0.0, step = 1.0;
        double regionStart = 0.0, regionEnd = 0.0;
        bool reverse = false;
        double fadeOut = 64.0;     // source samples faded at the region's end
        float gainL = 0.0f, gainR = 0.0f;
        int pad = -1, choke = 0;
        // envelope: ADSR segments (stage) plus a separate quick fade (releasing) for choke, steal and stop
        enum Stage : uint8_t { stAttack, stDecay, stSustain, stRelease };
        float env = 0.0f;
        uint8_t stage = stSustain;
        double segT = 0.0, segInc = 0.0, decInc = 0.0, relInc = 0.0;
        float segFrom = 0.0f, segTo = 0.0f, segK = 0.0f, segDen = 1.0f;
        float sustainLvl = 1.0f, kD = 0.0f, kR = 0.0f;
        bool releasing = false;
        float releaseCoef = 0.0f;
        // filter (TPT state-variable lowpass)
        bool filterOn = false;
        float fg = 0, fk = 0, fa1 = 0, fa2 = 0, fa3 = 0;
        float ic1[2] {}, ic2[2] {};
        bool active = false;
        // Keys notes
        int keysTrack = -1, keysPitch = 0;
        juce::int64 startedAt = 0;             // troubleshooting log: when it started, whether its release was logged
        bool loggedRelease = false;
        juce::int64 gateLeft = 0;              // >0 counts down to the note-off, -1 = held, 0 = none
        double baseStep = 1.0, stepTarget = 1.0;
        float glideCoef = 0.0f;
        // Scratch pads: the record. Without a hand on it the motor turns it at `motor` (source samples per
        // output sample); a hand drags it towards `target`, smoothed twice (h1, h2) so it feels heavy.
        bool scratch = false, hand = false;
        double rate = 0.0, motor = 1.0;
        double target = 0.0, targetInc = 0.0, h1 = 0.0, h2 = 0.0;
        int targetLeft = 0;                    // samples left to glide the target over (spreads a block's move)
        double idle = 0.0;                     // seconds parked at an end with no hand on it
        float cutAmp = 1.0f;
        float dcX[2] {}, dcY[2] {};            // DC blocker: a stopped record is silent, not a held level
        // time stretch (slot < 0 = ordinary tape-style playback)
        TimeStretch::Cursor stretch;
        float stretchManual = 1.0f, stretchSrcBpm = 0.0f;   // stretchSrcBpm > 0 = follows the host tempo
        void release (double sr, double ms = 4.0) { releasing = true; releaseCoef = (float) std::exp (-1.0 / (ms * 0.001 * sr)); }
        void beginSegment (uint8_t st, float from, float to, float k, double inc)
        {
            stage = st; segT = 0.0; segInc = inc; segFrom = from; segTo = to; segK = k;
            segDen = std::abs (k) < 1.0e-3f ? 1.0f : std::exp (k) - 1.0f;
        }
        void noteOff() { if (! releasing && stage != stRelease) beginSegment (stRelease, env, 0.0f, kR, relInc); }
    };
    static constexpr int maxVoices = 128;
    Voice voices[maxVoices];

    // Scratch (audio thread)
    std::atomic<double> scratchUiMove { 0.0 };   // editor's platter movement since the last block, seconds
    double deckMidiMove[Decks::numDecks] {}; bool deckMidiHand[Decks::numDecks] {};   // learned platters, per deck
    bool scratchCutNote = false;                 // learned cut note held
    float scratchFader = 1.0f;                   // learned cut fader
    float scratchCutTarget = 1.0f;               // this block's cut (all Scratch voices)
    float scratchCutCoef = 0.0f, scratchHandCoef = 0.0f, scratchMotorCoef = 0.0f, scratchDcR = 0.999f;
    // pad mixer (audio thread)
    bool mixerPad (int pad);
    void mixerGlide (int numSamples);
    void mixerSet (int column, float v);
    float mixerTarget[mixCount] {}, mixerStep[mixCount] {};
    bool mixerMoving[mixCount] {};
    bool scratchMidi (const juce::MidiMessage&, int pos);   // true = the message was a scratch control
    void scratchBlock (int numSamples);          // before rendering: hand, moves and cut for the deck
    Voice* deckVoice();
    void renderScratch (Voice&, float* L, float* R, int count);
    double hostRate = 44100.0;
    double blockBpm = 120.0;                 // tempo for this block (audio thread), drives synced stretch
    TimeStretch::Pool stretchPool;           // prepared in prepareToPlay

    // per-pad round robin counters (audio thread only)
    int rrIndex[PadLayout::numPads] {};
    juce::Random rng;

    // sequencer runtime (audio thread only)
    double internalPpq = 0.0;
    bool wasInternalPlaying = false;
    uint8_t skipOnce[PadLayout::numPads][Seq::maxSteps] {};
    bool songActive = false;                     // this block plays the song (song mode on, rows in it, not ended)

    // editor -> audio requests (lock-free single-producer single-consumer)
    struct Request { int pad; float velocity; int track = -1; int pitch = 0; bool held = false; };
    juce::AbstractFifo reqFifo { 64 };
    Request reqBuf[64];
    struct Preview { SamplePtr sample; float start = 0, end = 1; bool shaped = false; PadState shape; };
    std::shared_ptr<const Preview> pendingPreview;
    std::atomic<bool> previewWaiting { false };

    // tap chop playback
    std::shared_ptr<const SampleData> tapSample;
    std::atomic<double> tapStartRequest { 0.0 };
    std::atomic<bool> tapRestart { false };
    double tapPlayPos = 0.0;
    juce::AbstractFifo tapFifo { 256 };
    TapEvent tapBuf[256];

    // recording
    juce::AudioBuffer<float> recBuffer;
    juce::AudioBuffer<float> inputCopy;
    double recRate = 44100.0;

    // The message thread holds an extra reference to every sample and every replaced pad snapshot,
    // so the audio thread never drops the last reference (never frees memory). A timer releases
    // them once nothing else is using them.
    std::shared_ptr<int> aliveToken = std::make_shared<int> (0);
    std::vector<SamplePtr> sampleCache;
    std::vector<PadPtr> retiredPads;
    std::vector<std::shared_ptr<const Preview>> retiredPreviews;

    // browser player
    SamplePtr playerSample;                        // read by the audio thread with atomic_load
    SamplePtr playerHold;                          // message thread's reference to the current one
    std::vector<SamplePtr> playerRetired;
    std::atomic<bool> playerPlaying { false }, playerLoop { false }, playerStopReq { false };
    std::atomic<double> playerSeekReq { -1.0 };    // in source frames; -1 = none
    std::atomic<double> playerPosOut { 0.0 };      // current position, source frames
    double playerPos = 0.0;                        // audio thread
    float playerAmp = 0.0f;                        // audio thread: fade in/out gain

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PadRomplerProcessor)
};
