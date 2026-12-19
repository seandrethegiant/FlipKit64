#include "SongKit.h"
#include "SamplerPage.h"

using namespace juce;

namespace SongKit
{
String stemTitle (int stem)
{
    switch (stem)
    {
        case Decks::drums:  return "Drums";
        case Decks::bass:   return "Bass";
        case Decks::vocals: return "Vocals";
        case Decks::guitar: return "Guitar";
        case Decks::piano:  return "Piano";
        default:            return "Other";
    }
}

std::vector<int> rowPads (int row)
{
    std::vector<int> v;
    if (! isPositiveAndBelow (row, PadLayout::rows)) return v;
    for (int c = 0; c < PadLayout::cols; ++c) v.push_back (PadLayout::padIndex (row, c));
    return v;
}

double barAtOrAfter (double seconds, double bpm, double downbeat)
{
    if (bpm < 20.0) return seconds;
    const double bar = Decks::Grid::beatsPerBar * Decks::Grid::beatLen (bpm);
    return downbeat + std::ceil ((seconds - downbeat) / bar - 0.02) * bar;    // a hair early still counts as on the bar
}

std::vector<std::pair<double, double>> sectionBars (double startSec, double endSec, double bpm, double downbeat, int wanted)
{
    std::vector<std::pair<double, double>> out;
    if (bpm < 20.0 || endSec <= startSec) return out;
    const double bar = Decks::Grid::beatsPerBar * Decks::Grid::beatLen (bpm);
    double t = jmax (0.0, barAtOrAfter (startSec, bpm, downbeat));
    while ((int) out.size() < wanted && t + bar <= endSec + bar * 0.02)
    {
        out.push_back ({ t, t + bar });
        t += bar;
    }
    return out;
}

float rmsDb (const AudioBuffer<float>& a, int start, int end)
{
    start = jmax (0, start);
    end = jmin (end, a.getNumSamples());
    if (end <= start || a.getNumChannels() == 0) return -100.0f;
    double sum = 0.0;
    for (int c = 0; c < a.getNumChannels(); ++c)
    {
        const float* x = a.getReadPointer (c);
        for (int i = start; i < end; ++i) sum += (double) x[i] * x[i];
    }
    const double ms = sum / ((double) (end - start) * a.getNumChannels());
    return Decibels::gainToDecibels ((float) std::sqrt (ms), -100.0f);
}

std::vector<Hit> pickHits (const SampleData& drums, int start, int end, int count)
{
    std::vector<Hit> hits;
    start = jmax (0, start);
    end = jmin (end, drums.audio.getNumSamples());
    if (end - start < 1024 || count <= 0) return hits;

    // the transient finder works on a whole sample: hand it just this range
    SampleData part;
    part.sampleRate = drums.sampleRate;
    part.audio.setSize (2, end - start);
    for (int c = 0; c < 2; ++c) part.audio.copyFrom (c, 0, drums.audio, jmin (c, drums.audio.getNumChannels() - 1), start, end - start);
    auto starts = SamplerPage::detectTransients (part, 0.6f);
    if (starts.empty()) return hits;

    const int maxLen = (int) (0.6 * drums.sampleRate), minLen = (int) (0.03 * drums.sampleRate);
    const float* l = part.audio.getReadPointer (0);
    const float* r = part.audio.getReadPointer (1);
    struct Cand { Hit h; float peak; };
    std::vector<Cand> cands;
    float loudest = 0.0f;
    for (size_t i = 0; i < starts.size(); ++i)
    {
        const int a = starts[i];
        const int b = jmin (a + maxLen, i + 1 < starts.size() ? starts[i + 1] : part.audio.getNumSamples());
        if (b - a < minLen) continue;
        // brightness: share of the hit's energy in its sample-to-sample changes (a rough spectral tilt).
        // Kicks are mostly slow movement (near 0), hats almost all fast (towards 1).
        double e = 0.0, d = 0.0;
        float peak = 0.0f, prev = 0.5f * (l[a] + r[a]);
        const int n = jmin (b - a, (int) (0.08 * drums.sampleRate));      // the attack and body, not the tail
        for (int k = a; k < a + n; ++k)
        {
            const float v = 0.5f * (l[k] + r[k]);
            e += (double) v * v;
            d += (double) (v - prev) * (v - prev);
            prev = v;
            peak = jmax (peak, std::abs (v));
        }
        if (e <= 1.0e-12) continue;
        const float bright = (float) jlimit (0.0, 1.0, d / (4.0 * e));
        cands.push_back ({ { start + a, start + b, bright }, peak });
        loudest = jmax (loudest, peak);
    }
    // drop ghost notes and bleed (quieter than -20 dB of the loudest hit)
    cands.erase (std::remove_if (cands.begin(), cands.end(), [loudest] (const Cand& c) { return c.peak < loudest * 0.1f; }), cands.end());
    std::sort (cands.begin(), cands.end(), [] (const Cand& x, const Cand& y) { return x.h.brightness < y.h.brightness; });

    const int n = (int) cands.size();
    if (n <= count) { for (auto& c : cands) hits.push_back (c.h); return hits; }
    // more than fit: spread the picks evenly from darkest to brightest, so kicks, snares and hats all get pads
    for (int k = 0; k < count; ++k)
        hits.push_back (cands[(size_t) roundToInt ((double) k * (n - 1) / (count - 1))].h);
    return hits;
}

String hitName (const Hit& h, int number)
{
    const char* kind = h.brightness < 0.04f ? "low" : (h.brightness < 0.2f ? "mid" : "high");
    return "Hit " + String (number) + " (" + kind + ")";
}

double sectionEnd (const Prepared& p, int index)
{
    if (! isPositiveAndBelow (index, (int) p.parts.size())) return 0.0;
    return index + 1 < (int) p.parts.size() ? p.parts[(size_t) index + 1].start : p.seconds;
}

String sectionName (const Prepared& p, int index)
{
    if (! p.plainBlocks) return SectionFinder::numberedName (p.parts, index);
    return "Bars " + String (index * maxBars + 1) + "-" + String ((index + 1) * maxBars);
}

String sectionLabel (const Prepared& p, int index)
{
    if (! isPositiveAndBelow (index, (int) p.parts.size())) return {};
    const double s = p.parts[(size_t) index].start, e = sectionEnd (p, index);
    const double bpm = p.analysis.bpm, off = p.analysis.beatOffset;
    const auto bars = sectionBars (s, e, bpm, off, 999);
    const int firstBar = bars.empty() ? 1 : (int) std::floor ((bars.front().first - off) / (Decks::Grid::beatsPerBar * Decks::Grid::beatLen (bpm)) + 0.5) + 1;
    const int m = (int) (s / 60.0);
    return sectionName (p, index) + "  -  " + String (m) + ":" + String ((int) s % 60).paddedLeft ('0', 2)
         + ", bar " + String (jmax (1, firstBar)) + ", " + String ((int) bars.size()) + (bars.size() == 1 ? " bar" : " bars");
}

// ------------------------------------------------------------------ the background step

namespace
{
    class Job;
    Job* current = nullptr;

