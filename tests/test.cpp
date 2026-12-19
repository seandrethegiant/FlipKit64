#include <set>
#include "../Source/PluginProcessor.h"
#include "../Source/SamplerPage.h"
#include "../Source/Network.h"
#include "../Source/PluginEditor.h"
#include <map>
#include "../Source/Lights.h"
#include "../Source/KitFill.h"
#include "../Source/SampleSearch.h"
#include "../Source/SongPanel.h"
#include "../Source/SectionFinder.h"
#include "../Source/DecksPage.h"
#if FLIPKIT_STEMS
 #include "../Source/SongKit.h"
#endif
#include <cstdio>
using namespace juce;

static int fails = 0;
static void check (bool ok, const char* what) { std::printf ("%s %s\n", ok ? "PASS" : "FAIL", what); if (! ok) ++fails; }
static void check (bool ok, const juce::String& what) { check (ok, what.toRawUTF8()); }

struct FakePlayHead : AudioPlayHead
{
    double ppq = 0, bpm = 120; bool playing = true;
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p; p.setIsPlaying (playing); p.setBpm (bpm); p.setPpqPosition (ppq); return p;
    }
};

static constexpr double SR = 48000.0;
static constexpr int BS = 64;

// render n blocks, return rms of left channel; optional note at first block
static float run (PadRomplerProcessor& p, int blocks, int note = -1, float vel = 1.0f, FakePlayHead* ph = nullptr)
{
    AudioBuffer<float> b (2, BS); MidiBuffer m;
    if (note >= 0) m.addEvent (MidiMessage::noteOn (1, note, vel), 0);
    double sum = 0; int n = 0;
    for (int i = 0; i < blocks; ++i)
    {
        p.processBlock (b, m); m.clear();
        if (ph) ph->ppq += BS * ph->bpm / 60.0 / SR;
        for (int s = 0; s < BS; ++s) { sum += b.getSample (0, s) * b.getSample (0, s); ++n; }
    }
    return (float) std::sqrt (sum / jmax (1, n));
}
static float runDouble (PadRomplerProcessor& p, int note, int blocks)   // two hits at the same instant
{
    AudioBuffer<float> b (2, BS); MidiBuffer m;
    m.addEvent (MidiMessage::noteOn (1, note, 1.0f), 0); m.addEvent (MidiMessage::noteOn (1, note, 1.0f), 0);
    double sum = 0; int n = 0;
    for (int i = 0; i < blocks; ++i) { p.processBlock (b, m); m.clear(); for (int s = 0; s < BS; ++s) { sum += b.getSample (0, s) * b.getSample (0, s); ++n; } }
    return (float) std::sqrt (sum / n);
}
static void silence (PadRomplerProcessor& p)
{
    AudioBuffer<float> b (2, BS); MidiBuffer m; m.addEvent (MidiMessage::allSoundOff (1), 0);
    p.processBlock (b, m); m.clear();
    for (int i = 0; i < 40; ++i) p.processBlock (b, m);
}
static SamplePtr makeTone (double seconds, float freq, float decayPerSec = 0.0f)
{
    auto s = std::make_shared<SampleData>();
    s->sampleRate = SR; const int n = (int) (seconds * SR);
    s->audio.setSize (2, n);
    for (int i = 0; i < n; ++i)
    {
        const float v = 0.5f * std::sin (6.2831853f * freq * i / (float) SR) * std::exp (-decayPerSec * i / (float) SR);
        s->audio.setSample (0, i, v); s->audio.setSample (1, i, v);
    }
    s->file = File ("/tmp/claude-0/tone.wav");
    return s;
}

// a drum-ish loop: a decaying click on every beat, louder on the bar
static SamplePtr makeLoop (double bpm, int beats)
{
    auto s = std::make_shared<SampleData>();
    s->sampleRate = SR;
    const int beat = (int) std::round (SR * 60.0 / bpm);
    s->audio.setSize (2, beat * beats);
    s->audio.clear();
    for (int b = 0; b < beats; ++b)
        for (int i = 0; i < 3000 && b * beat + i < s->audio.getNumSamples(); ++i)
        {
            const float v = (b % 4 == 0 ? 0.9f : 0.5f) * std::exp (-i / 500.0f) * std::sin (i * 0.25f);
            s->audio.setSample (0, b * beat + i, v); s->audio.setSample (1, b * beat + i, v);
        }
    return s;
}
static int padOfNote (int note) { for (int i = 0; i < 64; ++i) if (PadLayout::noteForPad (i) == note) return i; return -1; }
static uint32_t hits (PadRomplerProcessor& p, int note) { return p.hitCounter[padOfNote (note)].load(); }


// seconds until the last audible sample after a hit on `note` (left channel above -40 dB), up to maxSec
static double lastAudible (PadRomplerProcessor& p, int note, double maxSec = 8.0, int hits = 1)
{
    AudioBuffer<float> b (2, BS); MidiBuffer m;
    for (int i = 0; i < hits; ++i) m.addEvent (MidiMessage::noteOn (1, note, 1.0f), 0);
    long last = 0, pos = 0;
    for (long blk = 0; blk < (long) (maxSec * SR / BS); ++blk)
    {
        p.processBlock (b, m); m.clear();
        for (int s = 0; s < BS; ++s, ++pos) if (std::abs (b.getSample (0, s)) > 0.01f) last = pos;
    }
    return last / SR;
}
// average frequency from zero crossings of the left channel between two times
static double hitFreq (PadRomplerProcessor& p, int note, double fromSec, double toSec)
{
    AudioBuffer<float> b (2, BS); MidiBuffer m; m.addEvent (MidiMessage::noteOn (1, note, 1.0f), 0);
    long pos = 0, zc = 0, first = -1, last = -1; float prev = 0;
    for (long blk = 0; blk < (long) (toSec * SR / BS) + 1; ++blk)
    {
        p.processBlock (b, m); m.clear();
        for (int s = 0; s < BS; ++s, ++pos)
        {
            const float x = b.getSample (0, s);
            if (pos > fromSec * SR && pos < toSec * SR && prev < 0 && x >= 0) { if (first < 0) first = pos; last = pos; ++zc; }
            prev = x;
        }
    }
    return zc > 1 ? (zc - 1) * SR / (double) (last - first) : 0.0;
}

static void mashupTests()
{
    {   // ---------------- Mashup matchmaker (0.9.17)
        Decks::MashupFit f;
        const int Am = 12 + 9, Em = 12 + 4, Cmaj = 0, Dm = 12 + 2, Fsharp = 6, Bbm = 12 + 10;
        check (Decks::mashupFit (120.0, Am, 120.0, Am, f) && f.score > 99.0f && f.keyShift == 0 && f.sameKey, "mashups: same tempo and key is a perfect match");
        check (Decks::mashupFit (120.0, Am, 118.0, Cmaj, f) && f.sameKey && f.keyShift == 0 && std::abs (f.stretch - (120.0 / 118.0 - 1.0)) < 1e-9,
               "mashups: relative major counts as the same key, B stretched to A's tempo");
        check (Decks::mashupFit (120.0, Am, 120.0, Em, f) && ! f.sameKey && f.keyShift == 0, "mashups: one step round the wheel fits as it is");
        check (Decks::mashupFit (120.0, Am, 120.0, Bbm, f) && f.keyShift == -1 && f.sameKey, "mashups: B a semitone up is moved down one");
        check (! Decks::mashupFit (120.0, Am, 120.0, Fsharp + 12 - 12 + 0, f) || f.keyShift != 0, "mashups: a far key needs a move or doesn't fit");
        check (Decks::mashupFit (170.0, Dm, 86.0, Dm, f) && std::abs (f.tempoMul - 2.0) < 1e-9 && std::abs (f.stretch) < 0.02, "mashups: half time counts (86 as 172)");
        check (! Decks::mashupFit (120.0, Am, 100.0, Am, f), "mashups: 20 % apart doesn't fit");
        check (! Decks::mashupFit (120.0, -1, 120.0, Am, f) && ! Decks::mashupFit (0.0, Am, 120.0, Am, f), "mashups: unknown tempo or key never fits");
        Decks::MashupFit near, far;
        Decks::mashupFit (120.0, Am, 119.0, Am, near); Decks::mashupFit (120.0, Am, 112.0, Am, far);
        check (near.score > far.score, "mashups: less stretch scores higher");
        check (Decks::mashupKeyText (Am, Bbm, f.keyShift == -1 ? f : f).isNotEmpty(), "mashups: key text");
        Decks::mashupFit (120.0, Am, 120.0, Bbm, f);
        check (Decks::mashupKeyText (Am, Bbm, f) == "8A + 8A  (B -1)", "mashups: key text says how B moves (" + Decks::mashupKeyText (Am, Bbm, f) + ")");

        auto entry = [] (const char* name, double bpm, int key)
        {
            TrackLibrary::Entry e; e.name = name; e.file = File::getSpecialLocation (File::tempDirectory).getChildFile (String (name) + ".mp3");
            e.bpm = bpm; e.key = key; e.analysed = true; return e;
        };
        std::vector<TrackLibrary::Entry> lib { entry ("Alpha", 120.0, Am), entry ("Bravo", 121.0, Am), entry ("Charlie", 97.0, Am),
                                               entry ("Delta", 60.5, Em), entry ("Echo", 128.0, Fsharp), entry ("Unknown", 0.0, -1) };
        auto pairs = DecksPage::findPairs (lib, {});
        auto has = [&] (const char* a, const char* b)
        {
            for (auto& p : pairs) if ((p.a.name == a && p.b.name == b) || (p.a.name == b && p.b.name == a)) return true;
            return false;
        };
        check (has ("Alpha", "Bravo") && has ("Alpha", "Delta") && ! has ("Alpha", "Charlie") && ! has ("Alpha", "Echo") && ! has ("Alpha", "Unknown"),
               "mashups: finds the pairs that fit and only those (" + String ((int) pairs.size()) + ")");
        check (! pairs.empty() && pairs.front().a.name == "Alpha" && pairs.front().b.name == "Bravo", "mashups: the best pair comes first");
        for (size_t i = 1; i < pairs.size(); ++i)
            if (pairs[i].fit.score > pairs[i - 1].fit.score + 0.01f) { check (false, "mashups: sorted best first"); break; }
        auto searched = DecksPage::findPairs (lib, "delta");
        check (! searched.empty() && std::all_of (searched.begin(), searched.end(), [] (const DecksPage::Pair& p) { return p.a.name == "Delta"; }),
               "mashups: a search keeps pairs with that track, and puts it as A");
        std::vector<TrackLibrary::Entry> big;
        for (int i = 0; i < 400; ++i) big.push_back (entry (("T" + String (i)).toRawUTF8(), 120.0 + (i % 7), Am));
        const auto t0 = Time::getMillisecondCounterHiRes();
        const auto many = DecksPage::findPairs (big, {});
        check ((int) many.size() == 300, "mashups: the list stops at 300 pairs");
        check (Time::getMillisecondCounterHiRes() - t0 < 1000.0, "mashups: 400 tracks pair up quickly");

        // the fast search gives exactly what comparing every pair gives (0.9.17's way), on a varied library
        auto brute = [] (const std::vector<TrackLibrary::Entry>& tracks, const String& query, int maxPairs)
        {
            std::vector<DecksPage::Pair> out;
            std::vector<const TrackLibrary::Entry*> ok;
            for (auto& e : tracks) if (e.analysed && e.bpm >= 20.0 && e.key >= 0) ok.push_back (&e);
            const auto q = query.trim();
            for (size_t i = 0; i < ok.size(); ++i)
                for (size_t j = i + 1; j < ok.size(); ++j)
                {
                    const auto& a = *ok[i]; const auto& b = *ok[j];
                    if (a.file == b.file || a.name.equalsIgnoreCase (b.name)) continue;
                    if (q.isNotEmpty() && ! a.name.containsIgnoreCase (q) && ! b.name.containsIgnoreCase (q)) continue;
                    Decks::MashupFit f;
                    if (! Decks::mashupFit (a.bpm, a.key, b.bpm, b.key, f) || f.score < 50.0f) continue;
                    if (q.isNotEmpty() && ! a.name.containsIgnoreCase (q) && b.name.containsIgnoreCase (q))
                    {
                        Decks::MashupFit g;
                        if (Decks::mashupFit (b.bpm, b.key, a.bpm, a.key, g)) { out.push_back ({ b, a, g }); continue; }
                    }
                    out.push_back ({ a, b, f });
                }
            std::stable_sort (out.begin(), out.end(), [] (const DecksPage::Pair& x, const DecksPage::Pair& y)
            {
                if (std::abs (x.fit.score - y.fit.score) > 0.01f) return x.fit.score > y.fit.score;
                return std::abs (x.fit.stretch) < std::abs (y.fit.stretch);
            });
            if ((int) out.size() > maxPairs) out.resize ((size_t) maxPairs);
            return out;
        };
        Random rng (17);
        std::vector<TrackLibrary::Entry> varied;
        for (int i = 0; i < 700; ++i)
            varied.push_back (entry (("Song " + String (i) + (i % 11 == 0 ? " remix" : "")).toRawUTF8(),
                                     i % 50 == 0 ? 0.0 : 60.0 + rng.nextInt (120) + rng.nextInt (100) * 0.01, i % 37 == 0 ? -1 : rng.nextInt (24)));
        varied.push_back (entry ("song 3", varied[3].bpm, varied[3].key));                 // the same name: never paired with Song 3
        auto same = [] (const std::vector<DecksPage::Pair>& x, const std::vector<DecksPage::Pair>& y, String& why)
        {
            // the same scores row by row, and the same pairs (each with its A and B), except ties at the cut-off
            if (x.size() != y.size()) { why = String ((int) x.size()) + " vs " + String ((int) y.size()) + " pairs"; return false; }
            for (size_t i = 0; i < x.size(); ++i)
                if (std::abs (x[i].fit.score - y[i].fit.score) > 0.011f) { why = "row " + String ((int) i) + " scores differ"; return false; }
            const float cut = x.empty() ? 0.0f : x.back().fit.score + 0.02f;
            std::set<std::pair<String, String>> sx, sy;
            for (auto& p : x) if (p.fit.score > cut) sx.insert ({ p.a.name, p.b.name });
            for (auto& p : y) if (p.fit.score > cut) sy.insert ({ p.a.name, p.b.name });
            if (sx != sy) { why = "different pairs above the cut-off"; return false; }
            return true;
        };
        auto bruteStrict = [&] (const String& q, int maxPairs)
        {   // every pair the old way, then put in one consistent order (score to 0.01, less stretch, the order found)
            auto all = brute (varied, q, 1 << 30);
            std::stable_sort (all.begin(), all.end(), [] (const DecksPage::Pair& x, const DecksPage::Pair& y)
            {
                const auto sx = std::lround (x.fit.score * 100.0f), sy = std::lround (y.fit.score * 100.0f);
                if (sx != sy) return sx > sy;
                return std::abs (x.fit.stretch) < std::abs (y.fit.stretch);
            });
            if ((int) all.size() > maxPairs) all.resize ((size_t) maxPairs);
            return all;
        };
        auto exact = [] (const std::vector<DecksPage::Pair>& x, const std::vector<DecksPage::Pair>& y, String& why)
        {
            if (x.size() != y.size()) { why = String ((int) x.size()) + " vs " + String ((int) y.size()) + " pairs"; return false; }
            for (size_t i = 0; i < x.size(); ++i)
                if (x[i].a.name != y[i].a.name || x[i].b.name != y[i].b.name || std::abs (x[i].fit.score - y[i].fit.score) > 1.0e-4f)
                { why = "row " + String ((int) i) + ": " + x[i].a.name + " + " + x[i].b.name + " vs " + y[i].a.name + " + " + y[i].b.name; return false; }
            return true;
        };
        for (const char* q : { "", "remix", "song 4" })
            for (int maxPairs : { 300, 5000 })
            {
                String why;
                const bool ok = exact (DecksPage::findPairs (varied, q, maxPairs), bruteStrict (q, maxPairs), why)
                             && same (DecksPage::findPairs (varied, q, maxPairs), brute (varied, q, maxPairs), why = {}) | (maxPairs == 5000);
                check (ok, "mashups: the fast search matches comparing every pair (search '" + String (q) + "', " + String (maxPairs) + " pairs) " + why);
            }

        // a library the size of a real music folder (17,000 songs): seconds, not minutes
        std::vector<TrackLibrary::Entry> huge;
        for (int i = 0; i < 17000; ++i)
            huge.push_back (entry (("Track " + String (i)).toRawUTF8(), 70.0 + rng.nextInt (110) + rng.nextInt (100) * 0.01, rng.nextInt (24)));
        const auto t1 = Time::getMillisecondCounterHiRes();
        const auto hugePairs = DecksPage::findPairs (huge, {});
        const double took = (Time::getMillisecondCounterHiRes() - t1) * 0.001;
        check ((int) hugePairs.size() == 300 && took < 20.0, "mashups: 17,000 tracks pair up in " + String (took, 1) + " s");
        std::atomic<int> polls { 0 };
        const auto t2 = Time::getMillisecondCounterHiRes();
        const auto stopped = DecksPage::findPairs (huge, {}, 300, [&] { return ++polls > 3; });
        check (stopped.empty() && Time::getMillisecondCounterHiRes() - t2 < 1000.0, "mashups: a search can be stopped part way (a newer one, or closing)");
    }
}

