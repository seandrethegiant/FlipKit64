#pragma once
// Decks: two whole tracks side by side, like a pair of turntables and a mixer, for mashups.
//
// Each deck plays like a record: Play spins it up, Stop brakes it down, and a hand on the platter
// scratches it (tape-style, any speed, either way). Once it's at speed it is time-stretched, so its
// tempo can follow the master tempo without changing its key (keylock), and Sync keeps its beats
// in phase with the master clock. A crossfader, a volume and a DJ filter per deck mix the two.
//
// The editor sets the std::atomics; everything else runs on the audio thread.
#include <juce_audio_utils/juce_audio_utils.h>
#include "TimeStretch.h"
#include <atomic>
#include <memory>
#include <vector>

struct SampleData;
using SamplePtr = std::shared_ptr<const SampleData>;

namespace Decks
{
    constexpr int numDecks = 2;
    constexpr double startMs = 30.0;       // Play: the platter gets up to speed this quickly
    constexpr double brakeMs = 140.0;      // Stop: and slows down like a turntable's brake
    constexpr double maxTempo = 2.0;       // tempo can go from half to double
    constexpr int sub = 64;                // rendering steps: a mode change or jump fades over one step

    // Stems, in the stem splitter's order. A deck with stems plays them (summed) instead of the track,
    // each through its own stretcher so a mute is instant.
    constexpr int numStems = 6;
    enum Stem { drums = 0, bass, other, vocals, guitar, piano };
    struct StemSet { SamplePtr stem[numStems]; };
    using StemsPtr = std::shared_ptr<const StemSet>;

    // Crossfader gains for deck A and B. x: 0 = all A, 1 = all B.
    // Smooth: both full in the middle, each fading out over its far half. Scratch: a sharp cut at the very ends.
    inline std::pair<float, float> crossfade (float x, bool scratchCurve)
    {
        x = juce::jlimit (0.0f, 1.0f, x);
        if (scratchCurve)
            return { juce::jlimit (0.0f, 1.0f, (1.0f - x) / 0.06f), juce::jlimit (0.0f, 1.0f, x / 0.06f) };
        return { juce::jmin (1.0f, 2.0f * (1.0f - x)), juce::jmin (1.0f, 2.0f * x) };
    }

    // Where in the beat the deck is compared to the master clock, in beats (-0.5 .. 0.5; + = deck is ahead).
    inline double phaseError (double deckBeat, double masterBeat)
    {
        double e = deckBeat - masterBeat;
        e -= std::floor (e + 0.5);
        return e;
    }

    // Beat grids. A grid is a tempo plus a downbeat (beat 1 of a bar, seconds); bars are 4 beats.
    namespace Grid
    {
        constexpr int beatsPerBar = 4;
        inline double beatLen (double bpm) { return 60.0 / bpm; }
        // the grid line nearest t
        inline double nearestBeat (double t, double bpm, double downbeat)
        {
            if (bpm < 20.0) return t;
            const double b = beatLen (bpm);
            return downbeat + std::round ((t - downbeat) / b) * b;
        }
        // beat 1 at (or, snapping, at the grid line nearest) t: returned as the earliest downbeat in the track (>= 0)
        inline double downbeatAt (double t, double bpm, double downbeat, bool snap)
        {
            if (bpm < 20.0) return juce::jmax (0.0, t);
            const double at = snap ? nearestBeat (t, bpm, downbeat) : t;
            const double bar = beatLen (bpm) * beatsPerBar;
            return at - std::floor (at / bar) * bar;
        }
        // change the tempo while the grid line nearest t stays where it is (the lines you're looking at don't move)
        inline double stretchAround (double t, double bpm, double downbeat, double newBpm)
        {
            if (bpm < 20.0 || newBpm < 20.0) return downbeat;
            const double k = std::round ((t - downbeat) / beatLen (bpm));
            const double anchor = downbeat + k * beatLen (bpm);
            const double d = anchor - k * beatLen (newBpm);
            const double bar = beatLen (newBpm) * beatsPerBar;
            return d - std::floor (d / bar) * bar;
        }
        // "12.3": bar 12, beat 3 (counting from the downbeat as 1.1); "-" before it
        inline juce::String barBeat (double t, double bpm, double downbeat)
        {
            if (bpm < 20.0) return "-";
            const double n = std::floor ((t - downbeat) / beatLen (bpm) + 1.0e-6);
            if (n < 0) return "-";
            return juce::String ((int) (n / beatsPerBar) + 1) + "." + juce::String ((int) std::fmod (n, (double) beatsPerBar) + 1);
        }
    }

    // Track analysis (any thread): tempo, where the first beat falls (seconds) so Sync can line beats up,
    // and the key (0..11 = C..B major, 12..23 = C..B minor, -1 = couldn't tell).
    struct Analysis { double bpm = 0.0, beatOffset = 0.0; int key = -1; };
    Analysis analyse (const SampleData& s);
    double findBeatOffset (const SampleData& s, double bpm);
    int detectKey (const SampleData& s);

