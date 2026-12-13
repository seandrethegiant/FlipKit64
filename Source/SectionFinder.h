#pragma once
#include "Decks.h"
#include "SongSections.h"

// Finds a track's sections (intro, verse, chorus, bridge...) from its stems with the All-In-One model
// (SongSections), then tidies them onto the beat grid for the decks.
namespace SectionFinder
{
    struct Part
    {
        double start = 0.0;                  // seconds, on a bar when the track has a tempo
        int label = SongSections::intro;
    };

    // The model, bundled with FlipKit64 (loaded once). nullptr if it couldn't be read.
    std::shared_ptr<const SongSections::Weights> model();

    // Runs the model on the stems (any sample rate; a few seconds to a minute). `progress` (0..1)
    // returns false to stop: then the result is empty. bpm / beatOffset: the deck's grid, for snapping.
    std::vector<Part> find (const Decks::StemSet& stems, double bpm, double beatOffset,
                            std::function<bool (float)> progress = {});

    // The model's parts made tidy: starts moved onto the nearest bar, parts shorter than a bar folded into
    // their neighbour, and the "start" / "end" silence folded into the intro / outro.
    std::vector<Part> tidy (const std::vector<SongSections::Section>&, double bpm, double beatOffset);

    juce::String name (int label);                       // Intro, Verse, Chorus...
    juce::String shortName (int label);                  // for small spaces: Int, V, Ch...
    juce::Colour colour (int label);
    // "Verse 2": which one of its kind a part is (counting from 1)
    juce::String numberedName (const std::vector<Part>&, int index);
}
