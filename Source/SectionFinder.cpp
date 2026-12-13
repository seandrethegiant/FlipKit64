#include "SectionFinder.h"
#include "PluginProcessor.h"
#include "FlipKitModels.h"
#include <thread>

using namespace juce;

namespace SectionFinder
{
std::shared_ptr<const SongSections::Weights> model()
{
    static std::shared_ptr<const SongSections::Weights> w = []
    {
        std::string error;
        auto m = SongSections::loadWeights (FlipKitModels::allinone16_bin, (size_t) FlipKitModels::allinone16_binSize, &error);
        if (m == nullptr) { DBG ("Section model: " << error); }
        ignoreUnused (error);
        return m;
    }();
    return w;
}

namespace
{
    // a stem as mono at 44.1 kHz (the model's rate)
    std::vector<float> mono44 (const SampleData& s)
    {
        const auto& a = s.audio;
        const int n = a.getNumSamples(), chans = jmax (1, a.getNumChannels());
        std::vector<float> m ((size_t) n);
        for (int c = 0; c < chans; ++c)
        {
            const float* x = a.getReadPointer (jmin (c, a.getNumChannels() - 1));
            for (int i = 0; i < n; ++i) m[(size_t) i] += x[i] / (float) chans;
        }
        if (std::abs (s.sampleRate - SongSections::sampleRate) < 1.0 || n < 2) return m;
        const double step = s.sampleRate / SongSections::sampleRate;
        std::vector<float> out ((size_t) ((double) n / step));
        for (size_t i = 0; i < out.size(); ++i)
        {
            const double p = (double) i * step;
            const int j = (int) p;
            const float f = (float) (p - j);
            out[i] = j + 1 < n ? m[(size_t) j] + f * (m[(size_t) j + 1] - m[(size_t) j]) : m[(size_t) jmin (j, n - 1)];
        }
        return out;
    }
}

std::vector<Part> find (const Decks::StemSet& stems, double bpm, double beatOffset, std::function<bool (float)> progress)
{
    auto w = model();
    for (auto& s : stems.stem) if (s == nullptr) return {};
    if (w == nullptr) return {};

    // the model's four stems: bass, drums, other (here: other + guitar + piano), vocals
    std::vector<float> ins[SongSections::numInstruments];
    ins[0] = mono44 (*stems.stem[Decks::bass]);
    ins[1] = mono44 (*stems.stem[Decks::drums]);
    ins[2] = mono44 (*stems.stem[Decks::other]);
    for (int extra : { (int) Decks::guitar, (int) Decks::piano })
    {
        const auto e = mono44 (*stems.stem[extra]);
        for (size_t i = 0; i < jmin (ins[2].size(), e.size()); ++i) ins[2][i] += e[i];
    }
    ins[3] = mono44 (*stems.stem[Decks::vocals]);
    size_t len = ins[0].size();
    for (auto& v : ins) len = jmin (len, v.size());
    if (len < (size_t) SongSections::sampleRate * 4) return {};             // too short to have sections

    if (progress && ! progress (0.0f)) return {};
    std::vector<float> specs[SongSections::numInstruments];
    int frames[SongSections::numInstruments] {};
    {
        std::vector<std::thread> t;
        for (int k = 0; k < SongSections::numInstruments; ++k)
            t.emplace_back ([&, k] { specs[k] = SongSections::spectrogram (ins[k].data(), len, frames[k]); });
        for (auto& th : t) th.join();
    }
    if (progress && ! progress (0.1f)) return {};
    std::array<const float*, SongSections::numInstruments> in;
    for (int k = 0; k < SongSections::numInstruments; ++k) in[(size_t) k] = specs[k].data();
    const int threads = jmax (1, (int) std::thread::hardware_concurrency() - 1);
    const auto act = SongSections::run (*w, in, frames[0], threads,
                                        [&] (float p) { return ! progress || progress (0.1f + 0.9f * p); });
    if (act.frames == 0) return {};
    return tidy (SongSections::sections (act), bpm, beatOffset);
}

std::vector<Part> tidy (const std::vector<SongSections::Section>& raw, double bpm, double beatOffset)
{
    std::vector<Part> parts;
    if (raw.empty()) return parts;
    const double bar = bpm >= 20.0 ? Decks::Grid::beatsPerBar * Decks::Grid::beatLen (bpm) : 0.0;
    const double minLen = bar > 0.0 ? bar * 0.99 : 4.0;
    const double songEnd = raw.back().end;
    for (auto& s : raw)
    {
        double start = s.start;
        if (bar > 0.0 && start > 0.0) start = jmax (0.0, beatOffset + std::round ((start - beatOffset) / bar) * bar);
        int label = s.label;
        if (label == SongSections::start) label = SongSections::intro;   // silence before the music: part of the intro
        if (label == SongSections::end) label = SongSections::outro;     // and after it, of the outro
        if (! parts.empty() && start <= parts.back().start + 1e-6) { parts.back().label = label; continue; }   // snapped onto the last one
        parts.push_back ({ start, label });
    }
    if (! parts.empty()) parts.front().start = 0.0;
    // fold parts shorter than a bar into the one before (the first into the one after)
    for (size_t i = 0; i < parts.size() && parts.size() > 1;)
    {
        const double end = i + 1 < parts.size() ? parts[i + 1].start : songEnd;
        if (end - parts[i].start >= minLen) { ++i; continue; }
        if (i == 0) { parts[1].start = 0.0; parts.erase (parts.begin()); }
        else parts.erase (parts.begin() + (long) i);
    }
    return parts;
}

String name (int label)
{
    switch (label)
    {
        case SongSections::intro:     return "Intro";
        case SongSections::verse:     return "Verse";
        case SongSections::chorus:    return "Chorus";
        case SongSections::bridge:    return "Bridge";
        case SongSections::breakdown: return "Break";
        case SongSections::inst:      return "Instrumental";
        case SongSections::solo:      return "Solo";
        case SongSections::outro:     return "Outro";
        case SongSections::start:     return "Intro";
        case SongSections::end:       return "Outro";
        default:                      return "Part";
    }
}

String shortName (int label)
{
    switch (label)
    {
        case SongSections::verse:  return "V";
        case SongSections::chorus: return "Ch";
        case SongSections::bridge: return "Br";
        case SongSections::breakdown: return "Bk";
        case SongSections::inst:   return "Ins";
        case SongSections::solo:   return "So";
        case SongSections::outro: case SongSections::end: return "Out";
        default:                   return "In";
    }
}

Colour colour (int label)
{
    switch (label)
    {
        case SongSections::verse:     return Colour (0xff3d7bd9);
        case SongSections::chorus:    return Colour (0xffe0583a);
        case SongSections::bridge:    return Colour (0xff9b59d0);
        case SongSections::breakdown: return Colour (0xff2fb38a);
        case SongSections::inst:      return Colour (0xff47a85a);
        case SongSections::solo:      return Colour (0xffd9b43a);
        default:                      return Colour (0xff6a7c90);       // intro, outro
    }
}

String numberedName (const std::vector<Part>& parts, int index)
{
    if (! isPositiveAndBelow (index, (int) parts.size())) return {};
    const int label = parts[(size_t) index].label;
    int count = 0, nth = 0;
    for (int i = 0; i < (int) parts.size(); ++i)
        if (parts[(size_t) i].label == label) { ++count; if (i <= index) nth = count; }
    return name (label) + (count > 1 ? " " + String (nth) : String());
}
}