    class Job : public ThreadWithProgressWindow
    {
    public:
        Job (PadRomplerProcessor& p, SamplePtr t, Array<File> files, const Decks::Analysis* grid,
             const std::vector<SectionFinder::Part>* parts, std::function<void (const String&, const Prepared&)> cb)
            : ThreadWithProgressWindow ("Song to kit", true, true, 30000, "Cancel"),
              proc (p), track (std::move (t)), stemFiles (std::move (files)), done (std::move (cb))
        {
            setStatusMessage ("Getting the song ready...");
            if (grid != nullptr) { known = *grid; haveGrid = true; }
            if (parts != nullptr) { knownParts = *parts; haveParts = true; }
            current = this;
        }

        ~Job() override { if (current == this) current = nullptr; }

        void run() override
        {
            out.track = track->file;
            out.seconds = track->audio.getNumSamples() / track->sampleRate;

            setStatusMessage ("Loading the stems...");
            auto set = std::make_shared<Decks::StemSet>();
            for (int s = 0; s < Decks::numStems; ++s)
            {
                if (threadShouldExit()) return;
                setProgress (0.05 * s);
                set->stem[s] = proc.readTrack (stemFiles[s]);
                if (set->stem[s] == nullptr) { error = "Couldn't read the stem " + stemFiles[s].getFileName(); return; }
            }
            out.stems = set;

            if (haveGrid && known.bpm >= 20.0) out.analysis = known;
            else
            {
                setStatusMessage ("Finding the tempo and the beat grid...");
                setProgress (0.32);
                out.analysis = Decks::analyse (*track);
                out.analysisIsNew = true;
            }
            if (threadShouldExit()) return;
            if (out.analysis.bpm < 20.0) { error = "Couldn't find this song's tempo, so it can't be cut into bars."; return; }

            if (haveParts && ! knownParts.empty()) out.parts = knownParts;
            else
            {
                setStatusMessage ("Finding the song's sections (intro, verse, chorus...)");
                out.parts = SectionFinder::find (*set, out.analysis.bpm, out.analysis.beatOffset, [this] (float f)
                {
                    setProgress (0.35 + 0.65 * f);
                    return ! threadShouldExit();
                });
                if (threadShouldExit()) return;
                out.partsAreNew = ! out.parts.empty();
            }
            if (out.parts.empty())        // no sections found: offer the song in plain 8-bar blocks instead
            {
                const double block = 8 * Decks::Grid::beatsPerBar * Decks::Grid::beatLen (out.analysis.bpm);
                const double first = barAtOrAfter (0.0, out.analysis.bpm, out.analysis.beatOffset);
                for (int k = 0; first + k * block < out.seconds - 1.0; ++k)
                    out.parts.push_back ({ k == 0 ? 0.0 : first + k * block, SongSections::inst });
                out.plainBlocks = true;
            }
            setProgress (1.0);
        }