    // Keys: names, the Camelot wheel (8A = A minor, 8B = C major...) and which keys mix well.
    juce::String keyName (int key, int shift = 0);      // "A minor", shifted by semitones
    juce::String camelot (int key, int shift = 0);      // "8A"
    int camelotNumber (int key);                        // 1..12, 0 = unknown
    bool keysFit (int a, int b);                        // same key, its relative, or one step round the wheel
    // Tempos that mix: within `tolerance` of each other, also counting half / double time.
    bool tempoFits (double a, double b, double tolerance = 0.06);

    // Mashups: how well track B goes with track A, played at A's tempo.
    struct MashupFit
    {
        float score = 0.0f;        // 0..100
        double stretch = 0.0;      // how much B is sped up (+) or slowed down (-) at A's tempo: 0.02 = 2 %
        double tempoMul = 1.0;     // B counted at double (2) or half (0.5) time to get there
        int keyShift = 0;          // semitones to move B (with keylock) so the keys fit
        bool sameKey = false;      // the same key or its relative major / minor (else one step round the wheel)
    };
    constexpr double mashupMaxStretch = 0.08;
    // False when they don't fit: more than 8 % apart (counting half / double time), or keys that don't fit
    // even with B moved up to 2 semitones. Unknown tempo or key never fits.
    bool mashupFit (double bpmA, int keyA, double bpmB, int keyB, MashupFit& out);
    juce::String mashupKeyText (int keyA, int keyB, const MashupFit&);   // "8A + 9A", "8A + 7B (B +1)"

    // Tap tempo: tap along with the beat. Gives the tempo and when the beats fall.
    struct TapTempo
    {
        std::vector<double> taps;                       // seconds
        bool tap (double now);                          // true once there are enough taps for a tempo
        double bpm() const;
        double beatPhase() const;                       // where the beats fall: first tap's grid, modulo a beat
        double lastTap() const { return taps.empty() ? 0.0 : taps.back(); }
        void reset() { taps.clear(); }
        static constexpr double gap = 2.0;              // a pause this long starts a new count
        static constexpr int keep = 8;                  // average over the last few taps
    };

    struct Deck
    {
        // ---- set by the editor
        std::atomic<bool> playing { false };
        std::atomic<bool> sync { false };          // tempo follows the master, beats stay in phase
        std::atomic<bool> keylock { true };        // tempo changes keep the key (off = like vinyl: faster is higher)
        std::atomic<float> pitch { 0.0f };         // tempo fader when Sync is off: +0.08 = 8 % faster
        std::atomic<int> key { 0 };                // semitones up or down (with keylock)
        std::atomic<float> volume { 0.8f };
        std::atomic<float> filter { 0.0f };        // -1 = low-pass all the way .. 0 = off .. +1 = high-pass all the way
        std::atomic<double> bpm { 0.0 };           // the track's own tempo (0 = unknown: Sync can't follow)
        std::atomic<double> beatOffset { 0.0 };    // the grid's downbeat (beat 1 of a bar), seconds
        std::atomic<bool> gridLocked { false };    // the grid is right: no more edits (TAP, x2, slide...)
        std::atomic<double> cue { 0.0 };           // seconds
        std::atomic<int> trackKey { -1 };          // the track's own key (analysis), for showing and matching
        std::atomic<double> seekReq { -1.0 };      // editor: jump here (seconds), -1 = none
        std::atomic<int> searchBeats { 0 };        // search knob / mouse wheel: move this many beats (whole beats, so a synced deck stays in time)

        // The song's sections (intro, verse, chorus...: SongSections, from the stems), each starting on a bar.
        static constexpr int maxSections = 64;
        std::atomic<int> numSections { 0 };
        std::atomic<double> sectionStart[maxSections] {};
        std::atomic<int> sectionLabel[maxSections] {};
        void setSections (const std::vector<std::pair<double, int>>& startAndLabel);   // editor
        int sectionAt (double seconds) const;      // the section playing at this time (-1 = none)
        std::atomic<int> sectionJumps { 0 };       // section knob: move this many sections (keeping the place in the bar)
        std::atomic<int> sectionGoto { -1 };       // editor: go to this section (keeping the place in the bar)

        // hot cues (seconds, -1 = not set) and the loop (seconds; plays from in to out and round again)
        static constexpr int numHotCues = 8;
        std::atomic<double> hotCue[numHotCues] { -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0 };
        std::atomic<bool> looping { false };
        std::atomic<double> loopIn { 0.0 }, loopOut { 0.0 };
        std::atomic<int> loopBeats { 0 };          // the loop's length in beats (0 = not a beat loop)
        std::atomic<bool> hand { false };          // editor: the mouse is holding the platter
        void move (double seconds);                // editor: the platter turned by this much audio

