#pragma once
// Song sections (intro, verse, chorus, bridge, outro...) found by the All-In-One music structure model
// (Taejun Kim and Juhan Nam, "All-In-One Metrical and Functional Structure Analysis with Neighborhood
// Attentions on Demixed Audio", WASPAA 2023; code and weights MIT licensed, see ThirdParty/allin1/LICENSE).
// This is a plain C++ port of its inference: the same spectrogram, the same network, the same
// post-processing. It reads the four Demucs stems (bass, drums, other, vocals) at 44.1 kHz.
// No JUCE in here, so it can be tested on its own.

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace SongSections
{
    constexpr int sampleRate = 44100;
    constexpr int fps = 100;                 // spectrogram frames per second (hop 441)
    constexpr int numBins = 81;              // log-filtered bands
    constexpr int numInstruments = 4;        // bass, drums, other, vocals (in this order)
    constexpr int numLabels = 10;

    enum Label { start = 0, end, intro, outro, breakdown, bridge, inst, solo, verse, chorus };
    const char* labelName (int label);       // "Intro", "Verse"... (display names)

    // The trained models (an ensemble of folds), read from the weights file.
    struct Weights;
    std::shared_ptr<const Weights> loadWeights (const void* data, size_t bytes, std::string* error = nullptr);
    int numModels (const Weights&);

    // One stem, mono, 44.1 kHz -> frames x numBins log spectrogram (frame-major).
    std::vector<float> spectrogram (const float* mono, size_t numSamples, int& numFrames);

    struct Activations
    {
        int frames = 0;
        std::vector<float> beat, downbeat, section;   // logits, one per frame
        std::vector<float> function;                  // logits, numLabels x frames (label-major)
    };

    // Run the network on the four stems' spectrograms (each frames x numBins, same frame count).
    // `progress` (0..1) may return false to stop (then the result is empty). Uses up to `threads` threads.
    Activations run (const Weights&, const std::array<const float*, numInstruments>& specs, int frames,
                     int threads = 1, std::function<bool (float)> progress = {});

    struct Section
    {
        double start = 0.0, end = 0.0;       // seconds
        int label = intro;
    };

    // All-In-One's own post-processing: boundaries from peaks of the section activation, each part
    // labelled by its average function probabilities.
    std::vector<Section> sections (const Activations&);
}