        void threadComplete (bool userPressedCancel) override
        {
            auto cb = std::move (done);
            const auto err = error;
            const auto result = out;
            const bool cancelled = userPressedCancel || cancelledByEditor;
            delete this;
            if (! cancelled && cb) cb (err, result);
        }

        bool cancelledByEditor = false;

    private:
        PadRomplerProcessor& proc;
        SamplePtr track;
        Array<File> stemFiles;
        std::function<void (const String&, const Prepared&)> done;
        Decks::Analysis known;
        bool haveGrid = false, haveParts = false;
        std::vector<SectionFinder::Part> knownParts;
        Prepared out;
        String error;
    };
}

bool busy() { return current != nullptr; }

void cancelAndWait()
{
    if (current == nullptr) return;
    auto* j = current;
    j->cancelledByEditor = true;
    j->stopThread (30000);
    delete j;                     // (its window goes with it; no callback)
}

void prepare (PadRomplerProcessor& proc, SamplePtr track, const Array<File>& stemFiles,
              const Decks::Analysis* knownGrid, const std::vector<SectionFinder::Part>* knownParts,
              std::function<void (const String&, const Prepared&)> onDone)
{
    if (current != nullptr || track == nullptr || stemFiles.size() != Decks::numStems) return;
    auto* j = new Job (proc, std::move (track), stemFiles, knownGrid, knownParts, std::move (onDone));
    j->launchThread (Thread::Priority::low);
}

// ------------------------------------------------------------------ building the kit

namespace
{
    // a stem's bars of the section, written as one WAV (so the kit keeps working without the whole stem)
    File writeBars (const SampleData& stem, int from, int to, const File& file, String& error)
    {
        file.deleteFile();
        std::unique_ptr<OutputStream> stream (file.createOutputStream());
        WavAudioFormat wav;
        std::unique_ptr<AudioFormatWriter> w;
        if (stream != nullptr) w.reset (wav.createWriterFor (stream.get(), stem.sampleRate, 2, 24, {}, 0));
        if (w == nullptr) { error = "Couldn't write " + file.getFullPathName(); return {}; }
        stream.release();
        from = jlimit (0, stem.audio.getNumSamples(), from);
        to = jlimit (from, stem.audio.getNumSamples(), to);
        if (! w->writeFromAudioSampleBuffer (stem.audio, from, to - from)) { error = "Couldn't write " + file.getFullPathName(); return {}; }
        return file;
    }
}

Result build (PadRomplerProcessor& proc, const Prepared& p, int index)
{
    Result res;
    if (p.stems == nullptr || ! isPositiveAndBelow (index, (int) p.parts.size())) { res.error = "Nothing to build from"; return res; }
    const double bpm = p.analysis.bpm, off = p.analysis.beatOffset;
    const auto bars = sectionBars (p.parts[(size_t) index].start, sectionEnd (p, index), bpm, off, maxBars);
    if (bars.empty()) { res.error = "That section is shorter than a bar"; return res; }

    const String song = File::createLegalFileName (p.track.getFileNameWithoutExtension());
    const String part = File::createLegalFileName (sectionName (p, index));
    res.folder = PadRomplerProcessor::recordingsFolder().getChildFile ("Edits").getChildFile (song + " kit");
    if (! res.folder.createDirectory()) { res.error = "Couldn't create " + res.folder.getFullPathName(); return res; }

    proc.clearAllPads();
    for (int row = 0; row < numStemRows; ++row)
    {
        const int stem = rowStem[row];
        const auto& src = *p.stems->stem[stem];
        const double sr = src.sampleRate;
        const int from = (int) std::llround (bars.front().first * sr);
        const int to = (int) std::llround (bars.back().second * sr);
        if (to - from < 64) continue;
        if (rmsDb (src.audio, from, to) < silentDb) { res.silent += (int) bars.size(); continue; }   // nothing on this stem here

        const auto file = writeBars (src, from, to, res.folder.getChildFile (song + " - " + part + " - " + stemTitle (stem).toLowerCase() + ".wav"), res.error);
        if (file == File()) return res;
        auto sample = proc.loadSample (file);
        if (sample == nullptr) { res.error = "Couldn't read back " + file.getFileName(); return res; }
        const double len = (double) sample->audio.getNumSamples();
        const auto pads = rowPads (row);
        for (int b = 0; b < (int) bars.size(); ++b)
        {
            const int a = (int) std::llround ((bars[(size_t) b].first - bars.front().first) * sr);
            const int z = jmin ((int) len, (int) std::llround ((bars[(size_t) b].second - bars.front().first) * sr));
            if (rmsDb (sample->audio, a, z) < silentDb) { ++res.silent; continue; }
            proc.assignRegion (pads[(size_t) b], sample, (float) (a / len), (float) (z / len), stemTitle (stem) + " bar " + String (b + 1));
            proc.updatePad (pads[(size_t) b], [bpm, row] (PadState& ps)
            {
                ps.play = PlayMode::OneShot;   // a bar plays out, like an MPC chop...
                ps.mono = true;
                ps.choke = row + 1;            // ...and the next bar of the same stem cuts it
                ps.stretchOn = true;           // at the project's tempo, in the song's key
                ps.stretchSync = true;
                ps.stretch = 1.0f;
                ps.srcBpm = (float) bpm;
                ps.fadeOutMs = 4.0f;
            });
            ++res.barPads;
        }

        if (stem == Decks::drums)     // single hits from the same bars, on the two bottom rows
        {
            const auto hits = pickHits (*sample, 0, (int) len, maxHits);
            std::vector<int> hitPads = rowPads (PadLayout::rows - 1);          // bottom row first (kicks bottom-left)
            for (int pd : rowPads (PadLayout::rows - 2)) hitPads.push_back (pd);
            for (int k = 0; k < (int) hits.size() && k < (int) hitPads.size(); ++k)
            {
                proc.assignRegion (hitPads[(size_t) k], sample, (float) (hits[(size_t) k].start / len), (float) (hits[(size_t) k].end / len),
                                   hitName (hits[(size_t) k], k + 1));
                proc.updatePad (hitPads[(size_t) k], [] (PadState& ps) { ps.play = PlayMode::OneShot; ps.fadeOutMs = 10.0f; });
                ++res.hitPads;
            }
        }
    }

    if (res.barPads == 0 && res.hitPads == 0) { res.error = "Every stem is silent in that section"; return res; }
    res.message = sectionName (p, index) + ": " + String (res.barPads) + " bar pads and "
                + String (res.hitPads) + " drum hits at " + String (bpm, 1) + " BPM, in sync with the tempo";
    if (res.silent > 0) res.message << " (" << res.silent << " silent bars left empty)";
    res.message << ". Ctrl+Z puts the old pads back.";
    return res;
}
}