        std::atomic<bool> stemOn[numStems] { true, true, true, true, true, true };   // false = muted
        std::atomic<float> vocalLevel { 1.0f };    // stem faders (the pad mixer): the vocals...
        std::atomic<float> musicLevel { 1.0f };    // ...and everything else
        float stemTarget (int s) const
        {
            return stemOn[s].load() ? (s == vocals ? vocalLevel.load() : musicLevel.load()) : 0.0f;
        }

        // ---- the track and its stems (message thread). A new track clears the stems.
        void setTrack (SamplePtr s);
        SamplePtr track() const { return held; }
        void setStems (StemsPtr s);
        StemsPtr stems() const { return heldStems; }
        std::atomic<bool> stemsLive { false };     // the audio thread is playing stems

        // ---- read by the editor
        std::atomic<double> posSec { 0.0 };        // where the record is
        std::atomic<double> tempoNow { 0.0 };      // its tempo as heard (BPM), 0 if unknown
        std::atomic<float> level { 0.0f };         // peak output, for a meter
        std::atomic<bool> atSpeed { false };       // playing, keylocked and synced if asked
        std::atomic<float> phase { 0.0f };         // phase error to the master, beats (synced decks)
        std::atomic<bool> live { false };          // has a track

    private:
        friend class Engine;
        SamplePtr held;                            // message thread's reference
        std::vector<SamplePtr> retired;            // old tracks, freed once the audio thread lets go
        std::shared_ptr<const SampleData> shared;  // what the audio thread picks up (atomic_load)
        std::atomic<int> loads { 0 };
        std::atomic<double> uiMove { 0.0 };
        StemsPtr heldStems, sharedStems;
        std::vector<StemsPtr> retiredStems;
        std::atomic<int> stemLoads { 0 };

        // audio thread
        SamplePtr cur;
        int seenLoads = 0;
        StemsPtr curStems;
        int seenStemLoads = 0;
        double posRate = 0.0;                      // the sample rate d.pos counts in (track or stems)
        float stemGain[numStems] { 1, 1, 1, 1, 1, 1 };
        TimeStretch::Cursor cursors[numStems];     // one per source (the track uses the first)
        double pos = 0.0;                          // heard position, source frames
        double rate = 0.0;                         // tape speed now (source frames per output frame)
        enum Mode { tape, stretch } mode = tape;
        TimeStretch::Pool pool;
        bool wasPlaying = false, wasSync = false, alignPending = false, alignBars = false, handNow = false;
        double gridSeen = -1.0;                    // offset + tempo last used: an edit re-lines the bars up
        double h1 = 0.0, h2 = 0.0, target = 0.0;
        float dcX[2] {}, dcY[2] {}, ic1[2] {}, ic2[2] {};
        float cutAmp = 1.0f;
    };

    class Engine
    {
    public:
        Deck deck[numDecks];
        std::atomic<float> crossfader { 0.5f };    // 0 = A .. 1 = B
        std::atomic<bool> scratchCurve { false };  // sharp crossfader for cuts
        std::atomic<int> focus { -1 };             // deck the learned platter and Cut move (-1 = the pads)
        std::atomic<bool> quantize { true };       // cues, seeks and jumps land on the beat grid

        // Hot cues and loops (any thread: they only set the deck's atomics)
        void hotCue (int deck, int index);         // not set: set it here (on the beat with Quantize); set: jump there and play
        void clearHotCue (int deck, int index);
        void loop (int deck, int beats);           // a loop of this many beats from here (on the beat); the same size again: off
        void exitLoop (int deck);
        double snapped (const Deck&, double seconds) const;   // on the nearest beat, with Quantize
        void search (int deck, int beats);         // move the deck by whole beats from where it is (half a second a beat without a tempo)
        void sectionJump (int deck, int sections); // to the next / previous section(s); back goes to this one's start first
        static constexpr double searchSecondsPerBeatNoTempo = 0.5;

        void prepare (double hostRate);            // message thread, before audio
        void collectGarbage();                     // message thread: free tracks the audio thread has let go
        bool anyLive() const;

        // Mix the decks into L / R. `running` = a transport is playing (masterBeat0 is its beat);
        // otherwise the decks keep their own clock at masterBpm. midiMove / midiHand / cut: learned controls
        // (they act on the focused deck).
        void render (float* L, float* R, int n, bool running, double masterBeat0, double masterBpm,
                     const double* midiMove, const bool* midiHand, float cutTarget);   // learned platters: per deck

        double clockBeat() const { return freeBeat; }

    private:
        void renderDeck (Deck&, int index, float* L, float* R, int n, double beat0, double beatsPerSample,
                         double masterBpm, double move, bool hand, float cutTarget, float xGain);
        double hostRate = 48000.0;
        double freeBeat = 0.0;                     // the decks' own clock when nothing else is playing
        float startCoef = 0, brakeCoef = 0, handCoef = 0, dcR = 0.999f, cutCoef = 0;
        std::vector<float> tmpL, tmpR;
    };
}