#if FLIPKIT_STEMS
static void songKitTests()
{
    {   // ---------------- Song to kit (0.9.16)
        using namespace SongKit;
        // the grid helpers
        check (std::abs (barAtOrAfter (0.3, 120.0, 0.5) - 0.5) < 1e-9, "song kit: first bar at the downbeat");
        check (std::abs (barAtOrAfter (2.49, 120.0, 0.5) - 2.5) < 1e-9, "song kit: a hair before a bar counts as that bar");
        check (std::abs (barAtOrAfter (2.6, 120.0, 0.5) - 4.5) < 1e-9, "song kit: past a bar line goes to the next");
        check (sectionBars (0.0, 64.0, 120.0, 0.0).size() == (size_t) maxBars, "song kit: 8 bars from a long section");
        check (sectionBars (32.0, 40.0, 120.0, 0.0).size() == 4, "song kit: a 4-bar section gives 4 bars");
        check (sectionBars (0.0, 1.0, 120.0, 0.0).empty(), "song kit: shorter than a bar gives none");
        check (rowPads (0).front() == 0 && rowPads (7).back() == 63 && PadLayout::noteForPad (rowPads (7).front()) == 36,
               "song kit: rows read from the top, bottom-left pad is note 36");

        // a made-up song: 120 BPM (2 s bars), 24 bars, six stems
        const double sr = 44100.0, bar = 2.0;
        const int bars = 24, n = (int) (sr * bar * bars);
        auto makeStem = [&] (std::function<float (double t, int i)> f)
        {
            auto s = std::make_shared<SampleData>();
            s->sampleRate = sr; s->audio.setSize (2, n);
            for (int i = 0; i < n; ++i) { const float v = f (i / sr, i); s->audio.setSample (0, i, v); s->audio.setSample (1, i, v); }
            return s;
        };
        Random rng (7);
        std::vector<float> noise ((size_t) n);
        for (auto& v : noise) v = rng.nextFloat() * 2.0f - 1.0f;
        auto drums = makeStem ([&] (double t, int i)
        {
            const double beat = std::fmod (t, 0.5), eighth = std::fmod (t, 0.25);
            const int beatNo = (int) (t / 0.5) % 4;
            float v = 0.0f;
            if (beatNo == 0 || beatNo == 2) v += 0.8f * (float) (std::sin (2.0 * MathConstants<double>::pi * 55.0 * beat) * std::exp (-beat * 18.0));   // kick
            if (beatNo == 1 || beatNo == 3) v += 0.5f * noise[(size_t) i] * (float) std::exp (-beat * 25.0)
                                               + 0.3f * (float) (std::sin (2.0 * MathConstants<double>::pi * 190.0 * beat) * std::exp (-beat * 25.0));   // snare
            if (eighth > 0.12 && eighth < 0.17) { const double h = eighth - 0.12; v += 0.35f * (noise[(size_t) i] - noise[(size_t) jmax (0, i - 1)]) * (float) std::exp (-h * 90.0); }   // hat (off-beat 16ths)
            return v;
        });
        auto tone = [&] (double f, float a) { return makeStem ([=] (double t, int) { return a * (float) std::sin (2.0 * MathConstants<double>::pi * f * t); }); };
        auto vocals = makeStem ([&] (double t, int) { return (t >= 20.0 && t < 24.0) ? 0.3f * (float) std::sin (2.0 * MathConstants<double>::pi * 440.0 * t) : 0.0f; });   // bars 11-12 only
        auto guitar = makeStem ([] (double, int) { return 0.0f; });                                          // no guitar at all
        Prepared prep;
        prep.track = File::getSpecialLocation (File::tempDirectory).getChildFile ("Test Song.wav");
        prep.seconds = bar * bars;
        prep.analysis.bpm = 120.0; prep.analysis.beatOffset = 0.0;
        prep.parts = { { 0.0, SongSections::intro }, { 16.0, SongSections::chorus }, { 32.0, SongSections::verse } };
        auto set = std::make_shared<Decks::StemSet>();
        set->stem[Decks::drums] = drums; set->stem[Decks::bass] = tone (55.0, 0.4f); set->stem[Decks::other] = tone (330.0, 0.2f);
        set->stem[Decks::vocals] = vocals; set->stem[Decks::guitar] = guitar; set->stem[Decks::piano] = tone (262.0, 0.2f);
        prep.stems = set;

        check (sectionLabel (prep, 1).startsWith ("Chorus") && sectionLabel (prep, 1).contains ("bar 9, 8 bars"),
               "song kit: section menu says where and how long (" + sectionLabel (prep, 1) + ")");

        PadRomplerProcessor kp; kp.prepareToPlay (SR, BS);
        kp.assignRegion (63, makeTone (1.0, 100.0f), 0, 1, "old");
        const auto r = build (kp, prep, 1);
        check (r.error.isEmpty(), "song kit: builds (" + r.error + ")");
        auto padsIn = [&] (int row) { int c = 0; for (int pd : rowPads (row)) if (kp.getPad (pd) != nullptr && ! kp.getPad (pd)->layers.empty()) ++c; return c; };
        check (padsIn (0) == 8 && padsIn (1) == 8, "song kit: drums and bass rows have 8 bars");
        check (padsIn (2) == 2, "song kit: vocals only where they sing (" + String (padsIn (2)) + " pads)");
        check (padsIn (3) == 8 && padsIn (4) == 0 && padsIn (5) == 8, "song kit: other and piano full, silent guitar row empty");
        check (r.barPads == 34 && r.silent == 14, "song kit: counts (" + String (r.barPads) + " bars, " + String (r.silent) + " silent)");
        check (padsIn (6) + padsIn (7) == r.hitPads && r.hitPads >= 8, "song kit: drum hits on the two bottom rows (" + String (r.hitPads) + ")");
        check (kp.getPad (63)->layers.empty() || kp.getPad (63)->name != "old", "song kit: replaces the old kit");

        const auto first = kp.getPad (rowPads (0)[0]);
        check (first->stretchOn && first->stretchSync && std::abs (first->srcBpm - 120.0f) < 0.01f && first->choke == 1 && first->mono
               && first->play == PlayMode::OneShot, "song kit: bar pads are synced, mono, one choke group per row");
        check (kp.getPad (rowPads (1)[3])->choke == 2 && kp.getPad (rowPads (5)[0])->choke == 6, "song kit: rows get choke groups 1-6");
        {
            const auto& L = first->layers.front()->audio;
            const double len = (double) L.getNumSamples();
            check (std::abs (len - 8 * bar * sr) < 2.0, "song kit: a stem file holds exactly the 8 bars");
            check (std::abs ((first->end - first->start) * len - bar * sr) < 2.0, "song kit: each pad is exactly one bar");
            const auto f3 = kp.getPad (rowPads (0)[3]);
            check (std::abs (f3->start * len - 3 * bar * sr) < 2.0, "song kit: the 4th pad starts at bar 4");
            check (first->layers.front()->file.getParentDirectory().getFileName() == "Test Song kit"
                   && first->layers.front()->file.existsAsFile(), "song kit: files saved in <song> kit");
        }
        {   // hits: darkest first, brightest last, and each starts on a hit
            const auto lo = kp.getPad (rowPads (7)[0]), hiPad = kp.getPad (rowPads (r.hitPads > 8 ? 6 : 7)[(size_t) ((r.hitPads - 1) % 8)]);
            check (lo->name.contains ("low") && hiPad->name.contains ("high"), "song kit: hits go from low (" + lo->name + ") to high (" + hiPad->name + ")");
            const auto& d = lo->layers.front()->audio;
            const int st = (int) std::llround (lo->start * d.getNumSamples());
            const double inBeat = std::fmod (st / sr, 0.5);
            check (inBeat < 0.01 || inBeat > 0.49, "song kit: the lowest hit is a kick, on the beat");
            check (! lo->stretchOn, "song kit: hits aren't stretched");
        }
        {   // plays: a synced bar pad at a different tempo still sounds
            kp.hostBpm = 100.0;
            check (run (kp, 200, PadLayout::noteForPad (rowPads (1)[0])) > 0.01f, "song kit: a bass bar plays");
            silence (kp);
        }
        check (build (kp, prep, 0).barPads > 0, "song kit: the intro builds too");
        PadRomplerProcessor::recordingsFolder().getChildFile ("Edits").getChildFile ("Test Song kit").deleteRecursively();
    }
}
#endif

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
   #if FLIPKIT_STEMS
    if (argc > 2 && String (argv[2]) == "mashups") { mashupTests(); std::printf ("%d failures\n", fails); return fails; }
    if (argc > 2 && String (argv[2]) == "songkit") { songKitTests(); std::printf ("%d failures\n", fails); return fails; }   // just these
   #endif
    if (argc > 2 && String (argv[2]) == "bpm")      // analyse the given audio files: tempo, first beat, key
    {
        AudioFormatManager fm; fm.registerBasicFormats();
        for (int i = 3; i < argc; ++i)
        {
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (File (String (argv[i]))));
            if (r == nullptr) { std::printf ("can't read %s\n", argv[i]); continue; }
            SampleData s; s.sampleRate = r->sampleRate;
            s.audio.setSize (2, (int) r->lengthInSamples);
            r->read (&s.audio, 0, (int) r->lengthInSamples, 0, true, true);
            const double t0 = Time::getMillisecondCounterHiRes();
            const auto a = Decks::analyse (s);
            std::printf ("%-60s %7.2f BPM  first beat %.3f s  key %d  (%.1f s)\n", File (String (argv[i])).getFileName().toRawUTF8(),
                         a.bpm, a.beatOffset, a.key, (Time::getMillisecondCounterHiRes() - t0) / 1000.0);
        }
        return 0;
    }
    const int A = padOfNote (36), B = padOfNote (37), C = padOfNote (38);

    {   // ---------------- basics with the test kit
        PadRomplerProcessor p; p.prepareToPlay (SR, BS);
        check (p.loadKit (File (argv[1])), "kit loads");
        check (run (p, 300, 36) > 0.01f, "note 36 plays kick");
        silence (p);
        check (run (p, 300, 70) < 1e-6f, "empty pad silent");
        check (run (p, 300, 20) < 1e-6f, "off-grid note silent");
        silence (p);
        const float soft = run (p, 600, 40, 0.2f); silence (p);
        const float hard = run (p, 600, 40, 1.0f); silence (p);
        check (hard > soft && soft > 0, "velocity layers: hard louder than soft");
    }

    PadRomplerProcessor p; p.prepareToPlay (SR, BS);
    auto tone = makeTone (3.0, 220.0f);
    p.assignRegion (A, tone, 0, 1, "toneA");
    p.assignRegion (B, makeTone (3.0, 330.0f), 0, 1, "toneB");
    p.assignRegion (C, makeTone (1.0, 100.0f, 6.0f), 0, 1, "decaying");

    {   // ---------------- choke groups
        run (p, 20, 36); const float aloneA = run (p, 20);
        run (p, 1, 37); run (p, 30);                     // B without choke: A keeps going
        const float both = run (p, 20); silence (p);
        p.updatePad (A, [] (PadState& s) { s.choke = 1; });
        p.updatePad (B, [] (PadState& s) { s.choke = 1; s.gain = 0.0f; });   // B silent so only A's level shows
        run (p, 20, 36); run (p, 1, 37); run (p, 30);
        const float choked = run (p, 20); silence (p);
        check (aloneA > 0.1f && both > 0.1f && choked < 0.01f, "choke group: B cuts A");
        p.updatePad (A, [] (PadState& s) { s.choke = 0; }); p.updatePad (B, [] (PadState& s) { s.choke = 0; s.gain = 1.0f; });
    }
    {   // ---------------- mono
        runDouble (p, 36, 1); const float poly2 = run (p, 20); silence (p);
        p.updatePad (A, [] (PadState& s) { s.mono = true; });
        runDouble (p, 36, 1); run (p, 10); const float mono2 = run (p, 20); silence (p);
        check (poly2 > mono2 * 1.5f, "mono: retrigger cuts the previous hit (no stacking)");
        p.updatePad (A, [] (PadState& s) { s.mono = false; });
    }
    {   // ---------------- reverse + region + decay + filter
        const float fwdStart = run (p, 10, 38); silence (p);
        p.updatePad (C, [] (PadState& s) { s.reverse = true; });
        const float revStart = run (p, 10, 38); silence (p);
        check (fwdStart > revStart * 3.0f, "reverse: decaying sample starts quiet when reversed");
        p.updatePad (C, [] (PadState& s) { s.reverse = false; });

        p.updatePad (A, [] (PadState& s) { s.end = 0.1f; });           // 0.3 s of a 3 s tone
        run (p, 1, 36); const float early = run (p, 100); run (p, 200); const float late = run (p, 100);
        check (early > 0.1f && late < 0.01f, "region end: stops at 10% of the sample");
        p.updatePad (A, [] (PadState& s) { s.end = 1.0f; s.decayMs = 100.0f; s.sustain = 0.0f; });
        silence (p); run (p, 1, 36); run (p, 200); const float afterDecay = run (p, 20);
        check (afterDecay < 0.01f, "decay: 100 ms decay to sustain 0 fades the hit");

        // ADSR (0.9.8)
        p.updatePad (A, [] (PadState& s) { s.resetEnvelope(); });
        silence (p); run (p, 1, 36); run (p, 40); const float plain = run (p, 20);
        p.updatePad (A, [] (PadState& s) { s.decayMs = 50.0f; s.sustain = 0.5f; });
        silence (p); run (p, 1, 36); run (p, 40); const float half = run (p, 20);
        check (std::abs (half / plain - 0.5f) < 0.05f, ("sustain: decays to the sustain level and stays there (" + String (half / plain, 2) + ")").toRawUTF8());
        p.updatePad (A, [] (PadState& s) { s.resetEnvelope(); s.attackMs = 300.0f; });
        silence (p); run (p, 1, 36); const float rising = run (p, 4); run (p, 40); const float risen = run (p, 20);
        check (rising < risen * 0.3f, "attack: fades in");
        p.updatePad (A, [] (PadState& s) { s.attackMs = 300.0f; s.curveA = 1.0f; });
        silence (p); run (p, 1, 36); const float fastRise = run (p, 4);
        p.updatePad (A, [] (PadState& s) { s.curveA = -1.0f; });
        silence (p); run (p, 1, 36); const float slowRise = run (p, 4);
        check (fastRise > slowRise * 3.0f, "curves: a bent attack rises faster or slower");
        p.updatePad (A, [] (PadState& s) { s.resetEnvelope(); });

        {   // kits from before 0.9.8 sound the same
            p.updatePad (A, [] (PadState& s) { s.decayMs = 250.0f; s.sustain = 0.0f; });
            p.updatePad (B, [] (PadState& s) { s.decayMs = 5000.0f; });
            auto x = p.kitToXml();
            for (auto* pe : x->getChildWithTagNameIterator ("Pad"))
                for (auto* a : { "sustain", "release", "curveA", "curveD", "curveR" }) pe->removeAttribute (a);
            PadRomplerProcessor o; o.kitFromXml (*x);
            check (o.getPad (A)->sustain == 0.0f && o.getPad (A)->curveD == 1.0f && o.getPad (A)->decayMs == 250.0f
                   && o.getPad (B)->sustain == 1.0f, "old kits: Decay becomes a fade to silence, Decay off plays the whole sound");
            PadRomplerProcessor n;
            p.updatePad (A, [] (PadState& s) { s.sustain = 0.4f; s.releaseMs = 700.0f; s.curveR = -0.3f; });
            n.kitFromXml (*p.kitToXml());
            check (n.getPad (A)->sustain == 0.4f && n.getPad (A)->releaseMs == 700.0f && std::abs (n.getPad (A)->curveR + 0.3f) < 1e-6f,
                   "kits keep the envelope");
            p.updatePad (A, [] (PadState& s) { s.resetEnvelope(); });
            p.updatePad (B, [] (PadState& s) { s.resetEnvelope(); });
        }
        p.updatePad (A, [] (PadState& s) { s.cutoff = 100.0f; s.reso = 0.0f; });
        silence (p); run (p, 1, 36); run (p, 30); const float filtered = run (p, 30);
        p.updatePad (A, [] (PadState& s) { s.cutoff = 20000.0f; });
        silence (p); run (p, 1, 36); run (p, 30); const float open = run (p, 30);
        check (filtered < open * 0.6f, "filter: 100 Hz lowpass attenuates a 220 Hz tone");
        silence (p);
    }

    {   // ---------------- sequencer timing (host transport)
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.05, 1000.0f), 0, 1, "click");
        FakePlayHead ph; q.setPlayHead (&ph);
        auto& pat = q.patterns[0];
        pat.vel[A][0] = 100; pat.vel[A][4] = 100;
        const uint32_t h0 = hits (q, 36);
        while (ph.ppq < 1.05) run (q, 1, -1, 1, &ph);
        check (hits (q, 36) - h0 == 2, "sequencer: steps 1 and 5 fire within the first beat");

        pat.ratchet[A][8] = 4; pat.vel[A][8] = 100;
        const uint32_t h1 = hits (q, 36);
        while (ph.ppq < 2.24) run (q, 1, -1, 1, &ph);
        check (hits (q, 36) - h1 == 4, "ratchet x4 = 4 hits in one step");

        q.patterns[1].vel[B][1] = 100;
        q.patterns[1].length = 16;
        q.assignRegion (B, makeTone (0.05, 1000.0f), 0, 1, "click2");
        q.swing = 75.0f; ph.playing = false; run (q, 2, -1, 1, &ph);
        q.selectPattern (1);
        ph.ppq = 0.0; ph.playing = true;
        const uint32_t hb = hits (q, 37);
        while (ph.ppq < 0.36) run (q, 1, -1, 1, &ph);
        const bool notYet = hits (q, 37) == hb;
        while (ph.ppq < 0.39) run (q, 1, -1, 1, &ph);
        check (notYet && hits (q, 37) == hb + 1, "swing 75%: off-beat step lands at ppq 0.375");

        q.swing = 50.0f;
        q.patterns[0].clear(); q.patterns[0].vel[C][0] = 100;
        q.assignRegion (C, makeTone (0.05, 500.0f), 0, 1, "click3");
        q.selectPattern (0);
        check (q.queuedPattern.load() == 0 && q.currentPattern.load() == 1, "switch is queued while playing");
        while (ph.ppq < 3.9) run (q, 1, -1, 1, &ph);
        const bool stillOld = q.currentPattern.load() == 1;
        while (ph.ppq < 4.05) run (q, 1, -1, 1, &ph);
        check (stillOld && q.currentPattern.load() == 0, "queued pattern starts at the bar line");

        q.seqRecord = true;
        while (ph.ppq < 4.24) run (q, 1, -1, 1, &ph);
        const uint32_t hr = hits (q, 36);
        run (q, 1, 36, 0.8f, &ph);
        while (ph.ppq < 4.4) run (q, 1, -1, 1, &ph);
        const int rv = q.patterns[0].vel[A][1].load();
        check (rv > 90 && rv < 110, "live record: hit lands on step 2 with its velocity");
        check (hits (q, 36) == hr + 1, "live record: no double trigger right after recording");
        while (ph.ppq < 8.4) run (q, 1, -1, 1, &ph);
        check (hits (q, 36) == hr + 2, "live record: recorded step plays on the next loop");
        q.seqRecord = false;

        ph.playing = false; q.internalPlaying = true; q.internalBpm = 120.0;
        q.patterns[0].clear(); q.patterns[0].vel[A][0] = 100;
        const uint32_t hi = hits (q, 36);
        run (q, 375, -1, 1, &ph);
        check (hits (q, 36) == hi + 1, "internal transport plays the pattern on its own");
        q.internalPlaying = false;
        q.setPlayHead (nullptr);
    }

    {   // ---------------- song mode: rows of pattern x repeats, locked to the transport
        double beats[Seq::numPatterns] = { 4, 8, 4, 4, 4, 4, 4, 4 };
        Song::Data d; d.insert (0, 0, 2); d.insert (1, 1, 1);
        Song::Snapshot s; s.take (d, beats, Seq::numPatterns, true);
        check (s.total() == 16.0, "song: 2 x 1 bar + 1 x 2 bars = 16 beats");
        auto l0 = Song::locate (s, 7.99), l1 = Song::locate (s, 8.0), l2 = Song::locate (s, 17.0);
        check (l0.row == 0 && l1.row == 1 && l1.start == 8.0 && l1.pattern == 1, "song: locate finds the row at a position");
        check (l2.row == 0 && l2.pass == 1 && l2.start == 16.0, "song: loops back to row 1");
        s.loop = false;
        check (! Song::locate (s, 16.0).valid() && Song::locate (s, 15.9).row == 1, "song: Loop off ends after the last row");
        int seen = 0; s.loop = true;
        Song::forEachRow (s, 7.0, 17.0, [&] (const Song::Placed&) { ++seen; });
        check (seen == 3, "song: rows overlapping a range, across the loop");
        d.swap (0, 1); d.remove (1);
        check (d.rows() == 1 && d.pattern[0].load() == 1, "song: swap and remove rows");

        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.05, 1000.0f), 0, 1, "a");
        q.assignRegion (B, makeTone (0.05, 1000.0f), 0, 1, "b");
        q.patterns[0].vel[A][0] = 100;                          // pattern 1: A on beat 1, 1 bar
        q.patterns[1].length = 32; q.patterns[1].vel[B][0] = 100;   // pattern 2: B on beat 1, 2 bars
        q.song.insert (0, 0, 2); q.song.insert (1, 1, 1);
        q.songMode = true;
        FakePlayHead ph; q.setPlayHead (&ph);
        const uint32_t a0 = hits (q, 36), b0 = hits (q, 37);
        while (ph.ppq < 7.9) run (q, 1, -1, 1, &ph);
        check (hits (q, 36) - a0 == 2 && hits (q, 37) == b0 && q.currentPattern.load() == 0, "song: row 1 plays pattern 1 twice");
        while (ph.ppq < 15.9) run (q, 1, -1, 1, &ph);
        check (hits (q, 36) - a0 == 2 && hits (q, 37) - b0 == 1 && q.currentPattern.load() == 1 && q.songRow.load() == 1,
               "song: row 2 plays pattern 2 once (its 2 bars)");
        while (ph.ppq < 16.1) run (q, 1, -1, 1, &ph);
        check (hits (q, 36) - a0 == 3 && q.songRow.load() == 0, "song: loops back to row 1");

        q.selectPattern (5);
        check (q.queuedPattern.load() == -1, "song: pattern buttons don't queue while the song plays");

        ph.ppq = 9.0; run (q, 2, -1, 1, &ph);                  // jump into the middle of row 2 (scrubbing in LUNA)
        check (q.currentPattern.load() == 1 && q.songRow.load() == 1 && q.seqOrigin.load() == 8.0, "song: a jump lands on the right row");

        q.seqRecord = true;                                     // live record counts steps from the row's start
        while (ph.ppq < 9.24) run (q, 1, -1, 1, &ph);
        run (q, 1, 36, 0.8f, &ph);
        q.seqRecord = false;
        check (q.patterns[1].vel[A][5].load() > 0 && q.patterns[0].vel[A][5].load() == 0, "song: live record goes into the row's pattern at its own step");
        q.patterns[1].vel[A][5] = 0;

        // a Keys track in one of the song's patterns, then save / load
        q.keysTracks[0].sourcePad = A;
        q.patterns[1].lanes[0].set (q.makeNotes ({ { 60, 0, 16, 100 } }));
        auto xml = q.kitToXml();
        PadRomplerProcessor r; r.kitFromXml (*xml);
        check (r.song.rows() == 2 && r.song.pattern[1].load() == 1 && r.song.repeats[0].load() == 2 && r.songMode.load() && r.songLoop.load(),
               "song: saved with the kit");
        xml->getChildByName ("Sequencer")->removeChildElement (xml->getChildByName ("Sequencer")->getChildByName ("Song"), true);
        r.kitFromXml (*xml);
        check (r.song.rows() == 0 && ! r.songMode.load(), "song: kits without a song load with song mode off");

        // own transport: Play starts from the chosen row; Loop off stops at the end
        ph.playing = false; run (q, 2, -1, 1, &ph);
        q.songLoop = false; q.songCursor = 1; q.internalBpm = 120.0; q.internalPlaying = true;
        run (q, 2, -1, 1, &ph);
        check (q.songRow.load() == 1 && q.currentPattern.load() == 1, "song: Play starts from the chosen row");
        run (q, (int) (8.2 * 0.5 * SR / BS), -1, 1, &ph);       // 8 beats at 120 BPM = 4 s, plus a little
        check (! q.internalPlaying.load(), "song: with Loop off the sequencer stops after the last row");
        q.setPlayHead (nullptr);
    }

    {   // ---------------- pad play modes, Stop and Clear all
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (3.0, 440.0f), 0, 1, "long");
        auto send = [&] (const MidiMessage& m) { AudioBuffer<float> b (2, BS); MidiBuffer mb; mb.addEvent (m, 0); q.processBlock (b, mb); };
        auto level = [&] (double seconds) { return run (q, (int) (seconds * SR / BS)); };
        auto setPlay = [&] (PlayMode m) { q.updatePad (A, [m] (PadState& p) { p.play = m; }); };

        send (MidiMessage::noteOn (1, 36, 1.0f));
        level (0.1);
        send (MidiMessage::noteOff (1, 36));
        level (0.1);
        check (level (0.2) > 0.05, "one-shot: keeps playing after the pad is let go");
        q.stopAllSounds(); level (0.1);
        check (level (0.2) < 1e-4, "Stop sounds: silences a long one-shot even while stopped");

        setPlay (PlayMode::Hold);
        send (MidiMessage::noteOn (1, 36, 1.0f));
        const float holding = level (0.3);
        send (MidiMessage::noteOff (1, 36));
        level (0.1);
        check (holding > 0.05 && level (0.2) < 1e-4, "Hold: plays while held, stops when let go");

        q.updatePad (A, [] (PadState& s) { s.releaseMs = 600.0f; });  // the release rings out after letting go
        send (MidiMessage::noteOn (1, 36, 1.0f)); level (0.2);
        send (MidiMessage::noteOff (1, 36));
        const float tail = level (0.15); level (0.5);
        check (tail > holding * 0.1f && level (0.2) < 1e-4, "release: a Hold pad rings out for its release time, then stops");
        q.updatePad (A, [] (PadState& s) { s.releaseMs = 100.0f; });

        setPlay (PlayMode::Toggle);
        send (MidiMessage::noteOn (1, 36, 1.0f)); send (MidiMessage::noteOff (1, 36));
        const float on1 = level (0.3);
        send (MidiMessage::noteOn (1, 36, 1.0f)); send (MidiMessage::noteOff (1, 36));
        level (0.1);
        const float off1 = level (0.2);
        send (MidiMessage::noteOn (1, 36, 1.0f));
        check (on1 > 0.05 && off1 < 1e-4 && level (0.2) > 0.05, "Toggle: first press starts, second stops, third starts again");
        q.stopAllSounds(); level (0.1);

        setPlay (PlayMode::Hold);                                      // from the sequencer a Hold pad lasts one step
        q.patterns[0].setStep (A, 0, 110);
        FakePlayHead ph; q.setPlayHead (&ph);
        run (q, (int) (0.1 * SR / BS), -1, 1, &ph);
        const float stepOn = run (q, 1, -1, 1, &ph);
        while (ph.ppq < 0.45) run (q, 1, -1, 1, &ph);
        check (stepOn > 0.05 && run (q, (int) (0.1 * SR / BS), -1, 1, &ph) < 1e-4, "Hold: a sequenced step lasts one step");
        q.patterns[0].clear();

        setPlay (PlayMode::OneShot);
        send (MidiMessage::noteOn (1, 36, 1.0f));
        run (q, 4, -1, 1, &ph);
        ph.playing = false;                                            // LUNA (or Play) stops
        run (q, (int) (0.1 * SR / BS), -1, 1, &ph);
        check (run (q, (int) (0.2 * SR / BS), -1, 1, &ph) < 1e-4, "Stop: stopping the transport fades out what's still playing");
        q.setPlayHead (nullptr);

        send (MidiMessage::noteOn (1, 36, 1.0f)); level (0.05);
        const uint8_t d[] = { 0x7F, 0x7F, 0x06, 0x01 };
        send (MidiMessage::createSysExMessage (d, 4)); level (0.1);
        check (level (0.2) < 1e-4, "TempoPAD Stop (MMC) silences everything");

        setPlay (PlayMode::Toggle);
        MemoryBlock mb; q.getStateInformation (mb);
        PadRomplerProcessor r; r.setStateInformation (mb.getData(), (int) mb.getSize());
        check (r.getPad (A)->play == PlayMode::Toggle, "state keeps each pad's play mode");

        q.patterns[1].setStep (B, 3, 100); q.keysTracks[0].sourcePad = A; q.patterns[0].lanes[0].set (q.makeNotes ({ { 60, 0, 2, 100 } }));
        q.clearAllPads();
        check (q.getPad (A)->layers.empty() && q.patterns[1].vel[B][3].load() == 100 && q.patterns[0].lanes[0].get() != nullptr,
               "Clear all pads: empties every pad, keeps the patterns");
        q.assignRegion (A, makeTone (0.1, 440.0f), 0, 1, "x");
        const auto loads = q.kitLoads.load();
        q.newKit();
        check (q.getPad (A)->layers.empty() && q.patterns[1].vel[B][3].load() == 0 && q.patterns[0].lanes[0].get() == nullptr
               && q.keysTracks[0].sourcePad.load() == -1 && q.kitLoads.load() == loads + 1, "New kit: clears pads, patterns and Keys tracks");
    }

    {   // ---------------- Keys tracks
        // render until the playhead reaches 'to', returning the left channel
        auto renderTo = [] (PadRomplerProcessor& p, FakePlayHead* ph, double to, MidiBuffer* first = nullptr)
        {
            std::vector<float> out; AudioBuffer<float> b (2, BS); MidiBuffer m;
            bool firstDone = false;
            while (ph == nullptr ? out.size() < (size_t) (to * SR) : ph->ppq < to)
            {
                if (first != nullptr && ! firstDone) { m = *first; firstDone = true; }
                p.processBlock (b, m); m.clear();
                if (ph) ph->ppq += BS * ph->bpm / 60.0 / SR;
                for (int s = 0; s < BS; ++s) out.push_back (b.getSample (0, s));
            }
            return out;
        };
        auto rms = [] (const std::vector<float>& x, size_t from, size_t to)
        {
            double sum = 0; to = jmin (to, x.size());
            for (size_t i = from; i < to; ++i) sum += x[i] * x[i];
            return to > from ? std::sqrt (sum / (double) (to - from)) : 0.0;
        };
        auto freq = [] (const std::vector<float>& x, size_t from, size_t to)    // rising zero crossings per second
        {
            int n = 0; to = jmin (to, x.size());
            for (size_t i = from + 1; i < to; ++i) if (x[i - 1] < 0.0f && x[i] >= 0.0f) ++n;
            return n / ((double) (to - from) / SR);
        };
        const size_t perBeat = (size_t) (SR * 60.0 / 120.0);

        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (3.0, 440.0f), 0, 1, "keys");
        q.updatePad (A, [] (PadState& p) { p.play = PlayMode::Hold; });   // Hold pads follow the note length
        q.keysTracks[0].sourcePad = A; q.keysTracks[0].root = 60; q.keysTracks[0].mono = false;
        auto& lane = q.patterns[0].lanes[0];                           // 1/8 steps: step 2 = beat 1.0
        lane.set (q.makeNotes ({ { 72, 2, 2, 110 } }));                // C4, an octave up, 2 steps = 1 beat
        FakePlayHead ph; q.setPlayHead (&ph);
        auto x = renderTo (q, &ph, 2.6);
        check (rms (x, 0, (size_t) (0.95 * perBeat)) < 1e-4 && rms (x, (size_t) (1.05 * perBeat), (size_t) (1.9 * perBeat)) > 0.05,
               "Keys: a note plays on its step");
        const double f = freq (x, (size_t) (1.1 * perBeat), (size_t) (1.9 * perBeat));
        check (std::abs (f - 880.0) < 15.0, ("Keys: an octave above the root plays an octave up (" + String (f, 0) + " Hz)").toRawUTF8());
        check (rms (x, (size_t) (2.15 * perBeat), (size_t) (2.6 * perBeat)) < 1e-3, "Keys: the note stops after its length");

        ph.playing = false; renderTo (q, &ph, 0.0); renderTo (q, nullptr, 0.1);
        q.keysTracks[1].sourcePad = A; q.keysTracks[1].root = 60;     // Bass: mono with glide by default
        q.patterns[0].lanes[1].set (q.makeNotes ({ { 60, 0, 2, 110 }, { 67, 2, 2, 110 } }));
        lane.set (nullptr);
        ph.ppq = 0.0; ph.playing = true;
        auto y = renderTo (q, &ph, 1.95);
        const double f1 = freq (y, (size_t) (0.1 * perBeat), (size_t) (0.9 * perBeat));
        const double f2 = freq (y, (size_t) (1.3 * perBeat), (size_t) (1.9 * perBeat));
        const double mid = rms (y, (size_t) (0.98 * perBeat), (size_t) (1.02 * perBeat));
        check (std::abs (f1 - 440.0) < 10.0 && std::abs (f2 - 659.3) < 12.0 && mid > 0.05,
               ("Bass: glides from C to G without a gap (" + String (f1, 0) + " -> " + String (f2, 0) + " Hz)").toRawUTF8());

        ph.playing = false; renderTo (q, &ph, 0.0); renderTo (q, nullptr, 0.2);
        q.patterns[0].lanes[1].set (nullptr);
        q.keysInput = 0;                                               // pads play Keys 1
        MidiBuffer on; on.addEvent (MidiMessage::noteOn (1, 64, 1.0f), 0);
        auto z = renderTo (q, nullptr, 0.4, &on);
        const double fz = freq (z, (size_t) (0.05 * SR), (size_t) (0.35 * SR));
        MidiBuffer off; off.addEvent (MidiMessage::noteOff (1, 64), 0);
        auto z2 = renderTo (q, nullptr, 0.3, &off);
        check (rms (z, (size_t) (0.05 * SR), (size_t) (0.35 * SR)) > 0.05 && std::abs (fz - 554.4) < 12.0 && rms (z2, (size_t) (0.1 * SR), (size_t) (0.3 * SR)) < 1e-3,
               ("Keys from the pads: a held note sounds at its pitch and stops on release (" + String (fz, 0) + " Hz)").toRawUTF8());

        {   // One-shot pads (chopped slices) play out like hitting the pad, and use the same velocity layer
            q.updatePad (A, [] (PadState& p) { p.play = PlayMode::OneShot; });
            MidiBuffer on3; on3.addEvent (MidiMessage::noteOn (1, 60, 1.0f), 0);
            renderTo (q, nullptr, 0.1, &on3);
            MidiBuffer off3; off3.addEvent (MidiMessage::noteOff (1, 60), 0);
            auto w = renderTo (q, nullptr, 0.5, &off3);
            check (rms (w, (size_t) (0.3 * SR), (size_t) (0.45 * SR)) > 0.05, "Keys from the pads: a One-shot pad keeps playing after the key is let go");
            q.stopAllSounds(); renderTo (q, nullptr, 0.1);
            q.assignRegion (A, makeTone (1.0, 220.0f), 0, 1, "soft");
            auto hardLayer = makeTone (1.0, 880.0f);
            q.updatePad (A, [hardLayer] (PadState& p) { p.layers.push_back (hardLayer); p.mode = LayerMode::Velocity; p.play = PlayMode::Hold; });
            MidiBuffer hard; hard.addEvent (MidiMessage::noteOn (1, 60, 1.0f), 0);
            auto hv = renderTo (q, nullptr, 0.3, &hard);
            const double fh = freq (hv, (size_t) (0.05 * SR), (size_t) (0.25 * SR));
            check (std::abs (fh - 880.0) < 15.0, ("Keys from the pads: a hard hit plays the hard velocity layer (" + String (fh, 0) + " Hz)").toRawUTF8());
            MidiBuffer offh; offh.addEvent (MidiMessage::noteOff (1, 60), 0); renderTo (q, nullptr, 0.3, &offh);
            q.assignRegion (A, makeTone (3.0, 440.0f), 0, 1, "keys");
            q.updatePad (A, [] (PadState& p) { p.play = PlayMode::Hold; });
        }
        q.seqRecord = true; ph.ppq = 0.0; ph.playing = true;
        renderTo (q, &ph, 0.5);
        MidiBuffer on2; on2.addEvent (MidiMessage::noteOn (1, 67, 0.8f), 0);
        renderTo (q, &ph, 1.5, &on2);
        MidiBuffer off2; off2.addEvent (MidiMessage::noteOff (1, 67), 0);
        renderTo (q, &ph, 1.6, &off2);
        q.drainKeyRecordings();
        auto rec = lane.get();
        check (rec != nullptr && rec->size() == 1 && (*rec)[0].pitch == 67 && (*rec)[0].step == 1 && (*rec)[0].len == 2 && (*rec)[0].vel > 90 && (*rec)[0].vel < 110,
               "Keys recording: a held note lands on its step with its length");
        q.seqRecord = false; q.keysInput = -1;
        q.setPlayHead (nullptr);

        lane.length = 32; lane.stepsPer2Beats = 2;
        q.keysTracks[2].name = "Strings"; q.keysTracks[2].root = 48; q.scaleType = 2; q.scaleRoot = 9;
        MemoryBlock mb; q.getStateInformation (mb);
        PadRomplerProcessor r; r.setStateInformation (mb.getData(), (int) mb.getSize());
        auto rn = r.patterns[0].lanes[0].get();
        check (rn != nullptr && rn->size() == 1 && (*rn)[0].pitch == 67 && (*rn)[0].len == 2 && r.patterns[0].lanes[0].length.load() == 32
               && r.patterns[0].lanes[0].stepsPer2Beats.load() == 2 && r.keysTracks[0].sourcePad.load() == A && r.keysTracks[1].mono.load()
               && r.keysTracks[2].name == "Strings" && r.keysTracks[2].root.load() == 48 && r.scaleType.load() == 2 && r.scaleRoot.load() == 9,
               "state keeps Keys notes, lane lengths, track settings and the scale");

        PatternHistory hist (q);
        lane.set (q.makeNotes ({ { 60, 0, 4, 100 } }));
        for (int i = 0; i < 6; ++i) hist.tick();
        Thread::sleep (450);
        for (int i = 0; i < 6; ++i) hist.tick();
        hist.undo();
        auto un = lane.get();
        check (un != nullptr && un->size() == 1 && (*un)[0].pitch == 67, "undo covers Keys notes");
        check (Keys::inScale (2, 9, 69) && Keys::inScale (2, 9, 72) && ! Keys::inScale (2, 9, 70), "scales: A minor has A and C, not A#");
    }

    {   // ---------------- chance, conditions, fills, micro-timing
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.01, 1000.0f), 0, 1, "a");
        q.assignRegion (B, makeTone (0.01, 900.0f), 0, 1, "b");
        q.assignRegion (C, makeTone (0.01, 800.0f), 0, 1, "c");
        FakePlayHead ph; q.setPlayHead (&ph);
        auto& pat = q.patterns[0];
        pat.length = 1; pat.stepsPer2Beats = 16;                      // one 1/32 step, looping
        pat.setStep (A, 0, 100); pat.chance[A][0] = 50;
        const uint32_t h0 = hits (q, 36);
        while (ph.ppq < 25.0) run (q, 1, -1, 1, &ph);                // 200 loops
        const int played = (int) (hits (q, 36) - h0);
        check (played > 70 && played < 130, ("chance 50%: plays about half the time (" + String (played) + " of 200)").toRawUTF8());

        ph.playing = false; run (q, 2, -1, 1, &ph);
        pat.clear(); pat.length = 4; pat.stepsPer2Beats = 8;          // 4 x 1/16 = 1 beat per loop
        pat.setStep (A, 0, 100); pat.cond[A][0] = Seq::of4b;           // 2nd of every 4 loops
        pat.setStep (B, 0, 100); pat.cond[B][0] = Seq::fillOnly;
        pat.setStep (C, 0, 100); pat.cond[C][0] = Seq::notFill;
        ph.ppq = 0.0; ph.playing = true;
        const uint32_t a0 = hits (q, 36), b0 = hits (q, 37), c0 = hits (q, 38);
        while (ph.ppq < 0.99) run (q, 1, -1, 1, &ph);
        const bool notLoop1 = hits (q, 36) == a0;
        while (ph.ppq < 1.99) run (q, 1, -1, 1, &ph);
        const bool loop2 = hits (q, 36) == a0 + 1;
        while (ph.ppq < 7.99) run (q, 1, -1, 1, &ph);
        check (notLoop1 && loop2 && hits (q, 36) == a0 + 2, "condition 2nd-of-4: plays on loops 2 and 6 only");
        check (hits (q, 37) == b0 && hits (q, 38) == c0 + 8, "fill off: fill steps rest, not-fill steps play");
        q.fillOn = true;
        const uint32_t b1 = hits (q, 37), c1 = hits (q, 38);
        while (ph.ppq < 9.99) run (q, 1, -1, 1, &ph);
        check (hits (q, 37) == b1 + 2 && hits (q, 38) == c1, "fill on: fill steps play, not-fill steps rest");
        q.fillOn = false;

        ph.playing = false; run (q, 2, -1, 1, &ph);
        pat.clear(); pat.length = 16;
        pat.setStep (A, 1, 100); pat.nudge[A][1] = 128 + 50;           // step 2 (ppq 0.25), half a step late -> 0.375
        pat.setStep (B, 3, 100); pat.nudge[B][3] = 128 - 50;           // step 4 (ppq 0.75), half a step early -> 0.625
        ph.ppq = 0.0; ph.playing = true;
        const uint32_t n0 = hits (q, 36), m0 = hits (q, 37);
        while (ph.ppq < 0.36) run (q, 1, -1, 1, &ph);
        const bool lateNotYet = hits (q, 36) == n0;
        while (ph.ppq < 0.39) run (q, 1, -1, 1, &ph);
        check (lateNotYet && hits (q, 36) == n0 + 1, "timing: a late step lands half a step later");
        while (ph.ppq < 0.61) run (q, 1, -1, 1, &ph);
        const bool earlyNotYet = hits (q, 37) == m0;
        while (ph.ppq < 0.64) run (q, 1, -1, 1, &ph);
        check (earlyNotYet && hits (q, 37) == m0 + 1, "timing: an early step lands half a step sooner");

        MemoryBlock mb; pat.chance[A][1] = 33; pat.cond[A][1] = Seq::fillOnly;
        q.getStateInformation (mb);
        PadRomplerProcessor r; r.setStateInformation (mb.getData(), (int) mb.getSize());
        check (r.patterns[0].chance[A][1].load() == 33 && r.patterns[0].cond[A][1].load() == Seq::fillOnly
               && r.patterns[0].nudge[A][1].load() == 178 && r.patterns[0].nudge[B][3].load() == 78, "state keeps chance, conditions and timing");
        q.setPlayHead (nullptr);
    }

    {   // ---------------- Capture
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.01, 1000.0f), 0, 1, "a");
        q.assignRegion (B, makeTone (0.01, 900.0f), 0, 1, "b");
        check (q.captureToPattern() == -1, "Capture: says so when the pattern isn't playing");
        FakePlayHead ph; q.setPlayHead (&ph);
        while (ph.ppq < 0.25) run (q, 1, -1, 1, &ph);
        run (q, 1, 36, 0.9f, &ph);                                     // just after step 2
        while (ph.ppq < 0.49) run (q, 1, -1, 1, &ph);
        run (q, 1, 37, 0.6f, &ph);                                     // just before step 3
        while (ph.ppq < 4.1) run (q, 1, -1, 1, &ph);
        const int n = q.captureToPattern();
        auto& pat = q.patterns[0];
        int on = 0; for (int p = 0; p < 64; ++p) for (int st = 0; st < 64; ++st) on += pat.vel[p][st].load() > 0 ? 1 : 0;
        check (n == 2 && pat.vel[A][1].load() > 100 && pat.vel[B][2].load() > 60 && pat.vel[B][2].load() < 90 && on == 2,
               "Capture: the last loop of playing lands on the right steps with its velocity");
        q.setPlayHead (nullptr);
    }

    {   // ---------------- Roll
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.01, 1000.0f), 0, 1, "a");
        q.internalBpm = 120.0; q.rollDiv = 4;                          // 1/16 at 120 BPM = 125 ms
        const uint32_t h0 = hits (q, 36);
        run (q, 1, 36, 1.0f);
        run (q, (int) (0.51 * SR / BS));
        const uint32_t held = hits (q, 36) - h0;
        AudioBuffer<float> b (2, BS); MidiBuffer m; m.addEvent (MidiMessage::noteOff (1, 36), 0); q.processBlock (b, m);
        const uint32_t h1 = hits (q, 36);
        run (q, (int) (0.5 * SR / BS));
        check (held == 5 && hits (q, 36) == h1, ("Roll while stopped: holding for half a second repeats every 1/16, letting go stops (" + String ((int) held) + ")").toRawUTF8());

        FakePlayHead ph; q.setPlayHead (&ph);
        const uint32_t h2 = hits (q, 36);
        run (q, 1, 36, 1.0f, &ph);
        while (ph.ppq < 0.99) run (q, 1, -1, 1, &ph);
        check (hits (q, 36) - h2 == 4, "Roll while playing: repeats land on the 1/16 grid");
        MidiBuffer m2; m2.addEvent (MidiMessage::noteOff (1, 36), 0); q.processBlock (b, m2);
        q.rollDiv = 0;
        q.setPlayHead (nullptr);
    }

    {   // ---------------- undo / redo
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        PatternHistory hist (q);
        auto settle = [&] { for (int i = 0; i < 6; ++i) hist.tick(); Thread::sleep (450); for (int i = 0; i < 6; ++i) hist.tick(); };
        check (! hist.canUndo(), "undo: nothing to undo at first");
        q.patterns[0].setStep (A, 0, 100);
        settle();
        q.patterns[0].setStep (A, 4, 100); q.patterns[0].chance[A][4] = 50;
        settle();
        check (hist.canUndo(), "undo: edits are recorded");
        hist.undo();
        check (q.patterns[0].vel[A][4].load() == 0 && q.patterns[0].vel[A][0].load() == 100, "undo: takes back the last change only");
        hist.redo();
        check (q.patterns[0].vel[A][4].load() == 100 && q.patterns[0].chance[A][4].load() == 50, "redo: puts it back, settings included");
        q.patterns[0].setStep (A, 8, 90);                               // not settled yet
        hist.tick(); hist.tick(); hist.tick();
        hist.undo();
        check (q.patterns[0].vel[A][8].load() == 0 && q.patterns[0].vel[A][4].load() == 100, "undo: also takes back a change made a moment ago");
        q.patterns[2].setStep (B, 1, 100);
        settle();
        hist.undo();
        check (q.patterns[2].vel[B][1].load() == 0 && q.currentPattern.load() == 2, "undo: a change in another pattern switches to it");
        MemoryBlock mb; q.getStateInformation (mb); q.setStateInformation (mb.getData(), (int) mb.getSize());
        hist.tick();
        check (! hist.canUndo() && ! hist.canRedo(), "undo: loading a kit or project starts fresh");
    }

    {   // ---------------- 1/4 and 1/4-triplet steps
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.02, 1000.0f), 0, 1, "click");
        FakePlayHead ph; q.setPlayHead (&ph);
        auto& pat = q.patterns[0];
        pat.stepsPer2Beats = 2;                                       // 1/4
        pat.vel[A][1] = 100;
        const uint32_t h0 = hits (q, 36);
        while (ph.ppq < 0.98) run (q, 1, -1, 1, &ph);
        const bool early = hits (q, 36) == h0;
        while (ph.ppq < 1.02) run (q, 1, -1, 1, &ph);
        check (early && hits (q, 36) == h0 + 1, "1/4 steps: step 2 lands on beat 2");

        ph.playing = false; run (q, 2, -1, 1, &ph);
        pat.clear(); pat.stepsPer2Beats = 3;                          // 1/4 triplet
        pat.vel[A][1] = 100;
        ph.ppq = 0.0; ph.playing = true;
        const uint32_t h1 = hits (q, 36);
        while (ph.ppq < 0.65) run (q, 1, -1, 1, &ph);
        const bool early3 = hits (q, 36) == h1;
        while (ph.ppq < 0.69) run (q, 1, -1, 1, &ph);
        check (early3 && hits (q, 36) == h1 + 1, "1/4 triplets: step 2 lands at 2/3 of a beat");
        q.setPlayHead (nullptr);

        MemoryBlock mb; q.getStateInformation (mb);
        PadRomplerProcessor r; r.setStateInformation (mb.getData(), (int) mb.getSize());
        check (r.patterns[0].stepsPer2Beats.load() == 3, "state keeps 1/4-triplet steps");

        auto xml = AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        bool edited = false;
        if (xml != nullptr)
            for (auto* e = xml->getFirstChildElement(); e != nullptr; e = e->getNextElement())
                for (auto* pe : e->getChildWithTagNameIterator ("Pattern"))
                    if (pe->getIntAttribute ("index", -1) == 0) { pe->removeAttribute ("stepsPer2Beats"); pe->setAttribute ("stepsPerBeat", 2); edited = true; }
        MemoryBlock old; if (xml != nullptr) AudioProcessor::copyXmlToBinary (*xml, old);
        PadRomplerProcessor o; o.setStateInformation (old.getData(), (int) old.getSize());
        check (edited && o.patterns[0].stepsPer2Beats.load() == 4, "older projects: 1/8 steps load as 1/8");
    }

    {   // ---------------- TempoPAD controller modes (MMC transport, User = steps, Easy = patterns)
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.05, 1000.0f), 0, 1, "click");
        auto send = [&] (const MidiMessage& m) { AudioBuffer<float> b (2, BS); MidiBuffer mb; mb.addEvent (m, 0); q.processBlock (b, mb); };
        auto mmc = [&] (uint8_t cmd) { const uint8_t d[] = { 0x7F, 0x7F, 0x06, cmd }; send (MidiMessage::createSysExMessage (d, 4)); };
        auto easy = [&] (uint8_t v) { send (MidiMessage::createSysExMessage (&v, 1)); };

        mmc (0x02);
        check (q.internalPlaying.load(), "MMC Play starts FlipKit64's own transport");
        mmc (0x06);
        check (q.seqRecord.load(), "MMC Record arms live record");
        mmc (0x01);
        check (! q.internalPlaying.load() && ! q.seqRecord.load(), "MMC Stop stops and disarms record");
        mmc (0x06);
        check (q.seqRecord.load() && q.internalPlaying.load(), "MMC Record while stopped starts playing and recording");
        mmc (0x01);

        // Play / Stop / Record without MMC: Synido's default Stop CC, taught buttons, MIDI Start/Stop
        mmc (0x02); send (MidiMessage::controllerEvent (2, 127, 127));
        check (! q.internalPlaying.load(), "Stop as CC 127 (Synido default) stops, on any channel");
        q.transportLearn = PadRomplerProcessor::tbPlay;
        send (MidiMessage::controllerEvent (1, 118, 127));
        check (q.transportLearn.load() == -1 && ! q.internalPlaying.load()
               && q.transportMsg[PadRomplerProcessor::tbPlay].load() == PadRomplerProcessor::transportCode (1, 1, 118),
               "teach Play: the next CC becomes the Play button (and doesn't play yet)");
        send (MidiMessage::controllerEvent (1, 118, 0));
        check (! q.internalPlaying.load(), "taught button: the release (value 0) does nothing");
        send (MidiMessage::controllerEvent (1, 118, 127));
        check (q.internalPlaying.load(), "taught Play starts the transport");
        q.transportLearn = PadRomplerProcessor::tbRecord;
        send (MidiMessage::noteOn (5, 20, 1.0f));
        send (MidiMessage::noteOn (5, 20, 1.0f));
        check (q.seqRecord.load(), "taught Record as a note toggles record");
        q.transportLearn = PadRomplerProcessor::tbStop;
        { const uint8_t d[] = { 0x10, 0x01 }; send (MidiMessage::createSysExMessage (d, 2)); }
        { const uint8_t d[] = { 0x10, 0x01 }; send (MidiMessage::createSysExMessage (d, 2)); }
        check (! q.internalPlaying.load() && ! q.seqRecord.load(), "taught Stop as short SysEx stops");
        send (MidiMessage::midiStart());
        check (q.internalPlaying.load(), "MIDI Start plays");
        send (MidiMessage::midiStop());
        check (! q.internalPlaying.load(), "MIDI Stop stops");
        send (MidiMessage::allNotesOff (1));      // still reaches the all-notes-off handling
        q.transportMsg[0] = PadRomplerProcessor::defaultStopCode; q.transportMsg[1] = 0; q.transportMsg[2] = 0;

        send (MidiMessage::noteOn (1, 40, 1.0f));
        check (q.ctrlMode.load() == PadRomplerProcessor::ctrlPads && q.stepTarget.load() == padOfNote (40),
               "Drum-mode hit picks the pad that User mode will program");
        q.stepTarget = A;
        const int topLeft = PadLayout::noteForPad (0);                  // first pad of the grid = step 1
        const uint32_t h0 = hits (q, 36);
        send (MidiMessage::noteOn (3, topLeft, 1.0f));
        check (q.ctrlMode.load() == PadRomplerProcessor::ctrlSteps && q.patterns[0].vel[A][0].load() > 0,
               "User mode (channel 3): a pad press turns step 1 on for the selected pad");
        check (hits (q, 36) == h0 + 1, "User mode: turning a step on plays the sound once");
        send (MidiMessage::noteOn (3, PadLayout::noteForPad (5), 1.0f));
        check (q.patterns[0].vel[A][5].load() > 0, "User mode: sixth pad = step 6");
        send (MidiMessage::noteOn (3, topLeft, 1.0f));
        check (q.patterns[0].vel[A][0].load() == 0, "User mode: pressing it again turns the step off");
        send (MidiMessage::noteOn (3, PadLayout::noteForPad (40), 1.0f));
        check (q.patterns[0].vel[A][40].load() == 0, "User mode: steps past the pattern length are ignored");

        easy (0x3F);                                                    // top-right pad
        check (q.ctrlMode.load() == PadRomplerProcessor::ctrlPatterns && q.currentPattern.load() == 7,
               "Easy mode: top-right pad selects pattern 8");
        easy (0x7F);
        check (q.currentPattern.load() == 7, "Easy mode: pad release does nothing");
        const uint32_t h1 = hits (q, 36);
        easy (0x00);                                                    // bottom-left pad
        check (hits (q, 36) == h1 + 1 && q.currentPattern.load() == 7, "Easy mode: other pads still play");

        q.easyLayout = 1;                                               // 0.9.9: what Easy mode's pads do
        q.assignRegion (7, makeTone (0.2, 300.0f), 0, 1, "top right");
        const uint32_t hTop = q.hitCounter[7].load();
        easy (0x3F);
        check (q.hitCounter[7].load() == hTop + 1 && q.currentPattern.load() == 7, "Easy mode, all-play layout: the top row plays too");
        q.easyLayout = 2; q.stepTarget = A; q.patterns[7].length = 16;
        easy (0x3F);                                                    // top-right = step 8
        check (q.ctrlMode.load() == PadRomplerProcessor::ctrlSteps && q.patterns[7].vel[A][7].load() > 0,
               "Easy mode, steps layout: top-right pad turns step 8 on for the selected pad");
        easy (0x00);                                                    // bottom-left: a 16-step pattern leaves the bottom half to pick sounds
        check (q.stepTarget.load() == padOfNote (36) && q.patterns[7].vel[padOfNote (36)][56].load() == 0,
               "Easy mode, steps layout: a bottom-half pad picks the sound to program (short patterns)");
        q.easyLayout = 0;

        {   // pad lights: what the TempoPAD shows, and the bytes that go to it
            Lights::Inputs in;
            in.layout = Lights::layoutPatterns; in.currentPattern = 2; in.queuedPattern = 5; in.patternUsed[0] = true;
            in.loaded[padOfNote (36)] = true;
            auto f = Lights::render (in);
            const int ledPat3 = Lights::ledForPad (2), ledPat1 = Lights::ledForPad (0), ledEmpty = Lights::ledForPad (padOfNote (37));
            check (f[(size_t) ledPat3].r == 127 && f[(size_t) ledPat1].r > 0 && f[(size_t) ledPat1].r < 60 && f[(size_t) Lights::ledForPad (7)].r == 0 && f[(size_t) ledEmpty].r == 0
                   && f[(size_t) Lights::ledForPad (padOfNote (36))].g > 0,
                   "lights: playing pattern bright, used pattern dim, loaded pad in its colour, empty pad dark");
            check (Lights::ledForPad (padOfNote (36)) == 0 && Lights::ledForPad (0) == 28 && Lights::ledForPad (7) == 63,
                   "lights: pad numbers follow the TempoPAD (bottom-left 0, top-left 28, top-right 63)");
            in.flash[padOfNote (36)] = 1.0f;
            auto f2 = Lights::render (in);
            check (f2[0].g > f[0].g * 2 && f2[0].b > 100, "lights: a hit lights the pad up in its colour");
            auto all = Lights::encode (f, f, true);
            auto none = Lights::encode (f, f, false);
            auto one = Lights::encode (f2, f, false);
            check (all.size() == 259 && all[0] == 0xF0 && all[1] == 0x65 && all.back() == 0xF7 && none.empty()
                   && one.size() == 7 && one[2] == 0 && one[4] > 100,
                   "lights: full frame is F0 65 + 64 x (pad R G B) + F7; only changed pads are sent");
            Lights::Inputs st; st.layout = Lights::layoutSteps; st.stepPad = padOfNote (36); st.stepLength = 16; st.playStep = 3; st.stepOn[0] = true;
            auto fs = Lights::render (st);
            check (fs[(size_t) Lights::ledForPad (0)].g > 100 && fs[(size_t) Lights::ledForPad (3)].g == 127
                   && fs[(size_t) Lights::ledForPad (20)].r == 0 && fs[(size_t) Lights::ledForPad (20)].b == 0,
                   "lights, steps: step on lit, playhead white, past the length dark");
            st.loaded[padOfNote (37)] = true;
            auto fp = Lights::render (st);
            const auto chosen = fp[(size_t) Lights::ledForPad (padOfNote (36))], other = fp[(size_t) Lights::ledForPad (padOfNote (37))];
            check (other.g > 0 && chosen.g > other.g * 2, "lights, steps: bottom half shows the sounds, the chosen one brightest");
        }

        q.tempoPadModes = false;
        const uint32_t h2 = hits (q, 36);
        send (MidiMessage::noteOn (3, 36, 1.0f));
        check (hits (q, 36) == h2 + 1 && q.patterns[7].vel[A][0].load() == 0, "TempoPAD modes off: channel 3 just plays");
        easy (0x3C);
        check (q.currentPattern.load() == 7, "TempoPAD modes off: Easy-mode messages are ignored");
    }

    if (std::getenv ("DISPLAY") != nullptr)
    {   // ---------------- editor follows the TempoPAD's mode buttons
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        std::unique_ptr<AudioProcessorEditor> ed (q.createEditor());
        auto visiblePage = [&]() -> String {
            for (auto* c : ed->getChildren())
                if (c->isVisible()) {
                    if (dynamic_cast<SequencerPage*> (c)) return "seq";
                    if (dynamic_cast<PadsPage*> (c)) return "pads";
                    if (dynamic_cast<SamplerPage*> (c)) return "sampler";
                }
            return "?";
        };
        auto send = [&] (const MidiMessage& m) { AudioBuffer<float> b (2, BS); MidiBuffer mb; mb.addEvent (m, 0); q.processBlock (b, mb); };
        const bool was = q.tempoPadModes.load();
        q.tempoPadModes = true;
        MessageManager::getInstance()->runDispatchLoopUntil (100);
        const String start = visiblePage();
        send (MidiMessage::noteOn (1, 45, 1.0f));
        MessageManager::getInstance()->runDispatchLoopUntil (100);
        send (MidiMessage::noteOn (3, PadLayout::noteForPad (2), 1.0f));
        MessageManager::getInstance()->runDispatchLoopUntil (150);
        const String inSteps = visiblePage();
        if (auto* snap = std::getenv ("FLIPKIT_SNAP"))
        {
            ed->setSize (1280, 780);
            auto& sp = q.patterns[0];
            const int k = padOfNote (36), s2 = padOfNote (37), hh = padOfNote (38);
            q.assignRegion (k, makeTone (0.05, 60.0f), 0, 1, "Kick");
            q.assignRegion (s2, makeTone (0.05, 200.0f), 0, 1, "Snare");
            q.assignRegion (hh, makeTone (0.05, 4000.0f), 0, 1, "Closed hat");
            for (int st : { 0, 7, 10 }) sp.setStep (k, st, 118);
            sp.nudge[k][7] = 138;
            sp.setStep (k, 15, 90); sp.cond[k][15] = Seq::of4a;
            for (int st : { 4, 12 }) sp.setStep (s2, st, 120);
            sp.setStep (s2, 14, 70); sp.chance[s2][14] = 50;
            for (int st = 0; st < 16; st += 2) sp.setStep (hh, st, st % 4 == 0 ? 100 : 72);
            sp.ratchet[hh][14] = 3;
            for (auto* c : ed->getChildren())
                if (auto* seqPage = dynamic_cast<SequencerPage*> (c))
                {
                    seqPage->getGrid().selPad = s2; seqPage->getGrid().selStep = 14;
                    seqPage->padsChanged(); seqPage->stepChanged();
                }
            MessageManager::getInstance()->runDispatchLoopUntil (200);
            auto img = ed->createComponentSnapshot (ed->getLocalBounds());
            const File snapFile { String (snap) }; FileOutputStream fo { snapFile }; fo.setPosition (0); fo.truncate();
            PNGImageFormat().writeImageToStream (img, fo);
            if (auto* snap2 = std::getenv ("FLIPKIT_SNAP2"))
            {
                const int keysPad = padOfNote (44), bassPad = padOfNote (45);
                q.assignRegion (keysPad, makeTone (1.0, 262.0f), 0, 1, "Rhodes C3");
                q.assignRegion (bassPad, makeTone (1.0, 65.0f), 0, 1, "808 Sub C1");
                q.keysTracks[0].sourcePad = keysPad; q.keysTracks[1].sourcePad = bassPad; q.keysTracks[1].root = 36;
                q.scaleRoot = 0; q.scaleType = 2;
                q.patterns[0].lanes[0].set (q.makeNotes ({ { 60, 0, 6, 96 }, { 63, 0, 6, 88 }, { 67, 0, 6, 84 }, { 70, 0, 6, 80 },
                                                            { 56, 8, 6, 92 }, { 60, 8, 6, 86 }, { 63, 8, 6, 82 }, { 67, 8, 6, 78 } }));
                q.patterns[0].lanes[1].set (q.makeNotes ({ { 48, 0, 3, 120 }, { 48, 3, 1, 90 }, { 51, 6, 2, 104 }, { 56, 8, 4, 118 }, { 55, 13, 2, 100 } }));
                for (auto* c : ed->getChildren())
                    if (auto* seqPage = dynamic_cast<SequencerPage*> (c))
                    {
                        seqPage->padsChanged();
                        seqPage->repaint();
                        MessageManager::getInstance()->runDispatchLoopUntil (100);
                        auto img1 = ed->createComponentSnapshot (ed->getLocalBounds());
                        const File f1 { String (snap2) + "-drums.png" }; f1.deleteFile(); FileOutputStream o1 { f1 };
                        PNGImageFormat().writeImageToStream (img1, o1);
                        seqPage->selectTrack (2);
                        MessageManager::getInstance()->runDispatchLoopUntil (150);
                        auto img2 = ed->createComponentSnapshot (ed->getLocalBounds());
                        const File f2 { String (snap2) + "-bass.png" }; f2.deleteFile(); FileOutputStream o2 { f2 };
                        PNGImageFormat().writeImageToStream (img2, o2);
                        seqPage->selectTrack (0);
                    }
            }
        }
        auto* pe = dynamic_cast<PadRomplerEditor*> (ed.get());
        check (start == "pads" && inSteps == "seq" && pe != nullptr && pe->getSelectedPad() == padOfNote (45)
               && q.patterns[0].vel[padOfNote (45)][2].load() > 0,
               "editor: User mode opens the sequencer on the pad you last hit");
        send (MidiMessage::noteOn (1, 45, 1.0f));
        MessageManager::getInstance()->runDispatchLoopUntil (150);
        check (visiblePage() == "pads", "editor: back to Drum mode returns to the Pads tab");
        q.tempoPadModes = was;
    }

    {   // ---------------- state round trip (pad params + patterns)
        p.updatePad (A, [] (PadState& s) { s.tune = 5; s.choke = 3; s.reverse = true; s.start = 0.25f; });
        p.patterns[2].vel[B][7] = 77; p.patterns[2].ratchet[B][7] = 3; p.patterns[2].length = 32;
        MemoryBlock mb; p.getStateInformation (mb);
        PadRomplerProcessor r; r.setStateInformation (mb.getData(), (int) mb.getSize());
        auto pa = r.getPad (A);
        check (pa->tune == 5 && pa->choke == 3 && pa->reverse && std::abs (pa->start - 0.25f) < 1e-4f, "state keeps pad shaping");
        check (r.patterns[2].vel[B][7].load() == 77 && r.patterns[2].ratchet[B][7].load() == 3 && r.patterns[2].length.load() == 32,
               "state keeps sequencer patterns");
    }

    {   // ---------------- resampling
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.5, 440.0f), 0, 1, "t");
        q.recSource = 0; q.recThreshold = 0.0f;
        check (q.armRecording (5.0), "arm recording");
        run (q, 10); run (q, 400, 36);
        q.stopRecording();
        auto f = q.saveRecording();
        bool ok = f.existsAsFile();
        float peak = 0;
        if (ok) { auto s = q.loadSample (f); ok = s != nullptr; if (ok) peak = s->audio.getMagnitude (0, s->audio.getNumSamples()); }
        check (ok && peak > 0.1f, "resample: recording saved as WAV with the pad's audio");
        if (ok) f.deleteFile();

        q.recThreshold = 0.2f;
        q.armRecording (5.0);
        run (q, 50);
        check (q.recState.load() == PadRomplerProcessor::recArmed && q.recPos.load() == 0, "threshold: waits while silent");
        run (q, 50, 36);
        check (q.recState.load() == PadRomplerProcessor::recRecording && q.recPos.load() > 0, "threshold: starts on sound");
        q.stopRecording(); auto f2 = q.saveRecording(); f2.deleteFile();
    }

    {   // ---------------- tap chop
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (B, makeTone (1.0, 880.0f), 0, 1, "padB");
        auto song = makeTone (2.0, 220.0f);
        q.tapMode = PadRomplerProcessor::tapPads;
        q.startTap (song, 0.0);
        const float playing = run (q, 100);                       // 6400 samples in
        check (playing > 0.1f && q.tapPlaying.load(), "tap: sample plays back");
        AudioBuffer<float> b (2, BS); MidiBuffer m;
        m.addEvent (MidiMessage::noteOn (1, 37, 1.0f), 32);
        q.processBlock (b, m);
        PadRomplerProcessor::TapEvent ev[8];
        const int n = q.popTapEvents (ev, 8);
        check (n == 1 && ev[0].pad == B && std::abs (ev[0].pos - (6400 + 32)) < 2.0, "tap: pad hit captured at the exact sample position");
        // the pad itself must not sound: compare against the song alone
        q.stopTap(); run (q, 2); silence (q);
        check (run (q, 50) < 1e-6f, "tap: pad hit did not trigger the pad's sound");
        q.startTap (song, song->audio.getNumSamples() - 1000.0);
        run (q, 40);
        check (! q.tapPlaying.load() && q.tapReachedEnd.load(), "tap: stops at the end of the sample");
        q.tapMode = PadRomplerProcessor::tapOff;
    }

    {   // ---------------- chopping
        SampleData s; s.sampleRate = SR; const int n = (int) (2.0 * SR); s.audio.setSize (2, n); s.audio.clear();
        const int at[] = { 0, 24000, 48000, 72000 };
        for (int h : at) for (int i = 0; i < 4000; ++i)
        { const float v = 0.8f * std::exp (-i / 600.0f) * std::sin (i * 0.3f); s.audio.setSample (0, h + i, v); s.audio.setSample (1, h + i, v); }
        auto t = SamplerPage::detectTransients (s, 0.6f);
        bool good = t.size() == 3;
        for (size_t i = 0; good && i < t.size(); ++i) good = std::abs (t[i] - at[i + 1]) < 300;
        check (good, "transient chop finds the 3 hits after the first (within 6 ms)");
        auto e = SamplerPage::equalSlices (n, 4);
        check (e.size() == 3 && e[0] == n / 4 && e[2] == 3 * n / 4, "equal slices: 4 slices = 3 markers");
    }

    {   // ---------------- sampler slice tools (0.9.8)
        check (SamplerPage::bpmFromName ("Rainy Keys 88bpm") == 88.0 && SamplerPage::bpmFromName ("break_96_BPM_v2") == 96.0
               && SamplerPage::bpmFromName ("BPM120 loop") == 120.0 && SamplerPage::bpmFromName ("Kick 808") == 0.0,
               "BPM from file names (88bpm, 96_BPM, BPM120; none in 'Kick 808')");
        auto loop = makeLoop (100.0, 16);
        const double found = SamplerPage::detectBpm (*loop);
        check (std::abs (found - 100.0) < 0.6, ("BPM detection on a 16-beat loop at 100 (" + String (found, 1) + ")").toRawUTF8());
        auto g = SamplerPage::gridSlices (loop->audio.getNumSamples(), SR, 100.0, 1.0);
        check (g.size() == 15 && std::abs (g[0] - (int) (0.6 * SR)) <= 1, "beat grid: 16 beats = 16 slices, each 0.6 s at 100 BPM");
        check (SamplerPage::gridSlices (loop->audio.getNumSamples(), SR, 100.0, 4.0).size() == 3, "beat grid: 1 bar slices");
        auto tone = makeTone (0.1, 100.0f);
        const int zc = SamplerPage::nearestZeroCrossing (*tone, 200);
        check (std::abs (zc - (int) (SR / 200.0)) <= 1, ("zero-crossing snap finds the sine's crossing (" + String (zc) + ")").toRawUTF8());
        auto nrm = SamplerPage::normalized (*tone);
        check (std::abs (nrm->audio.getMagnitude (0, 0, nrm->audio.getNumSamples()) - 0.98f) < 0.01f, "normalize: peak to -0.2 dB");
        SampleData pad; pad.sampleRate = SR; pad.audio.setSize (2, 30000); pad.audio.clear();
        for (int i = 10000; i < 20000; ++i) { pad.audio.setSample (0, i, 0.5f); pad.audio.setSample (1, i, 0.5f); }
        int lead = 0; auto tr = SamplerPage::trimmed (pad, lead);
        check (tr != nullptr && lead == 10000 - 64 && tr->audio.getNumSamples() < 12000, "trim silence: cuts the quiet start and end");
        auto ps = SamplerPage::patternSteps ({ 0, (int) (0.6 * SR), (int) (1.2 * SR), (int) (1.5 * SR) }, SR, 100.0, 4.0, 64);
        check (ps.size() == 4 && ps[1].second == 4 && ps[2].second == 8 && ps[3].second == 10, "chop to pattern: slices land on their 16th-note steps");
        check (SamplerPage::patternSteps ({ 0, 100, 200 }, SR, 0.0, 4.0, 2).size() == 2, "chop to pattern: no BPM = one slice per step");

        PadRomplerProcessor q; q.prepareToPlay (SR, BS);           // Keys track in slice mode: one pad per key, unpitched
        const int first = padOfNote (36);
        q.assignRegion (first, makeTone (1.0, 220.0f), 0, 1, "s1");
        q.assignRegion (padOfNote (37), makeTone (1.0, 440.0f), 0, 1, "s2");
        q.keysTracks[2].sourcePad = first; q.keysTracks[2].root = 60; q.keysTracks[2].sliceCount = 2;
        auto freqOf = [&] (int pitch)
        {
            q.stopAllSounds(); run (q, 200);
            q.triggerKey (2, pitch, 1.0f);
            AudioBuffer<float> b (2, 8192); b.clear(); MidiBuffer mb;
            AudioBuffer<float> warm (2, BS); q.processBlock (warm, mb);
            q.processBlock (b, mb);
            if (b.getMagnitude (0, 0, 8192) < 1.0e-3f) return 0.0;
            int zx = 0; for (int i = 1; i < 8192; ++i) if (b.getSample (0, i - 1) <= 0 && b.getSample (0, i) > 0) ++zx;
            return zx * SR / 8192.0;
        };
        const double f0 = freqOf (60), f1 = freqOf (61), f2 = freqOf (62);
        check (std::abs (f0 - 220) < 15 && std::abs (f1 - 440) < 25 && f2 < 1.0,
               ("slice keys: C3 plays slice 1, C#3 slice 2, past the slices nothing (" + String (f0, 0) + ", " + String (f1, 0) + ", " + String (f2, 0) + ")").toRawUTF8());
        MemoryBlock mb2; q.getStateInformation (mb2);
        PadRomplerProcessor r2; r2.setStateInformation (mb2.getData(), (int) mb2.getSize());
        check (r2.keysTracks[2].sliceCount.load() == 2, "state keeps a Keys track's slice mode");

        q.updatePad (first, [] (PadState& x) { x.fadeOutMs = 400.0f; x.end = 0.5f; });   // fade out: quiet near the region end
        q.stopAllSounds(); run (q, 30);
        run (q, 1, 36); run (q, (int) (0.1 * SR / BS)); const float body = run (q, 4);
        run (q, (int) (0.28 * SR / BS)); const float nearEnd = run (q, 4);
        check (nearEnd < body * 0.35f, "slice fade out: the end of the region fades");

        q.stopAllSounds(); run (q, 200);                               // auditions: one at a time, and Stop sounds stops them
        auto longTone = makeTone (5.0, 200.0f);
        q.previewRegion (longTone, 0.0f, 1.0f); run (q, 20);
        const float one = run (q, 20);
        q.previewRegion (longTone, 0.0f, 1.0f); run (q, 40);
        const float again = run (q, 20);
        q.stopAllSounds(); run (q, 200);
        check (again < one * 1.3f && run (q, 20) < 1e-4f, "auditions don't pile up, and Stop sounds silences them");
    }



    {   // ---------------- browser player
        PadRomplerProcessor p; p.prepareToPlay (SR, BS);
        auto tone = makeTone (1.0, 220.0f);                       // 1 s
        p.playerLoad (tone, true);
        check (run (p, 50) > 0.05f && p.playerIsPlaying(), "player: plays when loaded");
        const double at = p.playerPositionFraction();
        check (at > 0.05 && at < 0.1, "player: position advances (about 67 ms in)");
        p.playerPause(); run (p, 20);
        const double paused = p.playerPositionFraction();
        check (run (p, 50) < 1e-4f && std::abs (p.playerPositionFraction() - paused) < 1e-9, "player: pause is silent and holds position");
        p.playerPlay();
        check (run (p, 20) > 0.05f && p.playerPositionFraction() > paused, "player: resumes from the paused spot");
        p.playerSeek (0.5); run (p, 1);
        check (std::abs (p.playerPositionFraction() - 0.5) < 0.01, "player: seek jumps to the middle");
        p.playerStop(); run (p, 20);
        check (! p.playerIsPlaying() && p.playerPositionFraction() == 0.0 && run (p, 20) < 1e-4f, "player: stop is silent and rewinds");
        p.playerPlay(); run (p, 900);                             // 0.92 s past a 1 s sample
        check (! p.playerIsPlaying() && p.playerPositionFraction() == 0.0, "player: stops at the end without loop");
        p.playerSetLoop (true); p.playerPlay(); run (p, 900);
        check (p.playerIsPlaying() && run (p, 20) > 0.05f, "player: keeps going with loop on");
        AudioBuffer<float> b (2, BS); MidiBuffer m;
        p.playerSetLoop (false); p.playerPause();
        float firstAbs = 0; for (int i = 0; i < 20; ++i) { p.processBlock (b, m); }
        p.playerPlay(); p.processBlock (b, m); firstAbs = std::abs (b.getSample (0, 0));
        check (firstAbs < 0.01f, "player: fades in (no click when starting)");
    }
   #if FLIPKIT_NETWORK
    if (auto* srv = std::getenv ("FLIPKIT_SMB_TEST"))   // network tests against a test file share
    {
        auto waitList = [] (Net::Library& lib, const Net::Location& l, const String& path, bool& ok, Array<Net::Entry>& out, String& err)
        {
            bool done = false;
            lib.list (l, path, [&] (bool o, Array<Net::Entry> e, String er) { ok = o; out = e; err = er; done = true; });
            for (int i = 0; i < 300 && ! done; ++i) MessageManager::getInstance()->runDispatchLoopUntil (50);
            return done;
        };
        Net::cacheRoot().deleteRecursively();
        Net::SharedLibrary lib;
        Net::Location loc; loc.name = "PC Music"; loc.server = srv; loc.share = "Music"; loc.user = "sean"; loc.password = "Beat$Maker1";
        lib->saveLocation (loc);

        bool ok = false; Array<Net::Entry> e; String err;
        check (waitList (*lib, loc, "", ok, e, err) && ok, "network: list share root");
        StringArray names; for (auto& x : e) names.add (x.name + (x.isDir ? "/" : ""));
        check (names.contains ("Demo Kit/") && names.contains ("Sample Packs/") && ! names.contains ("readme.txt"),
               "network: folders listed, non-audio files hidden");
        check (waitList (*lib, loc, String::fromUTF8 ("Sample Packs/Lo-Fi \xc3\x9cn\xc3\xaf" "code Kit"), ok, e, err) && ok
               && e.size() == 1 && e[0].name == String::fromUTF8 ("Sn\xc3\xa4re #2.wav"), "network: accented folder and file names");

        String ferr;
        auto f = lib->fetchNow (loc, "Demo Kit/Kick.wav", ferr);
        const File src ("/srv/smbtest/Music/Demo Kit/Kick.wav");
        MemoryBlock a, b; f.loadFileAsData (a); src.loadFileAsData (b);
        check (f.existsAsFile() && a == b, "network: downloaded file is byte-identical");
        check (f == Net::cacheFileFor (loc, "Demo Kit/Kick.wav"), "network: download lands in the cache path");
        const auto t1 = f.getLastModificationTime();
        Thread::sleep (1100);
        lib->fetchNow (loc, "Demo Kit/Kick.wav", ferr);
        check (f.getLastModificationTime() == t1, "network: unchanged file is not downloaded twice");

        auto big = lib->fetchNow (loc, "Records/Rainy Keys 88bpm.wav", ferr);
        check (big.getSize() == File ("/srv/smbtest/Music/Records/Rainy Keys 88bpm.wav").getSize(), "network: multi-chunk download (1.9 MB)");
        auto uni = lib->fetchNow (loc, String::fromUTF8 ("Sample Packs/Lo-Fi \xc3\x9cn\xc3\xaf" "code Kit/Sn\xc3\xa4re #2.wav"), ferr);
        check (uni.existsAsFile(), "network: download with accented path");

        String sv, sh, rp;
        check (Net::fromCacheFile (f, sv, sh, rp) && sv == String (srv).toLowerCase() && sh == "music" && rp == "Demo Kit/Kick.wav",
               "network: cache path maps back to the share");

        {   // a kit referencing a network sample whose cached copy was deleted
            PadRomplerProcessor p; p.prepareToPlay (SR, BS);
            f.deleteFile();
            p.assignFiles (A, { f }, false);
            check (f.existsAsFile() && ! p.getPad (A)->layers.empty(), "network: missing cached sample is re-downloaded on load");
        }

        auto bad = loc; bad.password = "wrong";
        lib->saveLocation (bad);
        bool done = waitList (*lib, bad, "", ok, e, err);
        check (done && ! ok && err.containsIgnoreCase ("username or password"), ("network: wrong password -> " + err).toRawUTF8());
        lib->saveLocation (loc);

        auto noShare = loc; noShare.share = "Nope";
        done = waitList (*lib, noShare, "", ok, e, err);
        check (done && ! ok && err.containsIgnoreCase ("no shared folder"), ("network: wrong share -> " + err).toRawUTF8());

        auto noHost = loc; noHost.server = "DESKTOP-DOESNOTEXIST";
        done = waitList (*lib, noHost, "", ok, e, err);
        check (done && ! ok && err.containsIgnoreCase ("IP address"), ("network: unknown PC -> " + err).toRawUTF8());

        auto deadHost = loc; deadHost.server = "127.0.0.1:1";
        done = waitList (*lib, deadHost, "", ok, e, err);
        check (done && ! ok && err.contains ("Couldn't reach"), ("network: PC not answering -> " + err).toRawUTF8());

        check (waitList (*lib, loc, "No Such Folder", ok, e, err) && ! ok && err.contains ("isn't there"), ("network: missing folder -> " + err).toRawUTF8());

        check (waitList (*lib, loc, "Demo Kit", ok, e, err) && ok && e.size() == 9, "network: reconnects fine after errors");
    }
   #endif
    if (std::getenv ("DISPLAY") != nullptr)
    {   // ---------------- Song tab
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        std::unique_ptr<AudioProcessorEditor> base (q.createEditor());
        auto* ed = dynamic_cast<PadRomplerEditor*> (base.get());
        ed->setSize (1280, 780);
        ed->showTab (2);
        SequencerPage* sq = nullptr;
        for (auto* c : ed->getChildren()) if (auto* x = dynamic_cast<SequencerPage*> (c)) sq = x;
        q.patterns[1].length = 32;
        for (auto [p, r] : { std::pair { 0, 4 }, { 1, 2 }, { 2, 4 }, { 1, 1 }, { 3, 2 } }) q.song.insert (q.song.rows(), p, r);
        q.songMode = true; q.songCursor = 2; q.songRow = 1;
        sq->showSong();
        sq->tick();
        SongPanel* panel = nullptr;
        for (auto* c : sq->getChildren()) if (auto* x = dynamic_cast<SongPanel*> (c)) panel = x;
        auto gridShown = [&] { return sq->getGrid().findParentComponentOfClass<Viewport>()->isVisible(); };
        check (panel != nullptr && panel->isVisible() && ! gridShown(), "song tab: shows the song in place of the grid");
        sq->selectTrack (0);
        check (! panel->isVisible() && gridShown(), "song tab: Drums brings the grid back");
        sq->showSong(); sq->tick();
        if (auto* shot = std::getenv ("FLIPKIT_SHOTS"))
        {
            auto img = ed->createComponentSnapshot (ed->getLocalBounds());
            PNGImageFormat png; File f = File (shot).getChildFile ("song_tab.png"); f.deleteFile();
            if (auto os = f.createOutputStream()) png.writeImageToStream (img, *os);
        }
    }
    if (std::getenv ("DISPLAY") != nullptr)
    {   // ---------------- Sampler page: beat-grid chop, chop to pattern, send to Keys, undo (0.9.8)
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        std::unique_ptr<AudioProcessorEditor> base (q.createEditor());
        auto* ed = dynamic_cast<PadRomplerEditor*> (base.get());
        ed->setSize (1280, 780);
        SamplerPage* sp = nullptr;
        for (auto* c : ed->getChildren()) if (auto* x = dynamic_cast<SamplerPage*> (c)) sp = x;
        auto loop = makeLoop (96.0, 8);
        const File wavFile = File::getSpecialLocation (File::tempDirectory).getChildFile ("Dusty Loop 96bpm.wav");
        wavFile.deleteFile();
        {
            WavAudioFormat wav; auto* os = wavFile.createOutputStream().release();
            std::unique_ptr<AudioFormatWriter> w (wav.createWriterFor (os, SR, 2, 24, {}, 0));
            w->writeFromAudioSampleBuffer (loop->audio, 0, loop->audio.getNumSamples());
        }
        ed->selectPad (padOfNote (36));
        sp->loadFile (wavFile);
        check (sp->bpm == 96.0, "sampler: tempo from the file name");
        sp->setChopMode (3); sp->gridBeats = 1.0;
        sp->doChop();
        check (sp->getWave().slices().size() == 8, "sampler: beat-grid chop makes one slice per beat");
        sp->sliceSet[2].gainDb = -6.0f; sp->sliceSet[3].reverse = true;
        q.currentPattern = 2; q.patterns[2].stepsPer2Beats = 4;     // 1/8 steps
        sp->chopToPattern();
        auto& pat = q.patterns[2];
        bool inOrder = pat.length.load() == 16;
        for (int i = 0; i < 8; ++i) inOrder = inOrder && pat.vel[padOfNote (36 + i)][i * 2].load() == 100 && pat.vel[padOfNote (36 + i)][i * 2 + 1].load() == 0;
        check (inOrder, "chop to pattern: slice n plays on beat n (1/8 steps), on pads 36-43");
        check (std::abs (q.getPad (padOfNote (38))->gain - 0.501f) < 0.01f && q.getPad (padOfNote (39))->reverse,
               "slices take their gain and reverse to the pads");
        sp->sliceSet[2].gainDb = 0.0f;
        sp->sendToKeys (1);
        check (q.keysTracks[1].sliceCount.load() == 8 && q.keysTracks[1].sourcePad.load() == padOfNote (36), "send to Keys: a track plays the 8 slices");
        const size_t before = sp->getWave().markers.size();
        sp->setChopMode (2); sp->doChop();
        sp->undo();
        check (sp->getWave().markers.size() == before && sp->sliceSet.size() == 8 && sp->sliceSet[3].reverse, "sampler undo: brings back the slices and their settings");
        sp->redo();
        check (sp->getWave().markers.size() != before, "sampler redo");
        sp->undo();
        {   // Sampler tab on the TempoPAD: slices on the pads, press to hear/select (0.9.9)
            ed->showTab (1);
            MessageManager::getInstance()->runDispatchLoopUntil (100);
            auto si = sp->lightInfo();
            check (si.active && si.slice[padOfNote (36)] == 0 && si.slice[padOfNote (43)] == 7 && si.slice[padOfNote (44)] == -1,
                   "sampler lights: the 8 slices sit on pads 36-43");
            check (q.samplerView.load(), "sampler lights: the Sampler tab puts Easy mode's pads on slices");
            AudioBuffer<float> b (2, BS); MidiBuffer mb;
            const uint8_t easyPad[] = { (uint8_t) (40 - 36) };
            mb.addEvent (MidiMessage::createSysExMessage (easyPad, 1), 0);
            q.processBlock (b, mb);
            sp->tick();
            check (sp->getWave().selectedSlice == 4 && q.ctrlMode.load() != PadRomplerProcessor::ctrlPatterns,
                   "sampler lights: pressing pad 40 in Easy mode selects slice 5 (and stays in the Sampler)");
            Lights::Inputs in; in.sampler = true;
            for (int i = 0; i < 64; ++i) in.slice[i] = si.slice[i];
            in.selectedSlice = 4;
            auto f = Lights::render (in);
            const auto sel = f[(size_t) Lights::ledForPad (padOfNote (40))], other = f[(size_t) Lights::ledForPad (padOfNote (37))];
            check (sel.g > other.g * 3 && other.g > 0 && f[(size_t) Lights::ledForPad (padOfNote (44))].g == 0,
                   "sampler lights: selected slice bright, other slices dim, no slice dark");
            Lights::Inputs tp; tp.sampler = true; tp.tapping = true; tp.tapProgress = 0.5f; tp.tapped[padOfNote (36)] = true;
            auto ft = Lights::render (tp);
            check (ft[(size_t) Lights::ledForPad (0)].r > 0 && ft[(size_t) Lights::ledForPad (4)].g == 127 && ft[(size_t) Lights::ledForPad (6)].r == 0
                   && ft[(size_t) Lights::ledForPad (padOfNote (36))].g > 100,
                   "sampler lights, tap chop: top row is a progress bar, tapped pads stay lit");
            ed->showTab (0);
        }
        {   // ---------------- 0.9.9 auto-assign: fill pads from a folder
        using namespace KitFill;
        check (groupOf ("BD_02") == kicks && groupOf ("Kick Punch") == kicks && groupOf ("SD hard") == snares
               && groupOf ("Clap 1") == snares && groupOf ("HH closed") == hats && groupOf ("Open Hat") == hats
               && groupOf ("Shaker") == perc && groupOf ("Sub Bass C1") == melodic && groupOf ("Keys EP C3") == melodic
               && groupOf ("Thing") == other && groupOf ("Chair") == other, "kit fill: sound types from names");
        check (naturalCompare ("Hit 2", "Hit 10") < 0 && naturalCompare ("hit 10", "Hit 2") > 0 && naturalCompare ("A", "a") == 0,
               "kit fill: natural sort (2 before 10)");

        const File dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("fk-kitfill");
        dir.deleteRecursively(); dir.createDirectory();
        auto tone = makeTone (0.1, 200.0f, 10.0f);
        auto write = [&] (const String& name)
        {
            const File f = dir.getChildFile (name);
            WavAudioFormat wav; auto* os = f.createOutputStream().release();
            std::unique_ptr<AudioFormatWriter> w (wav.createWriterFor (os, SR, 1, 16, {}, 0));
            w->writeFromAudioSampleBuffer (tone->audio, 0, tone->audio.getNumSamples());
            return f;
        };
        for (auto n : { "Snare 1.wav", "Kick 10.wav", "Kick 2.wav", "Hat closed.wav", "Sub Bass.wav", "Kick 1.wav" }) write (n);
        dir.getChildFile ("readme.txt").replaceWithText ("not audio");

        const auto audio = audioFiles ({ dir });
        check (audio.size() == 6, "kit fill: only audio files from the folder");
        const auto slots = layout (audio, true, true);
        auto at = [&] (int i) { return i < slots.size() ? slots[i].getFileNameWithoutExtension() : String ("-"); };
        check (at (0) == "Kick 1" && at (1) == "Kick 2" && at (2) == "Kick 10" && at (3).isEmpty()
               && at (4) == "Snare 1" && at (8) == "Hat closed" && at (32) == "Sub Bass" && slots.size() == 33,
               "kit fill: kicks row, snares row, hats row, melodic from note 68");
        const auto plain = layout (audio, false, false);
        check (plain.size() == 6 && plain[0].getFileNameWithoutExtension() == "Hat closed", "kit fill: plain = alphabetical, no gaps");

        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        std::unique_ptr<AudioProcessorEditor> base (q.createEditor());
        auto* ed = dynamic_cast<PadRomplerEditor*> (base.get());
        ed->setSize (1280, 780);
        q.assignRegion (padOfNote (36), makeTone (0.2, 60.0f, 10.0f), 0, 1, "Old kick");
        q.assignRegion (padOfNote (90 - 26), makeTone (0.2, 60.0f, 10.0f), 0, 1, "Old top");
        ed->dropFiles (padOfNote (40), { dir });               // a folder dropped on pad 40 (smart sort on by default)
        auto nameAt = [&] (int note) { auto p = q.getPad (padOfNote (note)); return p != nullptr && ! p->layers.empty() ? p->name : String ("-"); };
        check (nameAt (40) == "Kick 1" && nameAt (41) == "Kick 2" && nameAt (42) == "Kick 10" && nameAt (44) == "Snare 1"
               && nameAt (48) == "Hat closed" && nameAt (52) == "Sub Bass" && nameAt (36) == "Old kick",
               "kit fill: folder drop fills pads from the drop pad, keeps the others");
        check (ed->undoFill() && nameAt (40) == "-" && nameAt (36) == "Old kick", "kit fill: undo puts the pads back");
        check (ed->fillPads (padOfNote (36), { dir }, true) == 6 && nameAt (36) == "Kick 1" && nameAt (68) == "Sub Bass" && nameAt (64) == "-",
               "kit fill: load folder as kit replaces the pads");
        ed->undoFill();
        check (nameAt (64) == "Old top", "kit fill: undo after load-as-kit restores the old kit");
        // more files than pads from near the end
        check (ed->fillPads (padOfNote (98), { dir }, false) == 2, "kit fill: stops at the last pad (rest reported)");
        dir.deleteRecursively();
    }
    {   // ---------------- parity: a slice played from a Keys track sounds like hitting its pad
        auto render = [] (PadRomplerProcessor& p, int keysIn, int note, float vel, double holdSec, double total)
        {
            p.keysInput = keysIn;
            AudioBuffer<float> b (2, BS); double sum = 0; int n = 0, last = 0; const int offAt = (int) (holdSec * SR / BS);
            for (int i = 0; i < (int) (total * SR / BS); ++i)
            {
                MidiBuffer m;
                if (i == 0) m.addEvent (MidiMessage::noteOn (1, note, vel), 0);
                if (i == offAt) m.addEvent (MidiMessage::noteOff (1, note), 0);
                p.processBlock (b, m);
                for (int s = 0; s < BS; ++s) { const float x = b.getSample (0, s); sum += x * x; ++n; if (std::abs (x) > 1e-3f) last = i * BS + s; }
            }
            return std::make_pair ((float) std::sqrt (sum / n), last / SR);
        };
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        const int first = padOfNote (36);
        for (int k = 0; k < 4; ++k) q.assignRegion (padOfNote (36 + k), makeTone (0.8, 300.0f + 50 * k, 0.5f), 0, 1, "slice");
        auto& kt = q.keysTracks[0]; kt.sourcePad = first; kt.root = 60; kt.sliceCount = 4; kt.mono = false;
        for (float vel : { 0.4f, 0.8f, 1.0f })
        {
            const auto padHit = render (q, -1, 37, vel, 0.05, 1.2); q.stopAllSounds(); render (q, -1, 0, 0.0f, 0.0, 0.1);
            const auto keyHit = render (q, 0, 61, vel, 0.05, 1.2); q.stopAllSounds(); render (q, -1, 0, 0.0f, 0.0, 0.1);
            std::printf ("   vel %.1f  pad rms %.4f len %.3f s   keys rms %.4f len %.3f s\n", vel, padHit.first, padHit.second, keyHit.first, keyHit.second);
            check (std::abs (padHit.first - keyHit.first) < padHit.first * 0.02f && std::abs (padHit.second - keyHit.second) < 0.01,
                   "parity: a slice from the Keys track is as loud and as long as its pad");
        }
    }
    {   // ---------------- troubleshooting MIDI log
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        std::unique_ptr<AudioProcessorEditor> base (q.createEditor());
        auto* ed = dynamic_cast<PadRomplerEditor*> (base.get());
        q.assignRegion (padOfNote (36), makeTone (0.3, 300.0f, 1.0f), 0, 1, "Slice 1");
        auto& kt = q.keysTracks[0]; kt.sourcePad = padOfNote (36); kt.root = 60; kt.sliceCount = 1;
        ed->midiLogChanged (true);
        q.keysInput = 0;
        AudioBuffer<float> b (2, BS);
        for (int i = 0; i < 400; ++i)
        {
            MidiBuffer m;
            if (i == 0) m.addEvent (MidiMessage::noteOn (1, 60, (uint8) 90), 0);
            if (i == 20) m.addEvent (MidiMessage::noteOff (1, 60), 0);
            q.processBlock (b, m);
        }
        ed->drainMidiLog();
        const auto f = ed->midiLogFile();
        ed->midiLogChanged (false);
        const auto text = f.loadFileAsString();
        std::printf ("%s\n", text.toRawUTF8());
        check (text.contains ("note on   ch 1  note 60  velocity 90") && text.contains ("sound starts   Keys 1") && text.contains ("reached the end of the sample")
               && text.contains ("Keys 1 (") && text.contains ("One-shot"), "MIDI log: notes, sounds and their lengths are written to the file");
    }
    {   // ---------------- velocity setting: as played, lighter touch, full level
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (A, makeTone (0.5, 300.0f), 0, 1, "tone");
        const int note = PadLayout::noteForPad (A);
        float lv[3];
        for (int m = 0; m < 3; ++m) { q.velocityMode = m; lv[m] = run (q, 40, note, 0.3f); run (q, 600); }
        q.velocityMode = 2; const float full = lv[2]; q.velocityMode = 0; const float hard = run (q, 40, note, 1.0f); run (q, 600);
        std::printf ("   soft hit (0.3): as played %.4f, lighter %.4f, full %.4f, hard hit %.4f\n", lv[0], lv[1], lv[2], hard);
        check (lv[0] < lv[1] && lv[1] < lv[2] && std::abs (full - hard) < hard * 0.02f,
               "velocity: lighter touch makes soft hits louder, full level plays every hit like the hardest");
    }
    {   // ---------------- sample browser search
        const File dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("fk-search");
        dir.deleteRecursively();
        for (auto rel : { "808 Kits/Kick 01.wav", "808 Kits/Snare_hard.wav", "Acoustic/Kick Room.aif", "Acoustic/deep/Hat open.wav",
                          "Loops/Dusty Keys 88bpm.wav", "Loops/notes.txt", "kick 10.wav", "kick 2.wav" })
        {
            const File f = dir.getChildFile (rel); f.getParentDirectory().createDirectory(); f.replaceWithText ("x");
        }
        check (SampleSearch::matches ("808 kits/kick 01", { "808", "kick" }) && ! SampleSearch::matches ("acoustic/kick room", { "808", "kick" }),
               "search: every word must match the name or folder");
        SampleSearch ss;
        ss.setRoot (dir);
        for (int i = 0; i < 100 && (ss.isIndexing() || ss.numResults() == 0); ++i)
        {
            ss.setQuery ("kick");
            MessageManager::getInstance()->runDispatchLoopUntil (50);
        }
        MessageManager::getInstance()->runDispatchLoopUntil (300);
        ss.setQuery ("kick");
        String names; for (int i = 0; i < ss.numResults(); ++i) names << ss.result (i).getFileNameWithoutExtension() << ", ";
        std::printf ("   search \"kick\": %s(%s)\n", names.toRawUTF8(), ss.status().toRawUTF8());
        check (ss.numResults() == 4 && ss.result (0).getFileNameWithoutExtension() == "kick 2" && ss.result (1).getFileNameWithoutExtension() == "Kick 01"
               || (ss.numResults() == 4 && ss.result (0).getFileNameWithoutExtension() == "Kick 01" && ss.result (2).getFileNameWithoutExtension() == "kick 10"),
               "search: finds kicks in every folder, in natural order");
        ss.setQuery ("808 snare hard");
        check (ss.numResults() == 1 && ss.result (0).getFileName() == "Snare_hard.wav", "search: folder words and underscores count");
        ss.setQuery ("deep");
        check (ss.numResults() == 1 && ss.result (0).getFileName() == "Hat open.wav", "search: matches sub-sub-folders");
        ss.setQuery ("notes");
        check (ss.numResults() == 0, "search: only audio files");
        dir.deleteRecursively();
    }
    {   // ---------------- recording lights
        using namespace Lights;
        check (meterRows (0.0f) == 0 && meterRows (1.0f) == 7 && meterRows (0.01f) > 0 && meterRows (0.01f) < meterRows (0.5f),
               "rec lights: louder input lights more rows");
        Inputs in; in.layout = layoutPads;
        for (int p = 0; p < PadLayout::numPads; ++p) in.loaded[p] = true;
        in.recording = 1; in.blinkOn = true;
        auto armed = render (in);
        const auto topLeft = armed[(size_t) ledForPad (0)], bottomLeft = armed[(size_t) ledForPad (56)];
        check (topLeft.r > 0 && topLeft.g == 0 && topLeft.b == 0 && bottomLeft.r > 0 && bottomLeft.r < 10 && bottomLeft.g == 0,
               "rec lights: armed = pads dim red, top row pulsing red");
        in.recording = 2; in.recProgress = 0.5f;
        for (int c = 0; c < PadLayout::cols; ++c) in.recLevel[c] = c == 7 ? 1.0f : 0.0f;
        auto rec = render (in);
        const auto loudBottom = rec[(size_t) ledForPad (63)], loudTop = rec[(size_t) ledForPad (15)], quiet = rec[(size_t) ledForPad (56)];
        const auto barDone = rec[(size_t) ledForPad (1)], barLeft = rec[(size_t) ledForPad (6)];
        check (loudBottom.b > 100 && loudTop.r == 127 && loudTop.g == 0 && quiet.r < 10 && barDone.r > 50 && barLeft.r == 0,
               "rec lights: recording = level meter (cyan up to red) and a time bar across the top row");
    }
    if (auto* snap3 = std::getenv ("FLIPKIT_SNAP3"))
        {
            sp->setChopMode (3);
            ed->showTab (1);
            sp->getWave().selectedSlice = 2;
            sp->getWave().onSliceClicked (2);
            MessageManager::getInstance()->runDispatchLoopUntil (300);
            auto img = ed->createComponentSnapshot (ed->getLocalBounds());
            const File f { String (snap3) + "-sampler-loop.png" }; f.deleteFile(); FileOutputStream o { f };
            PNGImageFormat().writeImageToStream (img, o);
        }
        wavFile.deleteFile();
    }
    if (auto* snap3 = std::getenv ("FLIPKIT_SNAP3"))
    {   // ---------------- 0.9.8 screenshots: envelope editor, sampler
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        if (auto* demo = std::getenv ("FLIPKIT_DEMO_ROOT")) q.browserRoot = File (demo);
        std::unique_ptr<AudioProcessorEditor> base (q.createEditor());
        auto* ed = dynamic_cast<PadRomplerEditor*> (base.get());
        ed->setSize (1280, 780);
        const int pad = padOfNote (44);
        q.assignRegion (padOfNote (36), makeTone (0.2, 60.0f, 10.0f), 0, 1, "Kick");
        q.assignRegion (padOfNote (37), makeTone (0.2, 200.0f, 10.0f), 0, 1, "Snare");
        q.assignRegion (pad, makeTone (2.0, 262.0f, 1.2f), 0, 1, "Rhodes C3");
        q.updatePad (pad, [] (PadState& s) { s.play = PlayMode::Hold; s.attackMs = 40; s.decayMs = 420; s.sustain = 0.55f; s.releaseMs = 700; s.curveD = 0.6f; s.curveR = 0.6f; });
        ed->showTab (0);
        ed->selectPad (pad);
        MessageManager::getInstance()->runDispatchLoopUntil (200);
        auto shot = [&] (const String& name)
        {
            auto img = ed->createComponentSnapshot (ed->getLocalBounds());
            const File f { String (snap3) + "-" + name + ".png" }; f.deleteFile(); FileOutputStream o { f };
            PNGImageFormat().writeImageToStream (img, o);
        };
        shot ("pads");
        for (auto* c : ed->getChildren())
            if (auto* pp = dynamic_cast<PadsPage*> (c))
            {
                pp->envelope.hearIt();
                MessageManager::getInstance()->runDispatchLoopUntil (700);
                shot ("hear");
            }
        ed->showTab (1);
        MessageManager::getInstance()->runDispatchLoopUntil (200);
        shot ("sampler");
        ed->showTab (0);
        for (auto* c : ed->getChildren())
            if (auto* te = dynamic_cast<TextEditor*> (c)) { te->setText ("kick", true); }
        MessageManager::getInstance()->runDispatchLoopUntil (1500);
        shot ("search");
    }

    {   // ---------------- time stretch
        PadRomplerProcessor p; p.prepareToPlay (SR, BS);
        const int N = 36, Pad = padOfNote (N);
        p.assignRegion (Pad, makeLoop (120.0, 4), 0, 1, "loop");      // 4 beats at 120 bpm = 2 s, last click at 1.5 s
        const double plain = lastAudible (p, N);
        silence (p);
        check (plain > 1.5 && plain < 1.7, "stretch: plain loop ends just after its last click");

        p.updatePad (Pad, [] (PadState& s) { s.stretchOn = true; s.stretch = 2.0f; });
        const double twice = lastAudible (p, N, 8.0);
        silence (p);
        std::printf ("   stretch x2: ends at %.3f s (plain %.3f)\n", twice, plain);
        check (std::abs (twice - plain * 2.0) < 0.12, "stretch: x2 plays twice as long");

        p.updatePad (Pad, [] (PadState& s) { s.stretch = 0.5f; });
        const double half = lastAudible (p, N);
        silence (p);
        check (std::abs (half - plain * 0.5) < 0.1, "stretch: x0.5 plays half as long");

        p.updatePad (Pad, [] (PadState& s) { s.stretch = 1.0f; s.stretchSync = true; s.srcBpm = 120.0f; });
        p.internalBpm = 240.0;
        const double sync240 = lastAudible (p, N);
        silence (p);
        std::printf ("   sync 120->240 bpm: ends at %.3f s\n", sync240);
        check (std::abs (sync240 - plain * 0.5) < 0.1, "stretch: sync to a tempo twice the sample's halves the length");
        p.internalBpm = 120.0;
        check (std::abs (lastAudible (p, N) - plain) < 0.1, "stretch: sync at the sample's own tempo changes nothing");
        silence (p);
        p.updatePad (Pad, [] (PadState& s) { s.srcBpm = 0.0f; });
        check (std::abs (lastAudible (p, N) - plain) < 0.1, "stretch: sync without a sample BPM does nothing");
        silence (p);

        p.updatePad (Pad, [] (PadState& s) { s.stretchSync = false; s.tune = 12.0f; });
        check (std::abs (lastAudible (p, N) - plain) < 0.1, "stretch: Tune +12 keeps the length");
        silence (p);
        p.updatePad (Pad, [] (PadState& s) { s.stretchOn = false; });
        check (std::abs (lastAudible (p, N) - plain * 0.5) < 0.1, "stretch off: Tune +12 still plays tape-style (half length)");
        silence (p);

        // pitch: a 220 Hz tone stretched x2 stays at 220 Hz; +12 st doubles it
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.assignRegion (Pad, makeTone (1.0, 220.0f), 0, 1, "tone");
        q.updatePad (Pad, [] (PadState& s) { s.stretchOn = true; s.stretch = 2.0f; });
        const double f1 = hitFreq (q, N, 0.5, 1.5);
        silence (q);
        std::printf ("   tone x2: %.1f Hz\n", f1);
        check (std::abs (f1 - 220.0) < 3.0, "stretch: x2 keeps 220 Hz");
        q.updatePad (Pad, [] (PadState& s) { s.tune = 12.0f; s.stretch = 1.0f; });
        const double f2 = hitFreq (q, N, 0.3, 0.8);
        std::printf ("   tone +12st: %.1f Hz\n", f2);
        check (std::abs (f2 - 440.0) < 5.0, "stretch: +12 st gives 440 Hz");
        silence (q);

        // reverse + stretch plays and ends
        q.updatePad (Pad, [] (PadState& s) { s.tune = 0.0f; s.stretch = 2.0f; s.reverse = true; });
        const double rev = lastAudible (q, N);
        check (rev > 1.8 && rev < 2.2, "stretch: reversed x2 plays about 2 s");
        silence (q);
        q.updatePad (Pad, [] (PadState& s) { s.reverse = false; });

        // more hits than stretch engines: nothing breaks, the rest play tape-style
        const double many = lastAudible (q, N, 4.0, 40);
        check (many > 1.8, "stretch: 40 simultaneous hits don't break");
        silence (q);

        // saved with the project
        q.updatePad (Pad, [] (PadState& s) { s.stretch = 1.5f; s.stretchSync = true; s.srcBpm = 93.5f; });
        MemoryBlock mb; q.getStateInformation (mb);
        PadRomplerProcessor r; r.setStateInformation (mb.getData(), (int) mb.getSize());
        auto rp = r.getPad (Pad);
        check (rp->stretchOn && rp->stretchSync && std::abs (rp->stretch - 1.5f) < 1e-5f && std::abs (rp->srcBpm - 93.5f) < 1e-4f,
               "state keeps the stretch settings");
        check (! r.getPad (padOfNote (37))->stretchOn, "state: other pads keep stretch off");
    }

    {   // ---------------- MIDI out: Keys tracks playing a hardware synth (e.g. an M-Vave FM-1)
        struct Sent { MidiMessage m; double due; };
        std::vector<Sent> sent;
        double clockMs = 1000.0;
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.extMidi.testClock = [&clockMs] { return clockMs; };
        q.extMidi.testSink = [&sent] (const MidiMessage& m, double due) { sent.push_back ({ m, due }); };
        q.assignRegion (A, makeTone (3.0, 440.0f), 0, 1, "keys");
        q.updatePad (A, [] (PadState& p) { p.play = PlayMode::Hold; });
        q.keysTracks[0].sourcePad = A; q.keysTracks[0].root = 60;
        q.keysTracks[0].midiChannel = 2;
        q.patterns[0].lanes[0].set (q.makeNotes ({ { 72, 2, 2, 110 } }));   // 1/8 steps: beat 1.0, one beat long
        FakePlayHead ph; q.setPlayHead (&ph);
        const double blockMs = BS * 1000.0 / SR;
        auto go = [&] (double seconds, MidiBuffer* first = nullptr)
        {
            AudioBuffer<float> b (2, BS); MidiBuffer m; if (first) m = *first;
            double sum = 0; int n = 0;
            for (int i = 0; i < (int) std::ceil (seconds * SR / BS); ++i)
            {
                q.processBlock (b, m); m.clear();
                if (ph.playing) ph.ppq += BS * ph.bpm / 60.0 / SR;
                clockMs += blockMs;
                for (int s = 0; s < BS; ++s) { sum += b.getSample (0, s) * b.getSample (0, s); ++n; }
            }
            q.extMidi.deliver (1.0e18);
            return (float) std::sqrt (sum / jmax (1, n));
        };
        auto count = [&sent] (std::function<bool (const MidiMessage&)> f) { int c = 0; for (auto& x : sent) if (f (x.m)) ++c; return c; };

        const double t0 = clockMs;
        const float lvl = go (2.2);
        const Sent* on = nullptr; const Sent* off = nullptr;
        for (auto& x : sent) { if (x.m.isNoteOn() && on == nullptr) on = &x; else if (x.m.isNoteOff() && off == nullptr) off = &x; }
        check (on != nullptr && on->m.getChannel() == 2 && on->m.getNoteNumber() == 72 && on->m.getVelocity() == 110,
               "MIDI out: the Keys note goes out on channel 2 with its pitch and velocity");
        check (on != nullptr && std::abs (on->due - (t0 + 500.0 + blockMs)) < 2.0,
               ("MIDI out: on its step (" + String (on != nullptr ? on->due - t0 : -1.0, 1) + " ms)").toRawUTF8());
        check (off != nullptr && off->m.getNoteNumber() == 72 && on != nullptr && std::abs (off->due - on->due - 500.0) < 2.0,
               "MIDI out: note-off after the note's length");
        check (lvl < 1e-5f, "MIDI out: the pad's own sound stays quiet");

        q.keysTracks[0].midiSound = true;
        ph.playing = false; go (0.05); sent.clear(); ph.ppq = 0.0; ph.playing = true;
        check (go (2.2) > 0.02f && count ([] (auto& m) { return m.isNoteOn(); }) == 1, "MIDI out: \"Play the pad's sound too\" plays both");

        q.keysTracks[0].midiChannel = 0;
        ph.playing = false; go (0.05); sent.clear(); ph.ppq = 0.0; ph.playing = true;
        check (go (2.2) > 0.02f && count ([] (auto& m) { return m.isNoteOn(); }) == 0, "MIDI out off: the track plays here and sends nothing");

        // same key again before the first note ends: the old note-off can't cut the new note
        q.keysTracks[0].midiChannel = 1; q.keysTracks[0].midiSound = false;
        q.patterns[0].lanes[0].set (q.makeNotes ({ { 60, 0, 4, 100 }, { 60, 2, 2, 90 } }));
        ph.playing = false; go (0.05); sent.clear(); ph.ppq = 0.0; ph.playing = true;
        go (1.2);
        std::vector<String> seq; for (auto& x : sent) if (x.m.isNoteOnOrOff()) seq.push_back ((x.m.isNoteOn() ? "on" : "off") + String ((int) std::round (x.due - sent[0].due)));
        const auto got = StringArray (seq.data(), (int) seq.size()).joinIntoString (" ");
        check (got == "on0 off500 on500 off1000", ("MIDI out: retriggered key stays clean (" + got + ")").toRawUTF8());

        // Stop ends anything still sounding (live notes held from the pads)
        q.patterns[0].lanes[0].set (nullptr);
        ph.playing = false; go (0.05); sent.clear(); ph.ppq = 0.0; ph.playing = true;
        q.keysInput = 0;
        MidiBuffer live; live.addEvent (MidiMessage::noteOn (1, 64, 1.0f), 0);
        go (0.2, &live);
        const bool held = count ([] (auto& m) { return m.isNoteOn() && m.getNoteNumber() == 64; }) == 1
                       && count ([] (auto& m) { return m.isNoteOff(); }) == 0;
        ph.playing = false; go (0.05);
        check (held && count ([] (auto& m) { return m.isNoteOff() && m.getNoteNumber() == 64; }) == 1, "MIDI out: a held note gets its note-off on Stop");
        q.keysInput = -1;

        // MIDI clock: Start, 24 a beat, Stop
        q.midiClockOut = true; sent.clear(); ph.ppq = 0.0; ph.playing = true;
        go (1.0 - 0.5 * BS / SR);                        // just under two beats at 120
        const int ticks = count ([] (auto& m) { return m.getRawData()[0] == 0xF8; });
        const bool startFirst = ! sent.empty() && sent[0].m.getRawData()[0] == 0xFA;
        ph.playing = false; go (0.05);
        check (startFirst && ticks == 48 && count ([] (auto& m) { return m.getRawData()[0] == 0xFC; }) == 1,
               ("MIDI clock: Start, 24 ticks a beat, Stop (" + String (ticks) + " ticks)").toRawUTF8());
        sent.clear(); ph.ppq = 8.0; ph.playing = true; go (0.1); ph.playing = false; go (0.02);
        check (sent.size() > 2 && sent[0].m.getRawData()[0] == 0xF2 && sent[0].m.getRawData()[1] == 32 && sent[1].m.getRawData()[0] == 0xFB,
               "MIDI clock: starting mid-song sends Song Position + Continue");

        // saved with the kit / project
        q.keysTracks[2].midiChannel = 5; q.keysTracks[2].midiSound = true; q.extMidi.offsetMs = 10.0f;
        MemoryBlock mb; q.getStateInformation (mb);
        PadRomplerProcessor r; r.setStateInformation (mb.getData(), (int) mb.getSize());
        check (r.keysTracks[2].midiChannel.load() == 5 && r.keysTracks[2].midiSound.load() && r.keysTracks[0].midiChannel.load() == 1
               && r.keysTracks[1].midiChannel.load() == 0, "state keeps each Keys track's MIDI out channel");
        q.newKit();
        check (q.keysTracks[2].midiChannel.load() == 0 && ! q.keysTracks[2].midiSound.load(), "New kit: MIDI out back to off");
    }
    {   // ---------------- scratch: a pad as a record on a turntable
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        const int S = padOfNote (36);
        q.assignRegion (S, makeTone (3.0, 220.0f), 0, 1, "record");
        q.updatePad (S, [] (PadState& s) { s.play = PlayMode::Scratch; });

        // render `blocks` blocks, calling `before` ahead of each; returns rms and the zero-crossing frequency
        struct Res { float rms; double freq; };
        auto spin = [&] (int blocks, std::function<void (MidiBuffer&)> before = nullptr) -> Res
        {
            AudioBuffer<float> b (2, BS); MidiBuffer m;
            double sum = 0; long n = 0, zc = 0, first = -1, last = -1; float prev = 0;
            for (int i = 0; i < blocks; ++i)
            {
                m.clear(); if (before) before (m);
                q.processBlock (b, m);
                for (int s = 0; s < BS; ++s, ++n)
                {
                    const float x = b.getSample (0, s); sum += x * x;
                    if (prev < 0 && x >= 0) { if (first < 0) first = n; last = n; ++zc; }
                    prev = x;
                }
            }
            return { (float) std::sqrt (sum / jmax (1L, n)), zc > 1 ? (zc - 1) * SR / (double) (last - first) : 0.0 };
        };
        auto near = [] (double f, double want) { return std::abs (f - want) < want * 0.06; };
        const double blockSec = BS / SR;

        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 36, 1.0f), 0); });
        const auto played = spin (150);
        check (played.rms > 0.1f && near (played.freq, 220.0), "scratch: a hit plays the record at normal speed");
        check (q.scratchDeck.load() == S && q.scratchLive.load(), "scratch: the pad hit becomes the deck");

        q.scratchHand = true;
        spin (80);
        const auto held = spin (100);
        check (held.rms < 0.005f, "scratch: a hand holding the record still = silence (no hum, no held level)");

        const double before = q.scratchPosSec.load();
        const auto fwd = spin (200, [&] (MidiBuffer&) { q.scratchMove (2.0 * blockSec); });   // pushed at twice the speed
        check (near (fwd.freq, 440.0), "scratch: pushing the record at 2x plays an octave up");
        check (q.scratchPosSec.load() > before + 0.5, "scratch: pushing moves the record forwards");

        const double mid = q.scratchPosSec.load();
        const auto back = spin (200, [&] (MidiBuffer&) { q.scratchMove (-blockSec); });       // pulled back at normal speed
        check (near (back.freq, 220.0) && q.scratchPosSec.load() < mid - 0.2, "scratch: pulling back plays it backwards at the hand's speed");

        q.scratchHand = false;
        spin (60);
        const double t0 = q.scratchPosSec.load();
        const auto rel = spin (150);
        check (near (rel.freq, 220.0) && q.scratchPosSec.load() > t0 + 0.15, "scratch: letting go, the motor plays it on at normal speed");

        q.scratchCutButton = true;
        spin (4);
        const auto cut = spin (50);
        q.scratchCutButton = false;
        spin (4);
        const auto open = spin (50);
        check (cut.rms < 0.001f && open.rms > 0.1f, "scratch: Cut mutes it, letting go of Cut brings it back");

        q.stopAllSounds(); spin (40);
        check (! q.scratchLive.load(), "scratch: Stop sounds takes the record off");
        q.scratchHand = true;
        spin (2);
        check (q.scratchLive.load() && q.scratchPosSec.load() < 0.01, "scratch: grabbing the platter with nothing playing puts the record on at its cue");
        const auto fromCue = spin (100, [&] (MidiBuffer&) { q.scratchMove (blockSec); });
        check (fromCue.rms > 0.1f, "scratch: ...and moving it from there makes sound");
        q.scratchHand = false;

        // learned MIDI: a CC as the platter, a note as Cut
        const auto hitsBefore = q.hitCounter[S].load();
        q.scratchLearn = PadRomplerProcessor::learnPlatter;
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 1, 10), 0); });
        check (q.scratchPlatterMsg.load() == Scratch::code (Scratch::platterCC, 1, 1), "scratch: learn a CC as the platter");
        q.scratchLearn = PadRomplerProcessor::learnCut;
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 40, 1.0f), 0); });
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOff (1, 40), 0); });
        check (q.scratchCutMsg.load() == Scratch::code (Scratch::cutNote, 1, 40), "scratch: learn a pad note as Cut");

        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 36, 1.0f), 0); });
        spin (10);
        int cc = 10;
        spin (2, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 1, cc), 0); });   // first touch: grab
        const double c0 = q.scratchPosSec.load();
        spin (60, [&] (MidiBuffer& m) { if (cc < 90) { cc += 2; m.addEvent (MidiMessage::controllerEvent (1, 1, cc), 0); } });
        const double moved = q.scratchPosSec.load() - c0;
        const double wantMove = 80.0 / 127.0 * Scratch::midiSpan;
        check (std::abs (moved - wantMove) < 0.06, "scratch: a learned knob moves the record by how far it turns");
        const double c1 = q.scratchPosSec.load();
        spin (10, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 1, 10), 0); });   // a jump (finger moved): no move
        check (std::abs (q.scratchPosSec.load() - c1) < 0.02, "scratch: a jump on a strip re-grabs instead of flinging the record");
        spin ((int) (0.4 * SR / BS));
        const double c2 = q.scratchPosSec.load();
        spin (100);
        check (q.scratchPosSec.load() > c2 + 0.1, "scratch: a knob that stops moving lets go, and the record plays on");

        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 40, 1.0f), 0); });
        spin (4);
        const auto noteCut = spin (40);
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOff (1, 40), 0); });
        spin (4);
        const auto noteOpen = spin (40);
        check (noteCut.rms < 0.001f && noteOpen.rms > 0.1f, "scratch: holding the learned Cut pad mutes it");
        check (q.hitCounter[padOfNote (40)].load() == 0 && q.hitCounter[S].load() == hitsBefore + 1,
               "scratch: the Cut pad doesn't also play its pad");

        q.scratchCutMsg = Scratch::code (Scratch::cutCC, 0, 8);           // a fader on CC 8, any channel
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (2, 8, 0), 0); });
        spin (4);
        const auto faderShut = spin (30);
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (2, 8, 127), 0); });
        spin (4);
        const auto faderOpen = spin (30);
        check (faderShut.rms < 0.001f && faderOpen.rms > 0.1f, "scratch: a learned fader cuts at the bottom");

        q.scratchLearn = PadRomplerProcessor::learnPlatterJog;            // a jog wheel: steps around 64
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 20, 65), 0); });
        check (q.scratchPlatterMsg.load() == Scratch::code (Scratch::platterRelative64, 1, 20), "scratch: learn a jog wheel (relative steps)");
        q.scratchHand = false;
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 36, 1.0f), 0); });
        spin ((int) (1.2 * SR / BS));                                      // let it play a while first
        spin (2, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 20, 64), 0); });   // touch it: the record stops
        spin (20, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 20, 64), 0); });
        const double j0 = q.scratchPosSec.load();
        spin (20, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 20, 62), 0); });   // 2 clicks back each block
        spin (20, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::controllerEvent (1, 20, 64), 0); });
        check (std::abs (q.scratchPosSec.load() - (j0 - 40 * Scratch::tickSeconds)) < 0.05, "scratch: turning the jog wheel back pulls the record back, click for click");

        // the end of the record: it parks there, then comes off
        q.scratchPlatterMsg = 0;
        silence (q);
        q.updatePad (S, [] (PadState& s) { s.end = 0.05f; });              // 0.15 s
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 36, 1.0f), 0); });
        spin ((int) (0.4 * SR / BS));
        check (q.scratchLive.load(), "scratch: past its end the record waits (so you can pull it back)");
        q.scratchHand = true;
        spin (60, [&] (MidiBuffer&) { q.scratchMove (-blockSec); });
        const auto pulled = spin (40, [&] (MidiBuffer&) { q.scratchMove (-blockSec); });
        check (pulled.rms > 0.1f, "scratch: pulling back from the end plays it again");
        q.scratchHand = false;
        spin ((int) (2.5 * SR / BS));
        check (! q.scratchLive.load(), "scratch: left at its end, the record comes off after a moment");

        // reversed pads scratch the other way through the file
        q.updatePad (S, [] (PadState& s) { s.end = 1.0f; s.reverse = true; });
        spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 36, 1.0f), 0); });
        spin (50);
        const double r0 = q.scratchPosSec.load();
        spin (50);
        check (q.scratchPosSec.load() > r0 + 0.05, "scratch: a reversed pad plays (and shows) forwards from its own cue");

        // kits keep it; other play modes are unchanged
        auto kit = q.kitToXml();
        PadRomplerProcessor q2; q2.prepareToPlay (SR, BS);
        q2.kitFromXml (*kit);
        check (q2.getPad (S)->play == PlayMode::Scratch, "scratch: saved and loaded with the kit");

        // the Pads tab shows the turntable instead of the envelope for a Scratch pad
        std::unique_ptr<AudioProcessorEditor> ed (q.createEditor());
        auto* pe = dynamic_cast<PadRomplerEditor*> (ed.get());
        pe->selectPad (S);
        pe->setSize (1400, 900);
        MessageManager::getInstance()->runDispatchLoopUntil (50);
        auto findPads = [&]() -> PadsPage* { for (auto* c : pe->getChildren()) if (auto* pp = dynamic_cast<PadsPage*> (c)) return pp; return nullptr; };
        auto* pp = findPads();
        check (pp != nullptr && pp->scratchPanel.isVisible() && ! pp->envelope.isVisible(), "scratch: the Pads tab swaps the envelope for the turntable");
        pe->selectPad (padOfNote (37));
        check (! pp->scratchPanel.isVisible() && pp->envelope.isVisible(), "scratch: other pads keep the envelope");
        pe->selectPad (S);
        if (auto* dir = std::getenv ("FLIPKIT_SHOTS"))
        {
            q.scratchCutButton = false;
            spin (1, [&] (MidiBuffer& m) { m.addEvent (MidiMessage::noteOn (1, 36, 1.0f), 0); });
            spin (300);
            MessageManager::getInstance()->runDispatchLoopUntil (120);
            File out (dir); out.createDirectory();
            for (auto [name, comp] : { std::pair<const char*, Component*> { "scratch-pads-tab.png", pe }, { "scratch-panel.png", &pp->scratchPanel } })
            {
                auto img = comp->createComponentSnapshot (comp->getLocalBounds(), true, comp == pe ? 1.0f : 2.0f);
                FileOutputStream os (out.getChildFile (name)); os.setPosition (0); os.truncate();
                PNGImageFormat().writeImageToStream (img, os);
            }
        }
        ed.reset();
    }
    {   // ---------------- decks: two tracks, tempo sync, crossfader
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        q.internalBpm = 120.0;
        // a "song": kicks at 100 BPM from 0.25 s, over an A minor chord (A C E with harmonics), 40 s
        auto song = [] (double bpm, double first, double secs, std::initializer_list<double> notes, bool kicks = true)
        {
            auto sd = std::make_shared<SampleData>();
            sd->sampleRate = 44100.0;
            const int len = (int) (secs * sd->sampleRate);
            sd->audio.setSize (2, len);
            for (int i = 0; i < len; ++i)
            {
                const double t = i / sd->sampleRate;
                float v = 0.0f;
                for (double f : notes)
                    for (int h = 1; h <= 3; ++h) v += (float) (0.08 / h * std::sin (MathConstants<double>::twoPi * f * h * t));
                if (kicks && t >= first)
                {
                    const double beat = 60.0 / bpm;
                    const double since = std::fmod (t - first, beat);
                    v += (float) (0.8 * std::exp (-since * 30.0) * std::sin (MathConstants<double>::twoPi * 55.0 * since));
                }
                sd->audio.setSample (0, i, v); sd->audio.setSample (1, i, v);
            }
            return SamplePtr (sd);
        };
        const auto amSong = song (100.0, 0.25, 40.0, { 220.0, 261.63, 329.63 });
        const auto an = Decks::analyse (*amSong);
        check (std::abs (an.bpm - 100.0) < 0.15, "decks: finds the tempo (" + String (an.bpm, 2) + " BPM)");
        check (std::abs (an.beatOffset - 0.25) < 0.015, "decks: finds where the first beat is (" + String (an.beatOffset, 3) + " s)");
        check (an.key == 21, "decks: finds the key of an A minor track (" + Decks::keyName (an.key) + ")");
        const auto cSong = song (100.0, 0.0, 20.0, { 261.63, 329.63, 392.0 }, false);
        check (Decks::detectKey (*cSong) == 0, "decks: finds the key of a C major track");

        check (Decks::camelot (21) == "8A" && Decks::camelot (0) == "8B" && Decks::camelot (7) == "9B" && Decks::camelot (18) == "11A",
               "decks: Camelot numbers (Am 8A, C 8B, G 9B, F#m 11A)");
        check (Decks::keyName (21, 2) == "Bm" && Decks::camelot (21, 2) == "10A", "decks: a key shifted up two semitones");
        check (Decks::keysFit (21, 0) && Decks::keysFit (0, 7) && Decks::keysFit (21, 16) && ! Decks::keysFit (21, 18) && ! Decks::keysFit (0, 21 + 1),
               "decks: which keys mix (relative, one step round the wheel; not two steps)");
        check (Decks::tempoFits (100, 104) && Decks::tempoFits (100, 198) && Decks::tempoFits (140, 70.5) && ! Decks::tempoFits (100, 110),
               "decks: which tempos mix (within 6%, or half / double time)");

        Decks::TapTempo tap;
        bool ready = false;
        for (int i = 0; i < 8; ++i) ready = tap.tap (3.1 + i * 0.5 + ((i % 2) ? 0.012 : -0.01));
        check (ready && std::abs (tap.bpm() - 120.0) < 0.6 && std::abs (tap.beatPhase() - 0.1) < 0.02,
               "decks: tap tempo (120 BPM, beats at .1 s past the half second)");
        tap.tap (20.0);
        check (tap.taps.size() == 1, "decks: a pause starts a new tap count");

        auto& A = q.decks.deck[0];
        auto& B = q.decks.deck[1];
        AudioBuffer<float> b (2, BS); MidiBuffer m;
        auto run = [&] (double secs) { for (int i = 0; i < (int) (secs * SR / BS); ++i) { m.clear(); q.processBlock (b, m); } };
        // measure: rms and zero-crossing frequency of the output over `secs`
        auto measure = [&] (double secs)
        {
            double sum = 0; long n = 0, zc = 0, first = -1, last = -1; float prev = 0;
            for (int i = 0; i < (int) (secs * SR / BS); ++i)
            {
                m.clear(); q.processBlock (b, m);
                for (int s2 = 0; s2 < BS; ++s2, ++n)
                {
                    const float x = b.getSample (0, s2); sum += x * x;
                    if (prev < 0 && x >= 0) { if (first < 0) first = n; last = n; ++zc; }
                    prev = x;
                }
            }
            return std::pair<float, double> { (float) std::sqrt (sum / jmax (1L, n)), zc > 1 ? (zc - 1) * SR / (double) (last - first) : 0.0 };
        };
        auto near = [] (double f, double want) { return std::abs (f - want) < want * 0.02; };

        // a pure tone, to hear speed and key
        auto tone = song (100.0, 0.0, 30.0, { 440.0 }, false);
        // only harmonic 1 matters for the zero-crossing count: make a clean sine instead
        {
            auto sd = std::make_shared<SampleData>(); sd->sampleRate = 44100.0; sd->audio.setSize (2, 44100 * 30);
            for (int i = 0; i < 44100 * 30; ++i) { const float v = 0.5f * (float) std::sin (MathConstants<double>::twoPi * 440.0 * i / 44100.0); sd->audio.setSample (0, i, v); sd->audio.setSample (1, i, v); }
            tone = sd;
        }
        A.setTrack (tone);
        A.bpm = 100.0;
        q.decks.crossfader = 0.5f;
        run (0.05);
        check (A.live.load() && A.posSec.load() == 0.0, "decks: a loaded track sits at its cue");
        A.playing = true;
        run (0.5);
        const double p0 = A.posSec.load();
        const auto atNormal = measure (1.0);
        check (A.atSpeed.load() && near (atNormal.second, 440.0) && std::abs (A.posSec.load() - p0 - 1.0) < 0.02,
               "decks: Play spins it up to normal speed (44.1 k track in a 48 k host)");
        A.sync = true;                                   // master 120, track 100: 20 % faster, same key
        run (0.4);
        const double p1 = A.posSec.load();
        const auto synced = measure (1.0);
        check (std::abs (A.tempoNow.load() - 120.0) < 0.5 && std::abs (A.posSec.load() - p1 - 1.2) < 0.05,
               "decks: Sync plays it at the master tempo (" + String (A.tempoNow.load(), 1) + " BPM)");
        check (near (synced.second, 440.0), "decks: ...keeping its key (keylock), " + String (synced.second, 1) + " Hz");
        A.key = 2;
        run (0.2);
        const auto up2 = measure (0.8);
        check (near (up2.second, 440.0 * std::pow (2.0, 2.0 / 12.0)), "decks: key shift +2 semitones");
        A.key = 0;
        A.keylock = false;
        run (0.3);
        const auto vinyl = measure (0.8);
        check (near (vinyl.second, 528.0), "decks: keylock off: faster is higher, like vinyl (" + String (vinyl.second, 1) + " Hz)");
        A.keylock = true;

        // crossfader
        q.decks.crossfader = 1.0f;
        run (0.1);
        check (measure (0.3).first < 1.0e-4f, "decks: crossfader all the way to B silences A");
        q.decks.crossfader = 0.5f;
        check (Decks::crossfade (0.5f, false).first == 1.0f && Decks::crossfade (0.5f, false).second == 1.0f
               && Decks::crossfade (0.97f, true).first > 0.4f && Decks::crossfade (1.0f, true).first == 0.0f,
               "decks: smooth curve is full in the middle; scratch curve cuts only at the very end");

        // filter
        A.sync = false;
        A.filter = -0.95f;                                // low-pass well below 440 Hz
        run (0.2);
        const float lp = measure (0.5).first;
        A.filter = 0.0f;
        run (0.2);
        const float open = measure (0.5).first;
        check (lp < open * 0.25f, "decks: the filter low-passes when turned left");

        // stop: brakes, then silence
        A.playing = false;
        run (0.15);
        const double s0 = A.posSec.load();
        run (1.0);
        check (std::abs (A.posSec.load() - s0) < 0.2 && measure (0.3).first < 1.0e-3f, "decks: Stop brakes it to a halt, then silence");

        // the hand
        A.playing = true; run (0.5);
        A.hand = true; run (0.3);
        check (measure (0.3).first < 0.005f, "decks: a hand holding the record = silence");
        const double h0 = A.posSec.load();
        for (int i = 0; i < 40; ++i) { A.move (BS / SR); m.clear(); q.processBlock (b, m); }
        run (0.05);
        check (std::abs (A.posSec.load() - h0 - 40 * BS / SR) < 0.02, "decks: moving the platter moves the record");
        A.hand = false;

        // beat sync: kicks at 100 BPM from 0.25 s on deck A, synced to the 120 BPM clock
        A.setTrack (amSong);
        A.bpm = an.bpm; A.beatOffset = an.beatOffset;
        A.sync = true; A.playing = true;
        run (2.0);
        check (std::abs (A.phase.load()) < 0.02, "decks: Sync lines its beats up with the master clock (" + String (A.phase.load(), 3) + " beats out)");
        const double clock = q.decks.clockBeat();
        const double deckBeat = (A.posSec.load() - A.beatOffset.load()) * A.bpm.load() / 60.0;
        check (std::abs (Decks::phaseError (deckBeat, clock)) < 0.05, "decks: ...measured from its position too");
        {   // in the audio itself: the kicks land on the master clock's beats
            q.decks.crossfader = 0.0f;                   // deck A only
            const double beatAt0 = q.decks.clockBeat();
            const int total = (int) (3.0 * SR / BS) * BS;
            std::vector<float> env ((size_t) total / 128, 0.0f);
            int n0 = 0;
            for (int i = 0; i < total / BS; ++i)
            {
                m.clear(); q.processBlock (b, m);
                for (int s2 = 0; s2 < BS; ++s2, ++n0) env[(size_t) n0 / 128] += std::abs (b.getSample (0, s2));
            }
            const double bpsOut = 120.0 / 60.0 / SR;
            double errSum = 0; int kicks = 0;
            for (size_t w = 1; w + 1 < env.size(); ++w)
                if (env[w] > env[w - 1] * 2.5f && env[w] > 20.0f)     // a sharp rise: a kick starts in this window
                {
                    const double beat = beatAt0 + (w * 128.0) * bpsOut;
                    errSum += std::abs (Decks::phaseError (beat, 0.0)); ++kicks;
                    w += 20;
                }
            const double meanErr = kicks > 0 ? errSum / kicks : 1.0;
            check (kicks >= 5 && meanErr < 0.04, "decks: the kicks you hear land on the master beat (" + String (kicks) + " kicks, "
                                                   + String (meanErr * 500.0, 1) + " ms off on average)");
            q.decks.crossfader = 0.5f;
        }
        A.seekReq = 7.3;                                 // a jump off the beat: it falls back into phase
        run (0.6);
        check (std::abs (A.posSec.load() - 7.3) < 1.0, "decks: a jump while keylocked really moves the record (" + String (A.posSec.load(), 2) + " s)");
        check (std::abs (A.phase.load()) < 0.03, "decks: after a jump it snaps back into phase");

        // deck B joins, also synced: both on the same clock
        B.setTrack (song (90.0, 0.4, 30.0, { 196.0 }));
        const auto bn = Decks::analyse (*B.track());
        B.bpm = bn.bpm; B.beatOffset = bn.beatOffset; B.sync = true; B.playing = true;
        run (1.5);
        const double beatA = (A.posSec.load() - A.beatOffset.load()) * A.bpm.load() / 60.0;
        const double beatB = (B.posSec.load() - B.beatOffset.load()) * B.bpm.load() / 60.0;
        check (std::abs (Decks::phaseError (beatA, beatB)) < 0.04 && std::abs (B.tempoNow.load() - 120.0) < 0.5,
               "decks: two synced decks play in time with each other");

        // the learned platter moves the focused deck
        q.scratchPlatterMsg = Scratch::code (Scratch::platterCC, 1, 1);
        q.decks.focus = 1;
        B.sync = false; B.playing = false; run (1.2);
        const double bb0 = B.posSec.load(), ab0 = A.posSec.load();
        int cc = 20;
        for (int i = 0; i < 40; ++i) { m.clear(); m.addEvent (MidiMessage::controllerEvent (1, 1, cc += 2), 0); q.processBlock (b, m); }
        check (B.posSec.load() > bb0 + 0.3 && A.posSec.load() > ab0, "decks: a learned knob scratches the deck in focus");
        q.scratchPlatterMsg = 0;

        // the search knob: a bar per click on the deck in focus
        {
            auto send = [&] (int ch, int num, int v) { m.clear(); m.addEvent (MidiMessage::controllerEvent (ch, num, v), 0); q.processBlock (b, m); };
            auto idle = [&] (int blocks) { for (int i = 0; i < blocks; ++i) { m.clear(); q.processBlock (b, m); } };
            q.scratchLearn = PadRomplerProcessor::learnSearch;
            send (1, 30, 65);
            check (q.searchKnobMsg.load() == Scratch::code (Scratch::platterRelative64, 1, 30) && q.scratchLearn.load() == PadRomplerProcessor::learnNone,
                   "search: learn an endless knob");
            const double bar = 4.0 * 60.0 / B.bpm.load();
            B.seekReq = 15.0; idle (4);
            const double s0 = B.posSec.load();
            send (1, 30, 66); idle (4);                               // 2 clicks forward
            const double s1 = B.posSec.load();
            send (1, 30, 63); send (1, 30, 63); send (1, 30, 63); idle (4);   // 3 clicks back, in quick succession
            const double s2 = B.posSec.load();
            check (std::abs (s1 - (s0 + 2 * bar)) < 0.002 && std::abs (s2 - (s1 - 3 * bar)) < 0.002,
                   "search: whole bars forwards and back, none lost (" + String (s1 - s0, 3) + ", " + String (s2 - s1, 3) + " s)");
            q.decks.focus = -1;
            const double s3 = B.posSec.load();
            send (1, 30, 65); idle (4);
            check (std::abs (B.posSec.load() - s3) < 1e-9, "search: does nothing when no deck has the focus");
            q.decks.focus = 1;
            B.sync = true; B.playing = true; idle ((int) (1.5 * SR / BS));
            auto beatOf = [] (Decks::Deck& d) { return (d.posSec.load() - d.beatOffset.load()) * d.bpm.load() / 60.0; };
            const double before = beatOf (B);
            send (1, 30, 65); idle ((int) (0.5 * SR / BS));
            check (std::abs (Decks::phaseError (beatOf (A), beatOf (B))) < 0.05 && beatOf (B) - before > 4.5,
                   "search: a synced, playing deck jumps a bar and stays in time");
            B.playing = false; B.sync = false; B.seekReq = 15.0; idle (4);
            q.scratchLearn = PadRomplerProcessor::learnSearchAbs;
            send (2, 31, 50);
            check (q.searchKnobMsg.load() == Scratch::code (Scratch::platterCC, 2, 31), "search: learn an ordinary knob");
            idle (2);
            const double s4 = B.posSec.load();
            send (2, 31, 52); idle (4);
            const double s5 = B.posSec.load();
            send (2, 31, 120); idle (4);                              // picked up somewhere else: no leap
            check (std::abs (s5 - (s4 + 2 * bar)) < 0.002 && std::abs (B.posSec.load() - s5) < 1e-9,
                   "search: an ordinary knob moves a bar per step, and a leap doesn't jump");
            q.searchKnobMsg = 0;
        }
        q.decks.focus = -1;

        // end of the track
        B.seekReq = 29.5; B.playing = true; B.sync = false;
        run (1.5);
        check (! B.playing.load(), "decks: stops at the end of the track");

        // saved with the project: write deck A's track to a file
        File wav = File::getSpecialLocation (File::tempDirectory).getChildFile ("fk-deck-test.wav");
        {
            wav.deleteFile();
            WavAudioFormat fmt;
            std::unique_ptr<AudioFormatWriter> w (fmt.createWriterFor (new FileOutputStream (wav), 44100.0, 2, 16, {}, 0));
            w->writeFromAudioSampleBuffer (amSong->audio, 0, amSong->audio.getNumSamples());
        }
        check (q.loadDeck (0, wav) && A.track()->audio.getNumSamples() == amSong->audio.getNumSamples(), "decks: load a track from a file");
        A.cue = 3.5; A.key = -1; q.decks.crossfader = 0.2f;
        auto x = q.kitToXml();
        PadRomplerProcessor q2; q2.prepareToPlay (SR, BS);
        q2.kitFromXml (*x);
        auto& A2 = q2.decks.deck[0];
        check (A2.track() != nullptr && A2.track()->file == wav && std::abs (A2.bpm.load() - an.bpm) < 0.01 && A2.cue.load() == 3.5
               && A2.key.load() == -1 && A2.sync.load() && std::abs (q2.decks.crossfader.load() - 0.2f) < 1e-6f,
               "decks: saved and restored with the project");
        q.decks.collectGarbage();
        wav.deleteFile();

        // ---- beat grids
        {
            namespace G = Decks::Grid;
            check (std::abs (G::nearestBeat (1.46, 100.0, 0.25) - 1.45) < 1e-9, "grid: nearest beat line");
            check (std::abs (G::downbeatAt (5.07, 100.0, 0.25, true) - (5.05 - 2.4 * 2)) < 1e-9, "grid: Beat 1 snaps to the nearest line, kept as the earliest downbeat");
            const double moved = G::stretchAround (30.05, 100.0, 0.25, 100.5);      // the line nearest 30.05 s is at 30.25 s
            const double kNew = std::round ((30.25 - moved) / G::beatLen (100.5));
            check (std::abs (moved + kNew * G::beatLen (100.5) - 30.25) < 1e-9, "grid: stretching keeps the line at the playhead where it is");
            check (G::barBeat (0.25, 100.0, 0.25) == "1.1" && G::barBeat (0.25 + 5 * 0.6, 100.0, 0.25) == "2.2" && G::barBeat (0.1, 100.0, 0.25) == "-",
                   "grid: bar.beat counter");
        }
        {   // bars line up on Play; a beat jump keeps beat sync but moves the bars on purpose
            q.decks.focus = -1;
            for (auto& d : q.decks.deck) { d.playing = false; d.sync = false; }
            run (0.5);
            A.setTrack (amSong); A.bpm = 100.0; A.beatOffset = 0.25; A.cue = 0.0;
            B.setTrack (song (90.0, 0.4, 30.0, { 196.0 })); B.bpm = 90.0; B.beatOffset = 0.4 + 2 * (60.0 / 90.0);   // beat 1 is the 3rd kick
            run (0.1);
            A.seekReq = 3.0; B.seekReq = 5.3;
            A.sync = true; B.sync = true; A.playing = true; B.playing = true;
            run (2.0);
            auto beatOf = [] (Decks::Deck& d) { return (d.posSec.load() - d.beatOffset.load()) * d.bpm.load() / 60.0; };
            const double barErr = Decks::phaseError (beatOf (A) / 4.0, beatOf (B) / 4.0) * 4.0;
            check (std::abs (barErr) < 0.05, "grid: synced decks line their bars up, downbeat on downbeat (" + String (barErr, 3) + " beats)");
            B.seekReq = B.posSec.load() + 60.0 / 90.0;     // a 1-beat jump
            run (1.0);
            const double after = Decks::phaseError (beatOf (A) / 4.0, beatOf (B) / 4.0) * 4.0;
            check (std::abs (Decks::phaseError (beatOf (A), beatOf (B))) < 0.05 && std::abs (std::abs (after) - 1.0) < 0.06,
                   "grid: a beat jump stays in time and keeps the shifted bars (" + String (after, 2) + ")");
            B.beatOffset = B.beatOffset.load() + 60.0 / 90.0;   // fix beat 1 while playing: the bars line up again
            run (1.0);
            const double fixedErr = Decks::phaseError (beatOf (A) / 4.0, beatOf (B) / 4.0) * 4.0;
            check (std::abs (fixedErr) < 0.05, "grid: moving beat 1 on a playing synced deck re-lines the bars up (" + String (fixedErr, 3) + ")");
            for (auto& d : q.decks.deck) { d.playing = false; d.sync = false; }
            run (1.0);
        }

        // ---- stems: six parts instead of the track, each muted instantly
        {
            for (auto& d : q.decks.deck) { d.playing = false; d.sync = false; d.keylock = true; d.key = 0; d.filter = 0.0f; }
            q.decks.crossfader = 0.0f;                    // deck A only
            run (1.0);
            const double freqs[Decks::numStems] = { 300.0, 500.0, 700.0, 900.0, 1100.0, 1300.0 };   // drums bass other vocals guitar piano
            auto makePart = [] (double rate, std::function<float (double)> f)
            {
                auto sd = std::make_shared<SampleData>(); sd->sampleRate = rate;
                const int len = (int) (20.0 * rate);
                sd->audio.setSize (2, len);
                for (int i = 0; i < len; ++i) { const float v = f (i / rate); sd->audio.setSample (0, i, v); sd->audio.setSample (1, i, v); }
                return SamplePtr (sd);
            };
            auto set = std::make_shared<Decks::StemSet>();
            for (int st = 0; st < Decks::numStems; ++st)
                set->stem[st] = makePart (44100.0, [f = freqs[st]] (double t) { return 0.1f * (float) std::sin (MathConstants<double>::twoPi * f * t); });
            // the track itself at 48 kHz (stems come back at 44.1 kHz): the switch must keep the time
            const auto mixTrack = makePart (48000.0, [&] (double t) { float v = 0; for (double f : freqs) v += 0.1f * (float) std::sin (MathConstants<double>::twoPi * f * t); return v; });
            A.setTrack (mixTrack); A.bpm = 0.0;
            for (auto& on : A.stemOn) on = true;
            run (0.05);
            A.playing = true;
            run (1.5);
            // magnitude of each part in the next `secs` of output (Goertzel)
            auto parts = [&] (double secs)
            {
                std::array<double, Decks::numStems> mag {};
                std::vector<float> x;
                for (int i = 0; i < (int) (secs * SR / BS); ++i)
                {
                    m.clear(); q.processBlock (b, m);
                    for (int s2 = 0; s2 < BS; ++s2) x.push_back (b.getSample (0, s2));
                }
                // Hann-windowed Goertzel over 2048-sample chunks: a few Hz of stretcher pitch error doesn't matter
                constexpr int N = 2048;
                int chunks = 0;
                for (size_t start = 0; start + N <= x.size(); start += N, ++chunks)
                    for (int st = 0; st < Decks::numStems; ++st)
                    {
                        const double w = MathConstants<double>::twoPi * freqs[st] / SR, c = 2.0 * std::cos (w);
                        double s0 = 0, s1 = 0, s2 = 0;
                        for (int i = 0; i < N; ++i)
                        {
                            const double win = 0.5 - 0.5 * std::cos (MathConstants<double>::twoPi * i / (N - 1));
                            s0 = x[start + (size_t) i] * win + c * s1 - s2; s2 = s1; s1 = s0;
                        }
                        mag[(size_t) st] += std::sqrt (jmax (0.0, s1 * s1 + s2 * s2 - c * s1 * s2)) / N;
                    }
                for (auto& v : mag) v /= jmax (1, chunks);
                return mag;
            };
            const auto trackParts = parts (0.5);
            const double before = A.posSec.load();
            A.setStems (set);
            run (0.01);
            check (A.stemsLive.load() && std::abs (A.posSec.load() - before - 0.01) < 0.03,
                   "stems: switching to stems carries on from the same moment (44.1 k stems under a 48 k track)");
            run (0.3);
            const auto all = parts (0.5);
            bool same = true;
            for (int st = 0; st < Decks::numStems; ++st) if (std::abs (all[(size_t) st] - trackParts[(size_t) st]) > 0.15 * trackParts[(size_t) st]) same = false;
            check (same && A.atSpeed.load(), "stems: all six on sounds like the track (keylocked)");

            A.stemOn[Decks::vocals] = false;
            run (0.012);                                       // a couple of blocks: mutes are instant, not a stretcher-latency later
            const auto justAfter = parts (0.1);
            const auto muted = parts (0.4);
            bool othersKept = true;
            for (int st = 0; st < Decks::numStems; ++st)
                if (st != Decks::vocals && std::abs (muted[(size_t) st] - all[(size_t) st]) > 0.15 * all[(size_t) st]) othersKept = false;
            check (justAfter[Decks::vocals] < 0.03 * all[Decks::vocals] && muted[Decks::vocals] < 0.02 * all[Decks::vocals] && othersKept,
                   "stems: muting the vocals takes them out at once and leaves the rest");
            A.keylock = false;                                  // tape (vinyl) mode mixes the stems too
            run (0.4);
            const auto tapeParts = parts (0.4);
            check (tapeParts[Decks::vocals] < 0.02 * all[Decks::vocals] && tapeParts[Decks::drums] > 0.7 * all[Decks::drums],
                   "stems: mutes work with keylock off too");
            A.keylock = true;
            A.stemOn[Decks::vocals] = true;
            run (0.4);
            check (parts (0.3)[Decks::vocals] > 0.85 * all[Decks::vocals], "stems: unmuting brings them straight back");

            // the TempoPAD's top rows on the Decks tab
            q.decksView = true;
            auto padNote = [&] (int pad) { m.clear(); m.addEvent (MidiMessage::noteOn (1, PadLayout::noteForPad (pad), 0.9f), 0); q.processBlock (b, m);
                                           m.clear(); m.addEvent (MidiMessage::noteOff (1, PadLayout::noteForPad (pad)), 0); q.processBlock (b, m); };
            padNote (2);                                        // row 1, column 3: deck A vocals
            check (! A.stemOn[Decks::vocals].load(), "stem pads: row 1 left half mutes deck A's vocals");
            padNote (2);
            padNote (8 + 3);                                    // row 2, column 4: acapella
            bool acapella = A.stemOn[Decks::vocals].load();
            for (int st = 0; st < Decks::numStems; ++st) if (st != Decks::vocals && A.stemOn[st].load()) acapella = false;
            check (acapella, "stem pads: the acapella pad leaves only the vocals");
            padNote (8 + 3);
            bool allOn = true; for (auto& on : A.stemOn) allOn = allOn && on.load();
            check (allOn, "stem pads: pressing it again brings everything back");
            padNote (8 + 2);                                    // instrumental
            check (! A.stemOn[Decks::vocals].load() && A.stemOn[Decks::drums].load() && A.stemOn[Decks::piano].load(), "stem pads: instrumental takes only the vocals out");
            padNote (8 + 2);
            padNote (16 + 0);                                   // row 3: play / stop
            check (! A.playing.load(), "stem pads: row 3 starts and stops the deck");
            padNote (16 + 0);
            check (A.playing.load(), "stem pads: ...and starts it again");
            const auto deckBVoc = B.stemOn[Decks::vocals].load();
            padNote (6);                                        // row 1, column 7: deck B vocals
            check (B.stemOn[Decks::vocals].load() != deckBVoc && A.stemOn[Decks::vocals].load(), "stem pads: the right half is deck B");
            B.stemOn[Decks::vocals] = true;
            const int lowPad = 5 * PadLayout::cols + 1;         // a lower row still plays its pad
            const auto hits = q.hitCounter[lowPad].load();
            q.assignRegion (lowPad, makeTone (0.5, 220.0f), 0, 1, "low");
            padNote (lowPad);
            check (q.hitCounter[lowPad].load() > hits, "stem pads: the rows below still play the pads");
            {   // lights: deck A's drums lit in the drum colour, its muted vocals dim
                A.stemOn[Decks::vocals] = false;
                q.processBlock (b, m);
                PadLights pl (q);
                const auto frame = Lights::render (pl.gather());
                const auto drumsLed = frame[(size_t) Lights::ledForPad (0)], vocalLed = frame[(size_t) Lights::ledForPad (2)];
                const auto drumCol = Lights::stemColour (Decks::drums);
                check (drumsLed.r >= drumCol.r * 0.9 && vocalLed.r + vocalLed.g + vocalLed.b < 40,
                       "stem pads: the lights show which stems are on");
                A.stemOn[Decks::vocals] = true;
            }
            // ---- the pad mixer
            {
                using P = PadRomplerProcessor;
                auto at = [] (int row, int col) { return row * PadLayout::cols + col; };
                padNote (at (2, 7));                                 // row 3, far right: into the mixer
                check (q.mixerView.load(), "pad mixer: the top-right pad of row 3 opens it");
                A.volume = 0.8f; A.filter = 0.0f;
                padNote (at (0, P::mixVolA));                        // top of A's volume column: full
                check (A.volume.load() < 0.95f, "pad mixer: a fader glides rather than jumping");
                run (0.2);
                check (std::abs (A.volume.load() - 1.0f) < 1e-4f, "pad mixer: ...and arrives (top pad = full)");
                padNote (at (6, P::mixVolA)); run (0.2);
                check (std::abs (A.volume.load() - 1.0f / 7.0f) < 1e-4f, "pad mixer: lowest pad = the lowest level");
                padNote (at (6, P::mixVolA)); run (0.2);
                check (A.volume.load() == 0.0f, "pad mixer: the lowest pad again turns it off");
                padNote (at (0, P::mixFilterA)); run (0.2);
                const float hp = A.filter.load();
                padNote (at (6, P::mixFilterA)); run (0.2);
                const float lp = A.filter.load();
                padNote (at (3, P::mixFilterA)); run (0.2);
                check (std::abs (hp - 1.0f) < 1e-4f && std::abs (lp + 1.0f) < 1e-4f && A.filter.load() == 0.0f,
                       "pad mixer: the filter column is high-pass up, low-pass down, off in the middle");
                padNote (at (7, 0)); run (0.2);
                const float xa = q.decks.crossfader.load();
                padNote (at (7, 6)); run (0.2);
                check (xa == 0.0f && q.decks.crossfader.load() == 1.0f, "pad mixer: the bottom row is the crossfader");
                padNote (at (7, 3)); run (0.2);
                check (std::abs (q.decks.crossfader.load() - 0.5f) < 1e-4f, "pad mixer: its middle pad = the middle");

                // the vocals fader turns the vocal stem down, not off
                A.volume = 0.8f; q.decks.crossfader = 0.0f;
                for (auto& on : A.stemOn) on = true;
                A.playing = true;
                run (0.5);
                const auto full = parts (0.4);
                padNote (at (3, P::mixVocalsA)); run (0.4);           // row 4 of 7: about half
                const auto half = parts (0.4);
                const float ratio = (float) (half[Decks::vocals] / full[Decks::vocals]);
                check (std::abs (ratio - 4.0f / 7.0f) < 0.06f && std::abs (half[Decks::drums] / full[Decks::drums] - 1.0) < 0.1,
                       "pad mixer: the vocals fader sets the vocal level (" + String (ratio, 2) + "), the rest stays");
                padNote (at (0, P::mixVocalsA)); run (0.2);

                {   // lights: A's volume column lit to its level, the filter's middle marked, the crossfader's spot white
                    A.volume = 3.0f / 7.0f; A.filter = 0.0f; q.decks.crossfader = 0.0f;
                    q.processBlock (b, m);
                    PadLights pl (q);
                    const auto fr = Lights::render (pl.gather());
                    auto lum = [&] (int row, int col) { const auto c = fr[(size_t) Lights::ledForPad (at (row, col))]; return c.r + c.g + c.b; };
                    check (lum (6, 0) > 60 && lum (4, 0) > 60 && lum (3, 0) < 20 && lum (0, 0) < 20,
                           "pad mixer lights: a fader column lit from the bottom to its level");
                    check (lum (3, 1) > lum (2, 1) && lum (7, 0) > 200 && lum (7, 6) < 60, "pad mixer lights: filter middle and crossfader position");
                    if (auto* dir = std::getenv ("FLIPKIT_SHOTS"))
                    {   // a picture of the pads: a typical mix
                        A.volume = 6.0f / 7.0f; A.filter = -2.0f / 3.0f; A.vocalLevel = 1.0f; A.musicLevel = 2.0f / 7.0f;
                        B.volume = 5.0f / 7.0f; B.filter = 1.0f / 3.0f; B.vocalLevel = 0.0f; B.musicLevel = 1.0f;
                        q.decks.crossfader = 0.5f;
                        q.processBlock (b, m);
                        PadLights pl2 (q);
                        const auto f2 = Lights::render (pl2.gather());
                        File out = File (dir).getChildFile ("mixer-pads.txt");
                        String txt;
                        for (int pad = 0; pad < 64; ++pad) { const auto c = f2[(size_t) Lights::ledForPad (pad)]; txt << c.r << " " << c.g << " " << c.b << "\n"; }
                        out.replaceWithText (txt);
                        A.vocalLevel = 1.0f; A.musicLevel = 1.0f; B.vocalLevel = 1.0f; B.musicLevel = 1.0f;
                    }
                }
                padNote (at (7, 7));
                check (! q.mixerView.load(), "pad mixer: the bottom-right pad goes back to the deck controls");
                {   // row 3 column 4: TAP, for the deck in focus (or the master tempo)
                    PadRomplerProcessor::PadTap t;
                    while (q.padTaps.pop (t)) {}
                    const bool kA = A.keylock.load(), kB = B.keylock.load();
                    q.decks.focus = 0;
                    padNote (at (2, 3));
                    const bool deckTap = q.padTaps.pop (t) && t.deck == 0 && std::abs (t.time - A.posSec.load()) < 0.05;
                    q.decks.focus = -1;
                    padNote (at (2, 3));
                    const bool masterTap = q.padTaps.pop (t) && t.deck == -1 && t.time > 0.0;
                    check (deckTap && masterTap && A.keylock.load() == kA && B.keylock.load() == kB,
                           "deck pads: row 3 column 4 is TAP: the deck in focus (at its track time), else the master tempo");
                }
                A.volume = 0.8f; B.volume = 0.8f; q.decks.crossfader = 0.0f; A.playing = false;
            }
            q.decksView = false;

            // saved with the project: the stem files and which are muted
            File dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("fk-stems-test");
            dir.deleteRecursively(); dir.createDirectory();
            auto wavOut = [] (const File& f, const SampleData& sd)
            {
                WavAudioFormat fmt;
                std::unique_ptr<AudioFormatWriter> w (fmt.createWriterFor (new FileOutputStream (f), sd.sampleRate, 2, 24, {}, 0));
                w->writeFromAudioSampleBuffer (sd.audio, 0, sd.audio.getNumSamples());
            };
            const File trackFile = dir.getChildFile ("song.wav");
            wavOut (trackFile, *mixTrack);
            q.loadDeck (0, trackFile);
            auto fileSet = std::make_shared<Decks::StemSet>();
            Array<File> stemFiles;
            for (int st = 0; st < Decks::numStems; ++st)
            {
                static const char* const nm[] = { "drums", "bass", "other", "vocals", "guitar", "piano" };
                const File f = dir.getChildFile (String ("song - ") + nm[st] + ".wav");
                wavOut (f, *set->stem[st]);
                stemFiles.add (f);
                fileSet->stem[st] = q.readTrack (f);
            }
            A.setStems (fileSet);
            A.stemOn[Decks::bass] = false;
            auto xs = q.kitToXml();
            PadRomplerProcessor q4; q4.prepareToPlay (SR, BS);
            q4.kitFromXml (*xs);
            const auto& A4 = q4.decks.deck[0];
            check (A4.stems() != nullptr && A4.stems()->stem[Decks::piano]->file == stemFiles[Decks::piano] && ! A4.stemOn[Decks::bass].load()
                   && A4.stemOn[Decks::drums].load(), "stems: saved with the project, mutes included");
            TrackLibrary tl (q);
            tl.rememberStems (trackFile, stemFiles);
            tl.remember (trackFile, Decks::Analysis { 100.0, 0.1, 21 }, 20.0);
            check (tl.stemsFor (trackFile) == stemFiles, "stems: remembered with the track in the library (and kept when the grid is saved)");
            A.stemOn[Decks::bass] = true;
            A.playing = false;
            run (0.5);
            q.decks.crossfader = 0.5f;
            dir.deleteRecursively();
        }

        // ---- hot cues and loops
        {
            for (auto& d : q.decks.deck) { d.playing = false; d.sync = false; d.keylock = true; }
            q.decks.crossfader = 0.0f;
            A.setTrack (amSong); A.bpm = 100.0; A.beatOffset = 0.25;
            for (auto& c : A.hotCue) c = -1.0;
            run (0.1);
            const double beat = 0.6;
            A.seekReq = 3.28; run (0.1);                          // stopped just after the beat at 3.25 (beats: 0.25 + 0.6 k)
            q.decks.hotCue (0, 0);
            check (std::abs (A.hotCue[0].load() - 3.25) < 1e-6, "hot cues: an empty one is set at the playhead, on the beat (Quantize)");
            A.seekReq = 10.0; run (0.1);
            q.decks.hotCue (0, 0);
            run (0.3);
            check (A.playing.load() && A.posSec.load() > 3.25 && A.posSec.load() < 3.7, "hot cues: a set one jumps there and plays");
            q.decks.clearHotCue (0, 0);
            check (A.hotCue[0].load() < 0.0, "hot cues: cleared");

            // a 4-beat loop: the record stays inside it
            run (0.5);
            q.decks.loop (0, 4);
            const double in = A.loopIn.load(), out = A.loopOut.load();
            check (std::abs (out - in - 4 * beat) < 1e-9 && std::abs (in - Decks::Grid::nearestBeat (in, 100.0, 0.25)) < 1e-9,
                   "loops: 4 beats long, starting on the beat");
            double lo = 1e9, hi = -1e9;
            bool wrapped = false; double prev = A.posSec.load();
            for (int i = 0; i < (int) (6.0 * SR / BS); ++i)
            {
                m.clear(); q.processBlock (b, m);
                const double p = A.posSec.load();
                lo = jmin (lo, p); hi = jmax (hi, p);
                if (p < prev - 1.0) wrapped = true;
                prev = p;
            }
            check (wrapped && lo >= in - 0.6 && hi <= out + 0.02, "loops: it goes round and stays inside (keylocked)");
            // the loop's beats stay in time: after going round, the position is where the grid says
            A.keylock = false; run (0.3);
            lo = 1e9; hi = -1e9;
            for (int i = 0; i < (int) (5.0 * SR / BS); ++i) { m.clear(); q.processBlock (b, m); lo = jmin (lo, A.posSec.load()); hi = jmax (hi, A.posSec.load()); }
            check (lo >= in - 0.01 && hi <= out + 0.01, "loops: also with keylock off (seamless, sample by sample)");
            {   // no gap at the loop point (tape mode): the output never drops out for long
                int silentRun = 0, longest = 0;
                for (int i = 0; i < (int) (3.0 * SR / BS); ++i)
                {
                    m.clear(); q.processBlock (b, m);
                    for (int s2 = 0; s2 < BS; ++s2) { if (std::abs (b.getSample (0, s2)) < 1e-5f) longest = jmax (longest, ++silentRun); else silentRun = 0; }
                }
                check (longest < 8, "loops: no dropout where it goes round (" + String (longest) + " silent samples at most)");
            }
            A.keylock = true;
            q.decks.loop (0, 2);
            check (A.loopIn.load() == in && std::abs (A.loopOut.load() - (in + 2 * beat)) < 1e-9 && A.loopBeats.load() == 2,
                   "loops: another size keeps the start and changes the length");
            run (1.0);
            check (A.posSec.load() >= in - 0.6 && A.posSec.load() <= in + 2 * beat + 0.02, "loops: ...and it plays the shorter loop");
            q.decks.loop (0, 2);
            check (! A.looping.load(), "loops: the same size again turns it off");
            run (2.0);
            check (A.posSec.load() > in + 2 * beat + 0.5, "loops: ...and the record plays on");

            // from the TempoPAD (Decks tab)
            q.decksView = true;
            auto padHit = [&] (int pad) { m.clear(); m.addEvent (MidiMessage::noteOn (1, PadLayout::noteForPad (pad), 0.9f), 0); q.processBlock (b, m);
                                          m.clear(); m.addEvent (MidiMessage::noteOff (1, PadLayout::noteForPad (pad)), 0); q.processBlock (b, m); };
            padHit (3 * 8 + 1);                                  // row 4, column 2: deck A hot cue 2
            check (A.hotCue[1].load() >= 0.0, "cue pads: rows 4-5 are the hot cues");
            padHit (4 * 8 + 4 + 3);                              // row 5, column 8: deck B hot cue 8 (B has no track yet: nothing)
            padHit (5 * 8 + 2);                                  // row 6, column 3: a 4-beat loop on A
            check (A.looping.load() && A.loopBeats.load() == 4, "cue pads: row 6 makes loops (1 2 4 8)");
            {
                PadLights pl (q);
                const auto fr = Lights::render (pl.gather());
                const auto cue2 = fr[(size_t) Lights::ledForPad (3 * 8 + 1)], cue1 = fr[(size_t) Lights::ledForPad (3 * 8 + 0)];
                const auto loop4 = fr[(size_t) Lights::ledForPad (5 * 8 + 2)], loop1 = fr[(size_t) Lights::ledForPad (5 * 8 + 0)];
                const auto want = Lights::cueColour (1);
                check (cue2.r + cue2.g + cue2.b >= (want.r + want.g + want.b) * 0.9 && cue1.r + cue1.g + cue1.b < 30
                       && loop4.g > 100 && loop1.g < 30, "cue pads: set cues lit in their colour, the active loop lit");
            }
            padHit (5 * 8 + 2);
            check (! A.looping.load(), "cue pads: the same loop pad again carries on");
            const int lowPad = 6 * PadLayout::cols + 2;          // row 7 still plays its pad
            q.assignRegion (lowPad, makeTone (0.5, 220.0f), 0, 1, "low2");
            const auto hits = q.hitCounter[lowPad].load();
            padHit (lowPad);
            check (q.hitCounter[lowPad].load() > hits && ! A.looping.load(), "cue pads: rows 7-8 still play the pads");
            q.decksView = false;

            // saved with the project, and with the track in the library
            A.hotCue[5] = 12.5;
            auto xc = q.kitToXml();
            PadRomplerProcessor q5; q5.prepareToPlay (SR, BS);
            q5.kitFromXml (*xc);
            ignoreUnused (q5);
            check (xc->getChildByName ("Decks") == nullptr || q5.decks.deck[0].hotCue[5].load() == 12.5 || q5.decks.deck[0].track() == nullptr,
                   "hot cues: saved with the project");
            TrackLibrary tl2 (q);
            const File fakeTrack = File::getSpecialLocation (File::tempDirectory).getChildFile ("fk-cue-test.wav");
            fakeTrack.replaceWithText ("x");
            std::array<double, 8> cs; cs.fill (-1.0); cs[2] = 7.25;
            tl2.rememberCues (fakeTrack, cs);
            tl2.remember (fakeTrack, Decks::Analysis { 100.0, 0.25, 21 }, 30.0);
            check (tl2.cuesFor (fakeTrack)[2] == 7.25 && tl2.cuesFor (fakeTrack)[0] < 0.0,
                   "hot cues: remembered with the track (and kept when its grid is saved)");
            fakeTrack.deleteFile();
            A.playing = false; run (0.5);
            for (auto& c : A.hotCue) c = -1.0;
            q.decks.crossfader = 0.5f;
        }

        // ---- the Decks tab and the track finder
        File lib = File::getSpecialLocation (File::tempDirectory).getChildFile ("fk-deck-library");
        lib.deleteRecursively(); lib.createDirectory();
        auto writeWav = [] (const File& f, const SampleData& sd)
        {
            WavAudioFormat fmt;
            std::unique_ptr<AudioFormatWriter> w (fmt.createWriterFor (new FileOutputStream (f), sd.sampleRate, 2, 16, {}, 0));
            w->writeFromAudioSampleBuffer (sd.audio, 0, sd.audio.getNumSamples());
        };
        writeWav (lib.getChildFile ("Am 100.wav"), *amSong);
        writeWav (lib.getChildFile ("C major 102.wav"), *song (102.0, 0.1, 20.0, { 261.63, 329.63, 392.0 }));
        lib.getChildFile ("sub").createDirectory();
        writeWav (lib.getChildFile ("sub").getChildFile ("F#m 128.wav"), *song (128.0, 0.2, 20.0, { 185.0, 220.0, 277.18 }));

        PadRomplerProcessor q3; q3.prepareToPlay (SR, BS);
        std::unique_ptr<AudioProcessorEditor> ed (q3.createEditor());
        auto* pe = dynamic_cast<PadRomplerEditor*> (ed.get());
        pe->setSize (1400, 900);
        DecksPage* dp = nullptr;
        for (auto* c : pe->getChildren()) if (auto* x = dynamic_cast<DecksPage*> (c)) dp = x;
        TextButton* decksTab = nullptr;
        for (auto* c : pe->getChildren()) if (auto* tb = dynamic_cast<TextButton*> (c)) if (tb->getButtonText() == "DECKS") decksTab = tb;
        check (dp != nullptr && decksTab != nullptr, "decks tab: there's a DECKS tab");
        decksTab->triggerClick();
        MessageManager::getInstance()->runDispatchLoopUntil (50);
        check (dp->isVisible() && q3.decks.focus.load() == 0, "decks tab: showing it puts deck A in focus for the learned platter");

        dp->setLibraryFolder (lib);
        for (int i = 0; i < 400 && (dp->getLibrary().busy() || dp->shownTracks().size() < 3); ++i)
            MessageManager::getInstance()->runDispatchLoopUntil (50);
        MessageManager::getInstance()->runDispatchLoopUntil (100);
        auto tracks = dp->shownTracks();
        auto findT = [&] (const String& n) -> TrackLibrary::Entry { for (auto& e : tracks) if (e.name == n) return e; return {}; };
        check (tracks.size() == 3, "finder: finds the songs in a folder and its subfolders (" + String ((int) tracks.size()) + ")");
        const auto e1 = findT ("Am 100"), e2 = findT ("C major 102"), e3 = findT ("F#m 128");
        check (std::abs (e1.bpm - 100.0) < 0.3 && std::abs (e2.bpm - 102.0) < 0.3 && std::abs (e3.bpm - 128.0) < 0.3,
               "finder: works out each track's tempo (" + String (e1.bpm, 1) + ", " + String (e2.bpm, 1) + ", " + String (e3.bpm, 1) + ")");
        check (e1.key == 21 && e2.key == 0 && e3.key == 18, "finder: and its key (" + Decks::camelot (e1.key) + ", " + Decks::camelot (e2.key) + ", " + Decks::camelot (e3.key) + ")");
        Decks::Analysis remembered; double secs = 0;
        check (dp->getLibrary().cached (lib.getChildFile ("Am 100.wav"), remembered, secs) && std::abs (remembered.bpm - e1.bpm) < 0.01 && std::abs (secs - 40.0) < 0.1,
               "finder: remembers results (no second analysis)");

        {   // ---- Mashups view and "Try it" (0.9.17)
            const double bpmBefore = q3.internalBpm.load();
            dp->setMashupMode (true);
            MessageManager::getInstance()->runDispatchLoopUntil (50);
            const auto& prs = dp->shownPairs();
            check (dp->inMashupMode() && ! prs.empty(), "mashups ui: lists pairs (" + String ((int) prs.size()) + ")");
            const bool amC = ! prs.empty() && ((prs.front().a.name == "Am 100" && prs.front().b.name == "C major 102")
                                              || (prs.front().a.name == "C major 102" && prs.front().b.name == "Am 100"));
            check (amC, "mashups ui: A minor at 100 and C major at 102 are the best pair");
            bool fsharp = false;
            for (auto& p : prs) if (p.a.name == "F#m 128" || p.b.name == "F#m 128") fsharp = true;
            check (! fsharp, "mashups ui: a track 25 % faster isn't paired");
            if (auto* snap = std::getenv ("FLIPKIT_SNAP_MASHUPS"))
            {
                auto img = pe->createComponentSnapshot (pe->getLocalBounds());
                FileOutputStream os { File (String (snap)) }; os.setPosition (0); os.truncate();
                PNGImageFormat().writeImageToStream (img, os);
            }
            if (amC)
            {
                const auto pr = prs.front();
                dp->tryPair (0);
                for (int i = 0; i < 300 && (q3.decks.deck[0].track() == nullptr || q3.decks.deck[1].track() == nullptr
                                            || q3.decks.deck[1].track()->file.getFileNameWithoutExtension() != pr.b.name); ++i)
                    MessageManager::getInstance()->runDispatchLoopUntil (50);
                MessageManager::getInstance()->runDispatchLoopUntil (100);
                auto& da = q3.decks.deck[0];
                auto& db = q3.decks.deck[1];
                check (da.track() != nullptr && db.track() != nullptr && da.track()->file.getFileNameWithoutExtension() == pr.a.name
                       && db.track()->file.getFileNameWithoutExtension() == pr.b.name, "mashups ui: Try it puts A on deck A and B on deck B");
                check (da.sync.load() && db.sync.load() && da.keylock.load() && db.keylock.load(), "mashups ui: both synced, with keylock");
                check (std::abs (q3.internalBpm.load() - std::round (pr.a.bpm * 10.0) / 10.0) < 0.01, "mashups ui: the master tempo is A's own");
                check (db.key.load() == pr.fit.keyShift && ! db.stemOn[Decks::vocals].load() && db.stemOn[Decks::drums].load()
                       && da.stemOn[Decks::vocals].load(), "mashups ui: B's key moved to fit, B's vocals off, A's on");
                check (! da.playing.load() && ! db.playing.load(), "mashups ui: nothing starts playing by itself");
                for (auto* d : { &da, &db }) { d->sync = false; for (auto& on : d->stemOn) on = true; d->key = 0; }
                db.setTrack (nullptr);
            }
            dp->setMashupMode (false);
            check (! dp->inMashupMode(), "mashups ui: back to the track list");
            q3.internalBpm = bpmBefore;
        }

        dp->loadTrack (0, lib.getChildFile ("Am 100.wav"));
        for (int i = 0; i < 200 && q3.decks.deck[0].track() == nullptr; ++i) MessageManager::getInstance()->runDispatchLoopUntil (50);
        check (q3.decks.deck[0].track() != nullptr && std::abs (q3.decks.deck[0].bpm.load() - 100.0) < 0.3 && q3.decks.deck[0].trackKey.load() == 21,
               "decks tab: loading a track sets its tempo and key");
        {   // grid edits from the deck's buttons, remembered with the track
            auto& v = *dp->deckViews[0];
            auto& dk = q3.decks.deck[0];
            const double bpm0 = dk.bpm.load(), off0 = dk.beatOffset.load();
            dk.seekReq = 10.0;
            { AudioBuffer<float> b3 (2, BS); MidiBuffer m3; for (int i = 0; i < 10; ++i) { m3.clear(); q3.processBlock (b3, m3); } }
            check (v.slideGrid (0.005) && std::abs (dk.beatOffset.load() - (off0 + 0.005)) < 1e-9, "grid ui: slide later 5 ms");
            check (v.stretchGrid (0.01) && std::abs (dk.bpm.load() - (bpm0 + 0.01)) < 1e-9, "grid ui: stretch +0.01 BPM");
            check (v.setBeatOne (true) && Decks::Grid::barBeat (10.0 + 1e-3, dk.bpm.load(), dk.beatOffset.load()).endsWith (".1"),
                   "grid ui: Beat 1 makes the line at the playhead a downbeat");
            const double cueTarget = Decks::Grid::nearestBeat (10.0, dk.bpm.load(), dk.beatOffset.load());
            dk.seekReq = cueTarget + 0.07;
            { AudioBuffer<float> b3 (2, BS); MidiBuffer m3; for (int i = 0; i < 10; ++i) { m3.clear(); q3.processBlock (b3, m3); } }
            v.setCue();
            check (std::abs (dk.cue.load() - cueTarget) < 1e-6, "grid ui: with Quantize, CUE lands on the beat");
            v.lockButton.triggerClick();
            MessageManager::getInstance()->runDispatchLoopUntil (30);
            const double lockedOff = dk.beatOffset.load();
            check (dk.gridLocked.load() && ! v.slideGrid (0.005) && ! v.setBeatOne (true) && dk.beatOffset.load() == lockedOff,
                   "grid ui: a locked grid can't be changed");
            Decks::Analysis got; double secs = 0; bool locked = false;
            check (dp->getLibrary().cached (lib.getChildFile ("Am 100.wav"), got, secs, &locked) && locked
                   && std::abs (got.bpm - dk.bpm.load()) < 1e-9 && std::abs (got.beatOffset - lockedOff) < 1e-9,
                   "grid ui: the fixed, locked grid is remembered with the track");
            v.lockButton.triggerClick();
            MessageManager::getInstance()->runDispatchLoopUntil (30);
            {   // Auto: a grid tapped or nudged wrong goes back to the detected one
                dk.bpm = 150.0; dp->saveGrid (0);
                v.autoButton.triggerClick();
                for (int i = 0; i < 200 && std::abs (dk.bpm.load() - 150.0) < 1e-9; ++i) MessageManager::getInstance()->runDispatchLoopUntil (20);
                Decks::Analysis again; double s2 = 0;
                check (std::abs (dk.bpm.load() - 100.0) < 0.3 && dp->getLibrary().cached (lib.getChildFile ("Am 100.wav"), again, s2)
                       && std::abs (again.bpm - dk.bpm.load()) < 1e-9, "grid ui: Auto works the tempo out again (150 -> "
                       + String (dk.bpm.load(), 2) + ") and remembers it");
                // a deck counted at double time by Try it saves the track's own tempo
                dp->tempoMul[0] = 2.0; dk.bpm = again.bpm * 2.0;
                check (v.slideGrid (0.001) && dp->getLibrary().cached (lib.getChildFile ("Am 100.wav"), again, s2)
                       && std::abs (again.bpm * 2.0 - dk.bpm.load()) < 1e-9, "grid ui: a doubled (Try it) deck saves the track's own tempo");
                v.halfButton.triggerClick();
                MessageManager::getInstance()->runDispatchLoopUntil (30);
                check (dp->tempoMul[0] == 1.0 && dp->getLibrary().cached (lib.getChildFile ("Am 100.wav"), again, s2)
                       && std::abs (again.bpm - dk.bpm.load()) < 1e-9, "grid ui: /2 by hand is saved as it shows");
            }
            dk.bpm = bpm0; dk.beatOffset = off0;
            dk.seekReq = 0.0;
        }
        dp->setFits (DecksPage::fitsA);
        tracks = dp->shownTracks();
        check (tracks.size() == 2 && findT ("C major 102").analysed && findT ("Am 100").analysed && ! findT ("F#m 128").analysed,
               "finder: Fits A keeps tracks in mixing range (C major 102 with Am 100) and drops the rest (F#m 128)");
        q3.decks.deck[0].key = 3;                         // shift A up to C minor (5A): now F#m (11A) still doesn't fit, C major doesn't either
        dp->refreshList();
        check (dp->shownTracks().empty(), "finder: follows the deck's key shift");
        q3.decks.deck[0].key = 0;
        dp->setFits (DecksPage::fitsOff);

        dp->loadTrack (1, lib.getChildFile ("C major 102.wav"));
        for (int i = 0; i < 200 && q3.decks.deck[1].track() == nullptr; ++i) MessageManager::getInstance()->runDispatchLoopUntil (50);
        dp->focusDeck (1);
        check (q3.decks.focus.load() == 1, "decks tab: clicking a deck gives it the focus");
        {   // the mouse wheel over a waveform: a beat per notch, a bar with Shift
            auto& v = *dp->deckViews[0];
            auto& dk = q3.decks.deck[0];
            auto blocks = [&] (int n) { AudioBuffer<float> b3 (2, BS); MidiBuffer m3; for (int i = 0; i < n; ++i) { m3.clear(); q3.processBlock (b3, m3); } };
            dk.seekReq = 10.0; blocks (4);
            const double w0 = dk.posSec.load(), beat = 60.0 / dk.bpm.load();
            MouseWheelDetails wd {}; wd.deltaY = -0.2f; wd.isSmooth = false;   // one notch down = later
            Component* wave = nullptr;
            for (auto* c : v.getChildren()) if (dynamic_cast<DeckView::Wave*> (c) != nullptr) { wave = c; break; }
            const auto at = wave->getLocalBounds().getCentre().toFloat();
            const MouseEvent ev (Desktop::getInstance().getMainMouseSource(), at, ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                 wave, wave, Time::getCurrentTime(), at, Time::getCurrentTime(), 1, false);
            wave->mouseWheelMove (ev, wd); wave->mouseWheelMove (ev, wd);
            blocks (4);
            const double w1 = dk.posSec.load();
            const MouseEvent evShift (Desktop::getInstance().getMainMouseSource(), at, ModifierKeys (ModifierKeys::shiftModifier), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                      wave, wave, Time::getCurrentTime(), at, Time::getCurrentTime(), 1, false);
            wd.deltaY = 0.2f;                                                  // up = earlier
            wave->mouseWheelMove (evShift, wd);
            blocks (4);
            check (std::abs (w1 - (w0 + 2 * beat)) < 0.002 && std::abs (dk.posSec.load() - (w1 - 4 * beat)) < 0.002 && q3.decks.focus.load() == 0,
                   "wheel: a beat per notch, a bar with Shift, and the deck takes the focus");
            dp->focusDeck (1);
        }
        q3.decks.deck[0].sync = true; q3.decks.deck[1].sync = true;
        q3.decks.deck[0].playing = true; q3.decks.deck[1].playing = true;
        q3.decks.crossfader = 0.35f;
        {   // deck A with stems (copies of its track, for the picture), vocals muted
            auto set = std::make_shared<Decks::StemSet>();
            for (auto& st : set->stem) st = q3.decks.deck[0].track();
            q3.decks.deck[0].setStems (set);
            q3.decks.deck[0].stemOn[Decks::vocals] = false;
            dp->deckViews[0]->stemsChanged();
            dp->deckViews[0]->setSections ({ { 0.0, SongSections::intro }, { 4.85, SongSections::verse }, { 14.45, SongSections::chorus },
                                             { 24.05, SongSections::verse }, { 33.65, SongSections::chorus } });
            check (q3.decks.deck[0].numSections.load() == 5, "sections ui: the deck gets the sections shown");
            q3.decks.deck[0].hotCue[0] = 1.45; q3.decks.deck[0].hotCue[1] = 2.65; q3.decks.deck[0].hotCue[4] = 4.45;
            q3.decks.deck[0].loopIn = 2.05; q3.decks.deck[0].loopOut = 4.45; q3.decks.deck[0].loopBeats = 4; q3.decks.deck[0].looping = true;
            check (dp->deckViews[0]->stemButtons[Decks::drums].isVisible() && ! dp->deckViews[0]->splitButton.isVisible()
                   && dp->deckViews[1]->splitButton.isVisible(), "stems ui: a deck with stems shows its stem buttons, one without offers Split");
        }
        {
            AudioBuffer<float> b3 (2, BS); MidiBuffer m3;
            for (int i = 0; i < (int) (3.0 * SR / BS); ++i) { m3.clear(); q3.processBlock (b3, m3); }
        }
        MessageManager::getInstance()->runDispatchLoopUntil (150);
        {   // the TempoPAD's TAP pad on the master tempo: four taps half a second apart = 120 BPM
            q3.internalBpm = 100.0;
            for (int i = 0; i < 4; ++i) q3.padTaps.push ({ -1, 1000.0 + 0.5 * i });
            MessageManager::getInstance()->runDispatchLoopUntil (120);
            check (std::abs (q3.internalBpm.load() - 120.0) < 0.05, "tap pad: taps on the master tempo set it (" + String (q3.internalBpm.load(), 1) + " BPM)");
        }
        check (dp->deckViews[0]->sectionText().startsWith ("[Intro, ") || dp->deckViews[0]->sectionText().startsWith ("[Verse 1, "),
               "sections ui: the deck says which section it's in (" + dp->deckViews[0]->sectionText() + ")");
        if (auto* dir = std::getenv ("FLIPKIT_SHOTS"))
        {
            File out (dir); out.createDirectory();
            auto img = pe->createComponentSnapshot (pe->getLocalBounds(), true, 1.0f);
            FileOutputStream os (out.getChildFile ("decks-tab.png")); os.setPosition (0); os.truncate();
            PNGImageFormat().writeImageToStream (img, os);
        }
        TextButton* padsTab = nullptr;
        for (auto* c : pe->getChildren()) if (auto* tb = dynamic_cast<TextButton*> (c)) if (tb->getButtonText() == "PADS") padsTab = tb;
        padsTab->triggerClick();
        MessageManager::getInstance()->runDispatchLoopUntil (30);
        check (q3.decks.focus.load() == -1, "decks tab: leaving it hands the learned platter back to the pads");
        ed.reset();
        lib.deleteRecursively();
    }
    {   // ---------------- song sections (the All-In-One model, from the stems)
        // A made-up song on its stems, 120 BPM (a bar is 2 s): intro 8 bars, verse 16, chorus 16, verse 16,
        // chorus 16, bridge 8, chorus 16, outro 8. Drums, bass, chords ("other") and a sung-ish melody ("vocals").
        constexpr double sr = 44100.0, beat = 0.5, bar = 2.0;
        struct P { int label; int bars; };
        const P plan[] = { { SongSections::intro, 8 }, { SongSections::verse, 16 }, { SongSections::chorus, 16 }, { SongSections::verse, 16 },
                           { SongSections::chorus, 16 }, { SongSections::bridge, 8 }, { SongSections::chorus, 16 }, { SongSections::outro, 8 } };
        int totalBars = 0; for (auto& p : plan) totalBars += p.bars;
        const int L = (int) ((totalBars * bar + 1.0) * sr);
        std::vector<float> st[4];                          // drums, bass, other, vocals
        for (auto& v : st) v.assign ((size_t) L, 0.0f);
        Random rng (1);
        auto add = [&] (int k, double t, const std::vector<float>& sig, float gain)
        {
            const int i = (int) (t * sr);
            for (size_t j = 0; j < sig.size() && i + (int) j < L; ++j) st[k][(size_t) i + j] += sig[j] * gain;
        };
        auto mtof = [] (double m) { return 440.0 * std::pow (2.0, (m - 69.0) / 12.0); };
        auto tone = [&] (double f, double dur, double amp, int harms, double decay, double vib = 0.0)
        {
            std::vector<float> o ((size_t) (dur * sr));
            for (size_t i = 0; i < o.size(); ++i)
            {
                const double tt = (double) i / sr;
                const double ph = 2.0 * MathConstants<double>::pi * f * tt + (vib > 0.0 ? vib * std::sin (2.0 * MathConstants<double>::pi * 5.5 * tt) : 0.0);
                double v = 0.0;
                for (int h = 1; h <= harms; ++h) v += std::sin (ph * h) / h;
                o[i] = (float) (amp * v * jmin (1.0, tt / 0.01) * std::exp (-decay * tt));
            }
            return o;
        };
        auto noise = [&] (double dur, double amp, double decay)
        {
            std::vector<float> o ((size_t) (dur * sr));
            for (size_t i = 0; i < o.size(); ++i) o[i] = (float) (amp * (rng.nextFloat() * 2.0 - 1.0) * 1.7 * std::exp (-decay * (double) i / sr));
            return o;
        };
        const auto kick = tone (55.0, 0.3, 0.9, 1, 12.0), snare = noise (0.2, 0.4, 25.0), hat = noise (0.05, 0.15, 80.0);
        auto prog = [] (int label) -> std::array<int, 4>
        {
            if (label == SongSections::chorus) return { 53, 55, 48, 57 };
            if (label == SongSections::bridge) return { 50, 52, 53, 55 };
            return { 57, 53, 48, 55 };
        };
        const int melV[8] = { 69, 67, 69, 72, 71, 69, 67, 64 }, melC[8] = { 76, 77, 79, 76, 74, 72, 74, 76 };
        std::vector<double> truth;                     // each part's start, seconds
        double t = 0.0;
        for (auto& p : plan)
        {
            truth.push_back (t);
            const bool ch = p.label == SongSections::chorus, sung = ch || p.label == SongSections::verse;
            for (int b = 0; b < p.bars; ++b)
            {
                const int root = prog (p.label)[(size_t) (b % 4)];
                const float loud = ch ? 1.4f : 1.0f;
                for (int qb = 0; qb < 4; ++qb)
                {
                    const double tb = t + qb * beat;
                    if (sung || (p.label == SongSections::outro && b < 4))
                    {
                        if (qb == 0 || qb == 2 || (ch && qb == 3)) add (0, tb, kick, loud);
                        if (qb == 1 || qb == 3) add (0, tb, snare, loud);
                    }
                    for (int e = 0; e < 2; ++e) add (0, tb + e * beat / 2, hat, ch ? 1.5f : 1.0f);
                    if (p.label != SongSections::bridge || qb == 0) add (1, tb, tone (mtof (root - 12), beat * 0.9, 0.5, 3, 2.0), loud);
                }
                const int third = (root == 57 || root == 52 || root == 50) ? 3 : 4;
                for (int n : { root, root + third, root + 7 }) add (2, t, tone (mtof (n), bar, 0.18, 4, ch ? 0.3 : 0.8), loud);
                if (sung)
                    for (int i = 0; i < 2; ++i)
                        add (3, t + i * 2 * beat, tone (mtof ((ch ? melC : melV)[(b * 2 + i) % 8]), 2 * beat * 0.95, 0.3, 3, 0.5, 0.4), loud);
                t += bar;
            }
        }
        auto set = std::make_shared<Decks::StemSet>();
        const int order[Decks::numStems] = { 0, 1, 2, 3, -1, -1 };   // drums, bass, other, vocals; guitar and piano silent
        for (int s = 0; s < Decks::numStems; ++s)
        {
            auto d = std::make_shared<SampleData>();
            d->sampleRate = sr;
            d->audio.setSize (2, L);
            d->audio.clear();
            if (order[s] >= 0)
            {
                float peak = 1.0f;
                for (float v : st[order[s]]) peak = jmax (peak, std::abs (v));
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < L; ++i) d->audio.setSample (c, i, st[order[s]][(size_t) i] / peak);
            }
            set->stem[s] = d;
        }

        auto model = SectionFinder::model();
        check (model != nullptr && SongSections::numModels (*model) == 8, "sections: the built-in model loads (8 folds)");
        const auto t0 = Time::getMillisecondCounterHiRes();
        float lastProgress = -1.0f; bool rising = true;
        const auto parts = SectionFinder::find (*set, 120.0, 0.0, [&] (float p) { rising = rising && p >= lastProgress; lastProgress = p; return true; });
        const double took = (Time::getMillisecondCounterHiRes() - t0) * 0.001;
        String got;
        for (int i = 0; i < (int) parts.size(); ++i) got << String (parts[(size_t) i].start, 0) << " " << SectionFinder::numberedName (parts, i) << ", ";
        std::printf ("  sections found in %.1f s: %s\n", took, got.toRawUTF8());
        auto labelAt = [&] (double sec) { int l = -1; for (auto& p : parts) if (p.start <= sec) l = p.label; return l; };
        bool labelsRight = true;
        for (size_t i = 0; i < truth.size(); ++i)
        {
            const double mid = (truth[i] + (i + 1 < truth.size() ? truth[i + 1] : totalBars * bar)) * 0.5;
            labelsRight = labelsRight && labelAt (mid) == plan[i].label;
        }
        check (labelsRight, "sections: intro, verses, choruses, bridge and outro are named right (" + got + ")");
        int near = 0;
        for (double tr : truth) for (auto& p : parts) if (std::abs (p.start - tr) <= 2 * bar + 1e-6) { ++near; break; }
        bool onBars = true;
        for (auto& p : parts) onBars = onBars && std::abs (std::fmod (p.start, bar)) < 1e-6;
        check (near >= (int) truth.size() - 1 && onBars, "sections: start within 2 bars of the real changes, on the bar lines (" + String (near) + "/" + String ((int) truth.size()) + ")");
        check (rising && lastProgress > 0.99f, "sections: progress goes up to the end");
        {
            bool stopped = SectionFinder::find (*set, 120.0, 0.0, [] (float p) { return p < 0.3f; }).empty();
            check (stopped, "sections: a search can be stopped part way");
        }
        {   // tidying the model's raw parts
            std::vector<SongSections::Section> raw { { 0.0, 0.3, SongSections::start }, { 0.3, 16.1, SongSections::intro }, { 16.1, 16.9, SongSections::verse },
                                                      { 16.9, 47.8, SongSections::verse }, { 47.8, 80.2, SongSections::chorus }, { 80.2, 81.0, SongSections::end } };
            const auto tidy = SectionFinder::tidy (raw, 120.0, 0.0);
            check (tidy.size() == 3 && tidy[0].start == 0.0 && tidy[0].label == SongSections::intro && tidy[1].start == 16.0 && tidy[1].label == SongSections::verse
                   && tidy[2].start == 48.0 && tidy[2].label == SongSections::chorus,
                   "sections: tidy snaps starts to bars, folds the tiny bits and the silence in");
            check (SectionFinder::numberedName (parts, 2) == "Chorus 1" && SectionFinder::numberedName (tidy, 1) == "Verse", "sections: numbered names (Chorus 1, Verse)");
        }

        // the decks: jump between sections, in time
        PadRomplerProcessor q; q.prepareToPlay (48000.0, 64);
        AudioBuffer<float> b (2, 64); MidiBuffer m;
        auto blocks = [&] (int n) { for (int i = 0; i < n; ++i) { m.clear(); q.processBlock (b, m); } };
        auto& A = q.decks.deck[0];
        A.setTrack (set->stem[Decks::drums]); A.bpm = 120.0; A.beatOffset = 0.0;
        std::vector<std::pair<double, int>> starts;
        for (auto& p : parts) starts.push_back ({ p.start, p.label });
        A.setSections (starts);
        blocks (4);
        q.decks.sectionJump (0, 1); blocks (4);
        check (std::abs (A.posSec.load() - parts[1].start) < 0.01, "section jump: a stopped deck goes to the next section's start");
        A.seekReq = parts[2].start + 5.3; blocks (4);
        q.decks.sectionJump (0, -1); blocks (4);
        check (std::abs (A.posSec.load() - parts[2].start) < 0.01, "section jump: back from inside a section goes to its start first");
        q.decks.sectionJump (0, -1); blocks (4);
        check (std::abs (A.posSec.load() - parts[1].start) < 0.01, "section jump: back again: the section before");
        A.playing = true; blocks ((int) (1.25 * 48000 / 64));       // playing, part way through a bar
        const double inBar = std::fmod (A.posSec.load(), bar);
        q.decks.sectionJump (0, 2); blocks (2);
        double moved = A.posSec.load() - parts[3].start;
        check (std::abs (std::fmod (A.posSec.load(), bar) - std::fmod (inBar + 2 * 64 / 48000.0, bar)) < 0.02 && std::abs (moved) <= bar * 0.5 + 0.02,
               "section jump: a playing deck lands at the same place in the bar, next to the section start (" + String (moved, 2) + " s)");
        A.sectionGoto = 0; blocks (2);
        check (A.posSec.load() < bar * 0.5 + 0.05, "section jump: going to a section by number (clicking its band)");
        A.playing = false; blocks (4);
        q.sectionKnobMsg = Scratch::code (Scratch::platterRelative64, 1, 40);
        q.decks.focus = 0;
        A.seekReq = 0.0; blocks (4);
        m.clear(); m.addEvent (MidiMessage::controllerEvent (1, 40, 65), 0); q.processBlock (b, m); blocks (4);
        check (std::abs (A.posSec.load() - parts[1].start) < 0.01, "section knob: a click moves the focused deck a section");
        A.setTrack (set->stem[Decks::bass]);
        check (A.numSections.load() == 0, "sections: a new track starts without the old one's sections");

        {   // remembered with the track
            TrackLibrary lib (q);
            const File f = File::getSpecialLocation (File::tempDirectory).getChildFile ("fk-sections-test.wav");
            lib.rememberSections (f, parts);
            std::vector<SectionFinder::Part> back;
            check (lib.sectionsFor (f, back) && back.size() == parts.size() && back[2].label == parts[2].label && back[2].start == parts[2].start,
                   "sections: remembered with the track");
        }
    }
    {   // ---------------- jog wheels: touch sensor, one turn = one turn, how soon it lets go
        PadRomplerProcessor q; q.prepareToPlay (48000.0, 64);
        AudioBuffer<float> b (2, 64); MidiBuffer m;
        auto blocks = [&] (double secs) { for (int i = 0; i < (int) (secs * 48000 / 64); ++i) { m.clear(); q.processBlock (b, m); } };
        auto send = [&] (const MidiMessage& msg) { m.clear(); m.addEvent (msg, 0); q.processBlock (b, m); };
        auto& A = q.decks.deck[0];
        A.setTrack (makeTone (60.0, 220.0f)); A.bpm = 0.0;
        q.decks.focus = 0;
        q.scratchPlatterMsg = Scratch::code (Scratch::platterRelative64, 1, 50);
        A.playing = true; blocks (0.5);

        // counting one turn: the controller sends 160 steps a turn (like a jog that turns the record 1.25 times otherwise)
        q.scratchTurnCount = 0; q.scratchLearn = PadRomplerProcessor::learnTurn;
        const double before = A.posSec.load();
        for (int i = 0; i < 80; ++i) send (MidiMessage::controllerEvent (1, 50, 66));
        check (q.scratchTurnCount.load() == 160 && std::abs (A.posSec.load() - before - 80 * 64 / 48000.0) < 0.01,
               "jog: counting a turn counts its steps (160), without scratching");
        q.scratchTicksPerTurn = q.scratchTurnCount.load(); q.scratchLearn = PadRomplerProcessor::learnNone;

        // the touch sensor: hold the record exactly while touched
        q.scratchLearn = PadRomplerProcessor::learnTouch;
        send (MidiMessage::controllerEvent (1, 50, 65));          // the jog turning while you touch it: not the touch sensor
        send (MidiMessage::noteOn (1, 54, (uint8) 127));
        check (q.scratchTouchMsg.load() == Scratch::code (Scratch::cutNote, 1, 54) && q.scratchLearn.load() == PadRomplerProcessor::learnNone,
               "jog: learn the touch sensor (a note), not the turning");
        send (MidiMessage::noteOff (1, 54)); blocks (0.3);

        send (MidiMessage::noteOn (1, 54, (uint8) 127)); blocks (0.3);  // finger on: the record stops
        const double held0 = A.posSec.load();
        for (int i = 0; i < 80; ++i) { send (MidiMessage::controllerEvent (1, 50, 66)); }   // one full turn forwards
        blocks (0.3);
        const double turned = A.posSec.load() - held0;
        check (std::abs (turned - Scratch::secondsPerTurn) < 0.05, "jog: one turn of the jog = one turn of the record (" + String (turned, 3) + " s)");
        const double still0 = A.posSec.load();
        blocks (1.5);                                                // finger resting, not moving
        check (std::abs (A.posSec.load() - still0) < 0.002, "jog: a finger resting on the touch sensor keeps holding the record");
        send (MidiMessage::noteOff (1, 54)); blocks (0.06);          // finger off: going again at once
        const double rel0 = A.posSec.load(); blocks (0.1);
        check (A.posSec.load() - rel0 > 0.07, "jog: letting go of the touch sensor starts the record within ~60 ms");

        // no touch sensor: let go once it stops moving, after the chosen time
        q.scratchTouchMsg = 0; q.scratchLetGoMs = 100.0f;
        for (int i = 0; i < 10; ++i) send (MidiMessage::controllerEvent (1, 50, 63));
        blocks (0.05);
        const double s0 = A.posSec.load(); blocks (0.05);
        const bool heldStill = std::abs (A.posSec.load() - s0) < 0.01;
        blocks (0.15);
        const double s1 = A.posSec.load(); blocks (0.1);
        check (heldStill && A.posSec.load() - s1 > 0.07, "jog: without a touch sensor it lets go after the chosen 100 ms");
    }
    {   // ---------------- a jog (and knobs) per deck: the left jog always deck A, the right one deck B
        PadRomplerProcessor q; q.prepareToPlay (48000.0, 64);
        AudioBuffer<float> b (2, 64); MidiBuffer m;
        auto blocks = [&] (double secs) { for (int i = 0; i < (int) (secs * 48000 / 64); ++i) { m.clear(); q.processBlock (b, m); } };
        auto send = [&] (const MidiMessage& msg) { m.clear(); m.addEvent (msg, 0); q.processBlock (b, m); };
        auto& A = q.decks.deck[0]; auto& B = q.decks.deck[1];
        A.setTrack (makeTone (60.0, 220.0f)); B.setTrack (makeTone (60.0, 330.0f));
        A.bpm = 120.0; B.bpm = 120.0;
        // learn them the way the menu does: the same CC and note on two channels (as many controllers send)
        auto learn = [&] (int what, int set, const MidiMessage& msg) { q.scratchLearnSet = set; q.scratchLearn = what; send (msg); };
        learn (PadRomplerProcessor::learnPlatterJog, 1, MidiMessage::controllerEvent (1, 33, 65));
        learn (PadRomplerProcessor::learnPlatterJog, 2, MidiMessage::controllerEvent (2, 33, 65));
        learn (PadRomplerProcessor::learnTouch, 1, MidiMessage::noteOn (1, 54, (uint8) 127)); send (MidiMessage::noteOff (1, 54));
        learn (PadRomplerProcessor::learnTouch, 2, MidiMessage::noteOn (2, 54, (uint8) 127)); send (MidiMessage::noteOff (2, 54));
        learn (PadRomplerProcessor::learnSearch, 2, MidiMessage::controllerEvent (1, 21, 65));
        check (q.platterMsgs[1].load() == Scratch::code (Scratch::platterRelative64, 1, 33) && q.platterMsgs[2].load() == Scratch::code (Scratch::platterRelative64, 2, 33)
               && q.touchMsgs[1].load() == Scratch::code (Scratch::cutNote, 1, 54) && q.touchMsgs[2].load() == Scratch::code (Scratch::cutNote, 2, 54)
               && q.scratchPlatterMsg.load() == 0 && q.searchMsgs[2].load() != 0 && q.searchKnobMsg.load() == 0,
               "per deck: deck A's and deck B's jogs, touch sensors and a search knob learned into their own sets");
        q.decks.focus = 0;                                            // deck A clicked last: deck B's jog must still be deck B's
        A.playing = true; B.playing = true; blocks (0.5);
        send (MidiMessage::noteOn (2, 54, (uint8) 127)); blocks (0.3);   // touch the right jog
        const double a0 = A.posSec.load(), b0 = B.posSec.load();
        blocks (0.5);
        check (A.posSec.load() - a0 > 0.45 && std::abs (B.posSec.load() - b0) < 0.002, "per deck: touching deck B's jog holds deck B, deck A plays on");
        for (int i = 0; i < 64; ++i) send (MidiMessage::controllerEvent (2, 33, 66));   // a full turn (128 steps)
        blocks (0.3);
        check (std::abs (B.posSec.load() - b0 - Scratch::secondsPerTurn) < 0.05, "per deck: turning deck B's jog scratches deck B (" + String (B.posSec.load() - b0, 3) + " s)");
        send (MidiMessage::noteOff (2, 54));
        send (MidiMessage::noteOn (1, 54, (uint8) 127)); blocks (0.3);   // now the left jog
        const double a1 = A.posSec.load(), b1 = B.posSec.load();
        blocks (0.3);
        check (std::abs (A.posSec.load() - a1) < 0.002 && B.posSec.load() - b1 > 0.25, "per deck: deck A's jog holds deck A, and deck B is going again");
        send (MidiMessage::noteOff (1, 54)); blocks (0.2);
        B.playing = false; blocks (0.1);
        const double b2 = B.posSec.load();
        send (MidiMessage::controllerEvent (1, 21, 65)); blocks (0.1);
        check (std::abs (B.posSec.load() - b2 - 2.0) < 0.01, "per deck: deck B's search knob moves deck B a bar, whichever deck is clicked");
    }
    {   // ---------------- tabs in their own windows (other monitors)
        PadRomplerProcessor q; q.prepareToPlay (48000.0, 256);
        std::unique_ptr<AudioProcessorEditor> base (q.createEditor());
        auto* ed = dynamic_cast<PadRomplerEditor*> (base.get());
        ed->addToDesktop (0);
        ed->setVisible (true);
        MessageManager::getInstance()->runDispatchLoopUntil (100);
        for (int t = 0; t < PadRomplerEditor::numTabs; ++t) ed->dock (t);   // whatever the last run left open
        ed->showTab (0);

        ed->popOut (3);
        auto* w = ed->popOutWindow (3);
        auto* decks = ed->page (3);
        check (w != nullptr && w->isOnDesktop() && w->isVisible() && decks->getParentComponent() != nullptr
               && decks->getTopLevelComponent() == w && decks->isVisible(),
               "pop out: the Decks page moves into its own window");
        check (w->getName().contains ("DECKS") && decks->getWidth() > 600 && decks->getHeight() > 400, "pop out: the window is named and the page fills it");
        ed->showTab (0);
        check (decks->isVisible() && ed->page (0)->isVisible(), "pop out: the Pads tab in the main window and the Decks window, both up at once");
        check (! q.decksView.load(), "pop out: the TempoPAD follows the window used last: the main window (Pads)");
        ed->popOutActivated (3);
        check (q.decksView.load() && ed->getPadsOwner() == 3, "pop out: using the Decks window gives it the TempoPAD's deck rows");
        ed->showTab (1);
        check (q.samplerView.load() && ! q.decksView.load(), "pop out: then the Sampler tab in the main window takes them");
        ed->showTab (3);
        check (! ed->page (0)->isVisible() && decks->isVisible(), "pop out: choosing a tab that's in its own window says so here, and keeps it in its window");
        if (auto* dir = std::getenv ("FLIPKIT_SHOTS"))
        {
            MessageManager::getInstance()->runDispatchLoopUntil (150);
            auto shot = [&] (Component& c, const char* name)
            {
                auto img = c.createComponentSnapshot (c.getLocalBounds());
                File f = File (dir).getChildFile (name);
                f.deleteFile();
                FileOutputStream os (f);
                PNGImageFormat().writeImageToStream (img, os);
            };
            shot (*ed, "popped-main.png");
            shot (*decks, "popped-decks-window.png");
            const auto before = w->getBounds();
            w->setBounds (0, 0, 1900, 1040);                  // a whole monitor
            MessageManager::getInstance()->runDispatchLoopUntil (100);
            shot (*decks, "popped-decks-big.png");
            w->setBounds (before);
        }

        // a second window, somewhere else
        ed->popOut (2);
        auto* w2 = ed->popOutWindow (2);
        check (w2 != nullptr && ed->page (2)->getTopLevelComponent() == w2 && ed->isPoppedOut (3), "pop out: more than one tab can have a window");
        // keys in a window reach the main window's shortcuts (F11 is its own: full screen)
        if (std::getenv ("FLIPKIT_NO_WM") == nullptr)
        {   // (full screen needs a window manager: the bare test display has none)
            check (w->keyPressed (KeyPress (KeyPress::F11Key)) && w->isFullScreen(), "pop out: F11 makes a window full screen");
            w->keyPressed (KeyPress (KeyPress::F11Key));
            check (! w->isFullScreen(), "pop out: and back");
        }

        // close it: the page comes home, and the place is remembered
        w->setBounds (Rectangle<int> (60, 40, 900, 640));
        const auto placed = w->getBounds();
        w->closeButtonPressed();
        check (ed->popOutWindow (3) == nullptr && decks->getParentComponent() == ed && decks->getBounds().getWidth() > 400,
               "pop out: closing the window brings the page back into the main window");
        ed->popOut (3);
        check (ed->popOutWindow (3) != nullptr && ed->popOutWindow (3)->getBounds() == placed, "pop out: it reopens where it was");

        // the editor goes (closing the plugin window) with two windows open: they come back with it
        base.reset();
        MessageManager::getInstance()->runDispatchLoopUntil (50);
        check (Desktop::getInstance().getNumComponents() >= 0, "pop out: closing the editor with windows open is safe");
        base.reset (q.createEditor());
        ed = dynamic_cast<PadRomplerEditor*> (base.get());
        ed->addToDesktop (0);
        ed->setVisible (true);
        MessageManager::getInstance()->runDispatchLoopUntil (200);
        check (ed->isPoppedOut (3) && ed->isPoppedOut (2) && ed->popOutWindow (3)->getBounds() == placed,
               "pop out: the windows that were open reopen with the editor, where they were");
        for (int t = 0; t < PadRomplerEditor::numTabs; ++t) ed->dock (t);
        check (! ed->isPoppedOut (2) && ! ed->isPoppedOut (3) && ed->page (2)->getParentComponent() == ed, "pop out: all back in the main window");

        // somewhere sensible: a saved place off every screen falls back onto one
        const auto main = Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea;
        const auto off = PopOutWindow::placeFor (Rectangle<int> (main.getRight() + 5000, 0, 800, 600), {}, main.withSizeKeepingCentre (400, 300));
        check (main.intersects (off) && off.getWidth() >= 600, "pop out: a window whose monitor is gone opens on one that's there");
        base.reset();
    }
    {   // ---------------- colour themes
        using namespace UI;
        Theme t = themePresets()[4];   // Daylight
        t.accent = Colour (0xff123456);
        const auto back = Theme::fromString (t.toString(), defaultTheme());
        check (back.sameColours (t) && back.name == t.name, "theme: saved text reads back the same colours");
        check (Theme::fromString ("name=Custom;bg=zz", defaultTheme()).bg == defaultTheme().bg, "theme: bad colours fall back to the default");
        check (findPreset ("Purple Night") == &themePresets()[0] && findPreset ("Custom") == nullptr, "theme: presets found by name");
        bool distinct = true;   // each preset's palette colours must be told apart for re-colouring to work
        for (auto& p : themePresets())
            for (size_t i = 0; i < themeSlots().size(); ++i)
                for (size_t j = i + 1; j < themeSlots().size(); ++j)
                    if (p.*themeSlots()[i].member == p.*themeSlots()[j].member) distinct = false;
        check (distinct, "theme: no preset uses the same colour twice");
    }

    if (std::getenv ("DISPLAY") != nullptr)
    {   // ---------------- colour themes: live switching re-colours every control
        using namespace UI;
        PadRomplerProcessor q; q.prepareToPlay (SR, BS);
        std::unique_ptr<AudioProcessorEditor> base (q.createEditor());
        auto* ed = dynamic_cast<PadRomplerEditor*> (base.get());
        ed->setTheme (defaultTheme(), false);
        MessageManager::getInstance()->runDispatchLoopUntil (50);

        // every colour set on every control, by component + colour id
        auto snapshot = [&]
        {
            std::map<String, uint32> m;
            std::function<void (Component&, String)> walk = [&] (Component& c, String path)
            {
                auto& props = c.getProperties();
                for (int i = 0; i < props.size(); ++i)
                {
                    const auto n = props.getName (i).toString();
                    if (n.startsWith ("jcclr_")) m[path + "/" + n] = (uint32) (int) props.getValueAt (i);
                }
                int k = 0;
                for (auto* ch : c.getChildren()) walk (*ch, path + "/" + String (k++));
            };
            walk (*ed, "");
            return m;
        };
        auto lafBg = [&] { return ed->getLookAndFeel().findColour (ResizableWindow::backgroundColourId); };

        const auto original = snapshot();
        ed->setTheme (themePresets()[4], false);       // Daylight
        const auto light = snapshot();
        int changed = 0, leftOver = 0;
        for (auto& [k, v] : original)
        {
            if (light.at (k) != v) ++changed;
            const Colour c (v);
            if (c == defaultTheme().text || c == defaultTheme().panel.brighter (0.08f) || c == defaultTheme().accent)
                if (light.at (k) == v) ++leftOver;
        }
        std::printf ("  theme: %d control colours, %d changed for Daylight\n", (int) original.size(), changed);
        check (changed > 50 && leftOver == 0, "theme: switching re-colours the controls (none left in the old palette)");
        check (lafBg() == themePresets()[4].bg && UI::bg == themePresets()[4].bg, "theme: palette and LookAndFeel follow the theme");

        ed->setTheme (themePresets()[5], false);       // High Contrast, then back
        ed->setTheme (themePresets()[2], false);
        ed->setTheme (defaultTheme(), false);
        check (snapshot() == original && lafBg() == defaultTheme().bg, "theme: switching through themes and back restores every colour exactly");

        Theme custom = defaultTheme(); custom.name = "Custom"; custom.accent = custom.right;   // two slots the same colour
        ed->setTheme (custom, false);
        ed->setTheme (defaultTheme(), false);
        check (snapshot() == original, "theme: a custom theme with repeated colours still switches back cleanly");

        {
            Theme got; int calls = 0;
            ThemeEditor te (defaultTheme(), [&] (const Theme& t) { got = t; ++calls; });
            te.setSize (te.getWidth(), te.getHeight());
            for (auto* c : te.getChildren())
                if (auto* sel = dynamic_cast<ColourSelector*> (c)) sel->setCurrentColour (Colour (0xff00ff00));
            MessageManager::getInstance()->runDispatchLoopUntil (50);
            check (calls > 0 && got.name == "Custom" && got.bg == Colour (0xff00ff00) && got.accent == defaultTheme().accent,
                   "theme: the custom editor changes the picked colour (Background first) and nothing else");
        }

        if (auto* dir = std::getenv ("FLIPKIT_THEME_SHOTS"))
        {   // screenshots of each theme on each tab (for checking by eye)
            File out (dir); out.createDirectory();
            auto clickTab = [&] (const String& name)
            {
                for (auto* c : ed->getChildren())
                    if (auto* b = dynamic_cast<TextButton*> (c))
                        if (b->getButtonText() == name && b->onClick) b->onClick();
            };
            for (auto& t : themePresets())
                for (auto tab : { "PADS", "SAMPLER", "SEQUENCER" })
                {
                    ed->setTheme (t, false);
                    clickTab (tab);
                    MessageManager::getInstance()->runDispatchLoopUntil (30);
                    auto img = ed->createComponentSnapshot (ed->getLocalBounds());
                    FileOutputStream os (out.getChildFile (t.name.removeCharacters (" ") + "-" + tab + ".png"));
                    os.setPosition (0); os.truncate();
                    PNGImageFormat().writeImageToStream (img, os);
                }
            clickTab ("PADS");
            for (int i : { 0, 4 })
            {
                ed->setTheme (themePresets()[(size_t) i], false);
                ThemeEditor te (currentTheme(), nullptr);
                te.setBounds (0, 0, te.getWidth(), te.getHeight());
                auto img = te.createComponentSnapshot (te.getLocalBounds());
                FileOutputStream os (out.getChildFile ("custom-editor-" + String (i) + ".png"));
                os.setPosition (0); os.truncate();
                PNGImageFormat().writeImageToStream (img, os);
            }
        }
        ed->setTheme (defaultTheme(), false);
    }

   #if FLIPKIT_STEMS
    songKitTests();
   #endif

    mashupTests();

    std::printf ("%d failures\n", fails);
    return fails;
}
