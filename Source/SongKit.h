#pragma once
// Song -> kit (0.9.16): one action that turns a whole song into a playable kit.
//
//   1. the song is split into its six stems (or the stems from an earlier split are reused),
//   2. its tempo, beat grid and sections (intro, verse, chorus...) are worked out (or reused),
//   3. you pick a section, and
//   4. each stem's bars from that section go on a row of pads (one bar per pad, top row first:
//      drums, bass, vocals, other, guitar, piano), and the two bottom rows get single drum hits
//      cut from the drum stem, from the lowest (kicks) to the brightest (hats).
//
// Bar pads are time-stretched in sync with the project's tempo, so a bar of the song is a bar of
// your beat. Each stem row is its own choke group, so a new bar cuts the one before it, like an MPC chop.
// Near-silent bars are left empty, so a pad's place still tells you which bar it is.
#include "Common.h"
#include "Decks.h"
#include "SectionFinder.h"

namespace SongKit
{
    constexpr int maxBars = 8;                         // a row of pads
    constexpr int numStemRows = 6;
    constexpr int maxHits = 16;                        // the two bottom rows
    constexpr float silentDb = -45.0f;                 // a bar quieter than this (RMS) is left off

    // Top-to-bottom stem order on the pads, as Decks / StemSeparator stem indexes.
    constexpr int rowStem[numStemRows] = { Decks::drums, Decks::bass, Decks::vocals, Decks::other, Decks::guitar, Decks::piano };
    juce::String stemTitle (int stem);                 // "Drums", "Bass"...

    // Pads of a screen row (0 = top), left to right.
    std::vector<int> rowPads (int row);

    // The first downbeat at or after `seconds` (bars of 4 beats from the grid's downbeat).
    double barAtOrAfter (double seconds, double bpm, double downbeat);

    // Bars of a section, in seconds: from its first downbeat, up to `maxBars`, not past `endSec`.
    std::vector<std::pair<double, double>> sectionBars (double startSec, double endSec, double bpm, double downbeat, int maxBarsWanted = maxBars);

    // RMS level in dB of [start, end) samples (all channels). -100 for an empty range.
    float rmsDb (const juce::AudioBuffer<float>& a, int start, int end);

    // Single drum hits in [start, end) of a drum stem: [hitStart, hitEnd) in samples, sorted from the
    // darkest (kicks) to the brightest (hats), at most `count`, spread across that range when there are more.
    struct Hit { int start = 0, end = 0; float brightness = 0.0f; };
    std::vector<Hit> pickHits (const SampleData& drums, int start, int end, int count = maxHits);
    juce::String hitName (const Hit&, int number);     // "Hit 3 (low)"

    // What the background step found: the song's grid, its sections and its six stems.
    struct Prepared
    {
        juce::File track;
        double seconds = 0.0;
        Decks::Analysis analysis;
        std::vector<SectionFinder::Part> parts;
        Decks::StemsPtr stems;
        bool analysisIsNew = false, partsAreNew = false;   // to remember with the track
        bool plainBlocks = false;                          // no sections found: the song in 8-bar blocks instead
    };

    // "Chorus 2  -  1:12, bar 33, 16 bars"
    juce::String sectionLabel (const Prepared&, int index);
    juce::String sectionName (const Prepared&, int index);   // "Chorus 2", or "Bars 9-16" without sections
    double sectionEnd (const Prepared&, int index);

    // Loads the stems, works out what isn't known yet (grid, sections), in the background with a progress
    // window and Cancel. onDone runs on the message thread (not on cancel). Only one runs at a time.
    void prepare (PadRomplerProcessor&, SamplePtr track, const juce::Array<juce::File>& stemFiles,
                  const Decks::Analysis* knownGrid, const std::vector<SectionFinder::Part>* knownParts,
                  std::function<void (const juce::String& error, const Prepared&)> onDone);
    bool busy();
    void cancelAndWait();                              // editor closing

    // Writes each stem's bars of the section into  Recordings/Edits/<song> kit/  and puts them on the pads
    // (replacing the whole kit). Message thread. Returns a line for the status bar, or an error.
    struct Result { juce::String message, error; int barPads = 0, hitPads = 0, silent = 0; juce::File folder; };
    Result build (PadRomplerProcessor&, const Prepared&, int sectionIndex);
}
