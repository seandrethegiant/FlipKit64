#include "Decks.h"
#include "PluginProcessor.h"
#include <complex>

using namespace juce;

namespace Decks
{
// ------------------------------------------------------------------------------- deck (editor side)

void Deck::move (double seconds)
{
    auto cur = uiMove.load();
    while (! uiMove.compare_exchange_weak (cur, cur + seconds)) {}
}

void Deck::setStems (StemsPtr s)
{
    if (heldStems != nullptr) retiredStems.push_back (heldStems);
    heldStems = s;
    std::atomic_store (&sharedStems, s);
    stemLoads.fetch_add (1);
}

void Deck::setTrack (SamplePtr s)
{
    setStems (nullptr);                                  // first, so the old stems never play under the new track
    looping = false; loopBeats = 0;                      // and no loop from the old one
    searchBeats = 0; sectionJumps = 0; sectionGoto = -1;
    numSections = 0;
    if (held != nullptr) retired.push_back (held);
    held = s;
    std::atomic_store (&shared, std::shared_ptr<const SampleData> (s));
    playing = false;
    loads.fetch_add (1);
}

void Engine::collectGarbage()
{
    for (auto& d : deck)
    {
        d.retired.erase (std::remove_if (d.retired.begin(), d.retired.end(),
                                         [] (const SamplePtr& s) { return s.use_count() == 1; }), d.retired.end());
        d.retiredStems.erase (std::remove_if (d.retiredStems.begin(), d.retiredStems.end(),
                                              [] (const StemsPtr& s) { return s.use_count() == 1; }), d.retiredStems.end());
    }
}

bool Engine::anyLive() const
{
    for (auto& d : deck) if (d.live.load()) return true;
    return false;
}

void Engine::prepare (double rate)
{
    hostRate = rate;
    auto coef = [rate] (double ms) { return (float) (1.0 - std::exp (-1.0 / (ms * 0.001 * rate))); };
    startCoef = coef (startMs);
    brakeCoef = coef (brakeMs);
    handCoef = coef (6.0);
    cutCoef = coef (0.7);
    dcR = (float) (1.0 - MathConstants<double>::twoPi * 8.0 / rate);
    for (auto& d : deck)
    {
        d.pool.prepare (rate, numStems);
        for (auto& c : d.cursors) c = {};
        d.mode = Deck::tape;
    }
}

// ------------------------------------------------------------------------------- hot cues and loops

double Engine::snapped (const Deck& d, double t) const
{
    return quantize.load() ? Grid::nearestBeat (t, d.bpm.load(), d.beatOffset.load()) : t;
}

void Deck::setSections (const std::vector<std::pair<double, int>>& parts)
{
    numSections = 0;
    const int n = jmin ((int) parts.size(), maxSections);
    for (int i = 0; i < n; ++i) { sectionStart[i] = parts[(size_t) i].first; sectionLabel[i] = parts[(size_t) i].second; }
    numSections = n;
}

int Deck::sectionAt (double t) const
{
    int found = -1;
    for (int i = 0, n = numSections.load(); i < n; ++i)
        if (sectionStart[i].load() <= t + 1e-3) found = i;
    return found;
}

void Engine::sectionJump (int i, int n)
{
    if (isPositiveAndBelow (i, numDecks) && n != 0) deck[i].sectionJumps.fetch_add (n);
}

void Engine::search (int i, int beats)
{
    if (isPositiveAndBelow (i, numDecks) && beats != 0) deck[i].searchBeats.fetch_add (beats);
}

void Engine::hotCue (int i, int c)
{
    if (! isPositiveAndBelow (i, numDecks) || ! isPositiveAndBelow (c, Deck::numHotCues)) return;
    auto& d = deck[i];
    if (! d.live.load()) return;
    if (d.hotCue[c].load() < 0.0) { d.hotCue[c] = jmax (0.0, snapped (d, d.posSec.load())); return; }
    d.seekReq = d.hotCue[c].load();
    d.playing = true;
}

void Engine::clearHotCue (int i, int c)
{
    if (isPositiveAndBelow (i, numDecks) && isPositiveAndBelow (c, Deck::numHotCues)) deck[i].hotCue[c] = -1.0;
}

void Engine::exitLoop (int i)
{
    if (! isPositiveAndBelow (i, numDecks)) return;
    deck[i].looping = false;
    deck[i].loopBeats = 0;
}

void Engine::loop (int i, int beats)
{
    if (! isPositiveAndBelow (i, numDecks) || beats <= 0) return;
    auto& d = deck[i];
    const double bpm = d.bpm.load();
    if (! d.live.load() || bpm < 20.0) return;
    if (d.looping.load() && d.loopBeats.load() == beats) { exitLoop (i); return; }   // the same size again: off
    const double len = beats * Grid::beatLen (bpm);
    const double in = d.looping.load() ? d.loopIn.load()                              // another size: same start
                                       : jmax (0.0, snapped (d, d.posSec.load()));
    d.loopIn = in;
    d.loopOut = in + len;
    d.loopBeats = beats;
    d.looping = true;
}

// ------------------------------------------------------------------------------- audio

static inline float hermite (const float* d, int n, double pos)
{
    const int i = jlimit (0, n - 1, (int) pos);
    const float t = (float) (pos - i);
    const float xm1 = d[jmax (i - 1, 0)], x0 = d[i], x1 = d[jmin (i + 1, n - 1)], x2 = d[jmin (i + 2, n - 1)];
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

void Engine::render (float* L, float* R, int n, bool running, double masterBeat0, double masterBpm,
                     const double* midiMove, const bool* midiHand, float cutTarget)
{
    const double bps = jmax (1.0, masterBpm) / 60.0 / hostRate;
    const double beat0 = running ? masterBeat0 : freeBeat;
    freeBeat = beat0 + bps * n;
    const auto [gA, gB] = crossfade (crossfader.load(), scratchCurve.load());
    const int f = focus.load();
    for (int i = 0; i < numDecks; ++i)
        renderDeck (deck[i], i, L, R, n, beat0, bps, masterBpm,
                    midiMove != nullptr ? midiMove[i] : 0.0, midiHand != nullptr && midiHand[i], f == i ? cutTarget : 1.0f, i == 0 ? gA : gB);
}

void Engine::renderDeck (Deck& d, int, float* L, float* R, int n, double beat0, double bps,
                         double masterBpm, double move, bool midiHand, float cutTarget, float xGain)
{
    // a new track: put it on at its cue
    const int loads = d.loads.load();
    if (loads != d.seenLoads)
    {
        d.seenLoads = loads;
        d.cur = std::atomic_load (&d.shared);
        d.rate = 0.0; d.mode = Deck::tape; d.handNow = false;
        for (auto& c : d.cursors) c = {};
        d.pos = d.cur != nullptr ? jlimit (0.0, (double) jmax (0, d.cur->audio.getNumSamples() - 1), d.cue.load() * d.cur->sampleRate) : 0.0;
        d.posRate = d.cur != nullptr ? d.cur->sampleRate : 0.0;
        for (int c = 0; c < 2; ++c) d.dcX[c] = d.dcY[c] = d.ic1[c] = d.ic2[c] = 0.0f;
    }
    if (d.cur == nullptr || d.cur->audio.getNumSamples() < 4) { d.live = false; d.level = 0.0f; d.uiMove = 0.0; d.stemsLive = false; return; }
    d.live = true;

    // stems on (or off): the deck plays them instead of the track, from the same moment
    bool stemsChanged = false;
    if (const int sl2 = d.stemLoads.load(); sl2 != d.seenStemLoads)
    {
        d.seenStemLoads = sl2;
        d.curStems = std::atomic_load (&d.sharedStems);
        if (d.curStems != nullptr)
            for (auto& s : d.curStems->stem) if (s == nullptr || s->audio.getNumSamples() < 4) { d.curStems = nullptr; break; }
        stemsChanged = true;
    }
    const bool useStems = d.curStems != nullptr;
    d.stemsLive = useStems;

    // the sources: the track, or the six stems (each with its own gain)
    const int nsrc = useStems ? numStems : 1;
    const float* srcL[numStems] {};
    const float* srcR[numStems] {};
    int len = std::numeric_limits<int>::max();
    for (int s = 0; s < nsrc; ++s)
    {
        const auto& a = useStems ? d.curStems->stem[s]->audio : d.cur->audio;
        srcL[s] = a.getReadPointer (0);
        srcR[s] = a.getReadPointer (1);
        len = jmin (len, a.getNumSamples());
    }
    const double srcRate = useStems ? d.curStems->stem[0]->sampleRate : d.cur->sampleRate;
    const double rr = srcRate / hostRate;
    const double last = len - 1.0;
    if (stemsChanged) for (auto& c : d.cursors) c = {};   // the stretchers start again on the new sources
    if (d.posRate != srcRate)
    {   // the stems may be at another sample rate than the track: same time, other frames
        if (d.posRate > 0.0)
        {
            const double k = srcRate / d.posRate;
            d.pos *= k; d.h1 *= k; d.h2 *= k; d.target *= k; d.rate *= k;
        }
        d.posRate = srcRate;
    }
    d.pos = jlimit (0.0, last, d.pos);
    // stem gains: a mute fades over a few ms (no click), right at the output
    const float stemCoefStep = 1.0f - (float) std::exp (-(double) sub / (0.004 * hostRate));
    if (stemsChanged)
        for (int s = 0; s < numStems; ++s) d.stemGain[s] = useStems ? d.stemTarget (s) : 1.0f;

    bool restart = false;
    double seek = d.seekReq.exchange (-1.0);
    if (const int beats = d.searchBeats.exchange (0); beats != 0)
    {   // search knob / wheel: whole beats from where it is (or from a jump asked for in this block), so the beat stays in phase
        const double tb = d.bpm.load();
        const double from = seek >= 0.0 ? seek : d.pos / srcRate;
        seek = jlimit (0.0, last / srcRate, from + beats * (tb >= 20.0 ? Grid::beatLen (tb) : searchSecondsPerBeatNoTempo));
    }
    {   // sections: to the start of one, at the same place in the bar while playing (so it lands in time)
        const int jumps = d.sectionJumps.exchange (0), go = d.sectionGoto.exchange (-1), ns = d.numSections.load();
        if ((jumps != 0 || go >= 0) && ns > 0)
        {
            const double now = seek >= 0.0 ? seek : d.pos / srcRate;
            const double tb = d.bpm.load(), bar = tb >= 20.0 ? Grid::beatsPerBar * Grid::beatLen (tb) : 0.0;
            int target = go;
            if (go < 0)
            {
                const int cur = jmax (0, d.sectionAt (now));
                const bool intoIt = now - d.sectionStart[cur].load() > jmax (1.0, bar);   // back: this one's start first
                target = jumps > 0 ? cur + jumps : cur + jumps + (intoIt ? 1 : 0);
            }
            target = jlimit (0, ns - 1, target);
            double t = d.sectionStart[target].load();
            if (d.playing.load() && bar > 0.0)
            {
                const double off = d.beatOffset.load();
                auto inBar = [&] (double x) { double p = std::fmod (x - off, bar); return p < 0.0 ? p + bar : p; };
                double shift = inBar (now) - inBar (t);
                if (shift < -0.5 * bar) shift += bar; else if (shift > 0.5 * bar) shift -= bar;   // the in-time spot nearest the section start
                t += shift;
            }
            seek = jlimit (0.0, last / srcRate, t);
        }
    }
    if (seek >= 0.0)
    {
        d.pos = jlimit (0.0, last, seek * srcRate);
        for (auto& c : d.cursors) c = {};                                  // the stretcher starts again from here (else it would carry on from before)
        restart = true;
        if (d.handNow) d.target = d.h1 = d.h2 = d.pos;
    }
    bool playing = d.playing.load();
    const bool sync = d.sync.load(), keylock = d.keylock.load();
    // starting, or turning Sync on: line the bars up (downbeat on downbeat). After a jump or a scratch: just the beats,
    // so a beat jump or a hand-made offset is kept.
    if ((playing && ! d.wasPlaying) || (sync && ! d.wasSync)) { d.alignPending = true; d.alignBars = true; }
    else if (restart && sync) d.alignPending = true;
    d.wasPlaying = playing; d.wasSync = sync;

    const double tb = d.bpm.load();
    const bool canSync = sync && tb >= 20.0 && masterBpm >= 20.0;
    const double ratio = jlimit (1.0 / maxTempo, maxTempo, canSync ? masterBpm / tb : 1.0 + d.pitch.load());
    const double speed = rr * ratio;
    const double transpose = rr * std::pow (2.0, d.key.load() / 12.0);
    const double offset = d.beatOffset.load();
    if (const double g = offset * 1000.0 + tb; g != d.gridSeen)
    {
        if (d.gridSeen >= 0.0 && sync) { d.alignPending = true; d.alignBars = true; }   // the grid was fixed: bars again
        d.gridSeen = g;
    }

    // the hand
    const bool hand = d.hand.load() || midiHand;
    const double moved = d.uiMove.exchange (0.0) + move;
    if (hand && ! d.handNow)
    {   // grab: the hand catches the record moving and slows it to a stop
        const double lag = d.rate * (1.0 - handCoef) / handCoef;
        d.h2 = d.pos; d.h1 = jlimit (0.0, last, d.pos + lag); d.target = jlimit (0.0, last, d.pos + 2.0 * lag);
    }
    d.handNow = hand;
    double glide = 0.0;
    if (hand)
    {
        const double to = jlimit (0.0, last, d.target + moved * srcRate);
        glide = (to - d.target) / n;
    }

    // filter: one knob, low-pass to the left, high-pass to the right
    const float fAmt = d.filter.load();
    const bool filterOn = std::abs (fAmt) > 0.02f;
    float fa1 = 0, fa2 = 0, fa3 = 0;
    constexpr float k = 1.2f;
    if (filterOn)
    {
        const double fc = fAmt < 0.0f ? 20000.0 * std::pow (100.0 / 20000.0, (double) -fAmt)
                                       : 20.0 * std::pow (100.0, (double) fAmt);
        const float g = (float) std::tan (MathConstants<double>::pi * jmin (fc, hostRate * 0.45) / hostRate);
        fa1 = 1.0f / (1.0f + g * (g + k)); fa2 = g * fa1; fa3 = g * fa2;
    }
    const float vol = d.volume.load() * xGain;

    float peak = 0.0f;
    float bufL[sub], bufR[sub];
    bool fadeIn = false;
    bool stretching = false;
    for (int off = 0; off < n; off += sub)
    {
        const int m = jmin (sub, n - off);
        const double mBeat = beat0 + off * bps;

        // beats: in phase with the master (synced, playing, nobody touching it)
        double nudge = 1.0;
        bool jump = false;
        double jumpTo = d.pos;
        const bool upToSpeed = std::abs (d.rate - speed) < 0.05 * speed;
        if (canSync && playing && ! hand && upToSpeed)
        {
            // the beat we'll be on by the time this jump has faded in
            const double deckBeat = (d.pos / srcRate - offset) * tb / 60.0;
            const double err = phaseError (deckBeat, mBeat);
            d.phase = (float) err;
            if (d.alignPending || std::abs (err) > 0.15)
            {   // started, or knocked out (a scratch, a seek): jump into phase (bars too, when starting)
                const double e = d.alignBars ? phaseError (deckBeat / Grid::beatsPerBar, mBeat / Grid::beatsPerBar) * Grid::beatsPerBar : err;
                if (std::abs (e) > 0.005) { jump = true; jumpTo = jlimit (0.0, last, d.pos - e * 60.0 / tb * srcRate); }
                d.alignPending = false;
                d.alignBars = false;
            }
            else nudge = 1.0 - jlimit (-0.04, 0.04, err * 2.0);   // small drift: lean on it (no pitch change with keylock)
        }
        const double motor = playing ? speed * nudge : 0.0;
        const bool atSpeed = playing && ! hand && std::abs (d.rate - motor) < 0.01 * motor;
        const auto want = (keylock && atSpeed) ? Deck::stretch : Deck::tape;
        // the loop: going past its end lands back at its start, the same distance in (beats stay in time)
        const bool looping = d.looping.load() && ! hand && playing;
        const double loopInF = d.loopIn.load() * srcRate, loopOutF = jmin (last, d.loopOut.load() * srcRate);
        const double loopLen = loopOutF - loopInF;
        if (looping && loopLen > 64.0 && d.mode == Deck::stretch && d.pos + motor * m >= loopOutF && ! jump)
        {
            jump = true;
            jumpTo = loopInF + std::fmod (jmax (0.0, d.pos + motor * m - loopInF), loopLen);
        }
        const bool change = want != d.mode || jump || restart || stemsChanged;
        restart = false; stemsChanged = false;
        // this step's stem gains, from -> to
        float g0s[numStems], g1s[numStems];
        for (int s = 0; s < nsrc; ++s)
        {
            g0s[s] = useStems ? d.stemGain[s] : 1.0f;
            const float t = useStems ? d.stemTarget (s) : 1.0f;
            d.stemGain[s] += (t - d.stemGain[s]) * stemCoefStep;
            if (std::abs (t - d.stemGain[s]) < 1.0e-4f) d.stemGain[s] = t;
            g1s[s] = useStems ? d.stemGain[s] : 1.0f;
        }

        if (d.mode == Deck::tape && ! hand && ! playing && d.rate == 0.0 && ! change)
        {   // stopped: silence (the filters still settle)
            std::fill (bufL, bufL + m, 0.0f); std::fill (bufR, bufR + m, 0.0f);
        }
        else if (d.mode == Deck::stretch)
        {
            stretching = true;
            std::fill (bufL, bufL + m, 0.0f); std::fill (bufR, bufR + m, 0.0f);
            int valid = m;
            for (int s = 0; s < nsrc; ++s)                         // every source in lockstep, mixed after stretching
            {
                auto& c = d.cursors[s];
                if (! c.active())
                {
                    c = {};
                    c.pos = std::floor (d.pos);
                    c.regionStart = 0.0; c.regionEnd = len;
                    c.fadeLen = 64.0; c.rateRatio = rr;
                    TimeStretch::begin (d.pool, c, s, srcL[s], srcR[s], rr / motor, transpose);
                }
                valid = jmin (valid, TimeStretch::render (d.pool, c, srcL[s], srcR[s], m, rr / jmax (1.0e-6, motor), transpose));
                const float ga = g0s[s], gstep = (g1s[s] - g0s[s]) / (float) m;
                if (ga == 0.0f && gstep == 0.0f) continue;          // muted: keeps running, nothing to add
                for (int i = 0; i < m; ++i)
                {
                    const float g = ga + gstep * (float) (i + 1);
                    bufL[i] += d.pool.out[(size_t) i] * g;
                    bufR[i] += d.pool.out[(size_t) (TimeStretch::chunk + i)] * g;
                }
            }
            for (int i = valid; i < m; ++i) bufL[i] = bufR[i] = 0.0f;
            d.pos = jlimit (0.0, last, d.cursors[0].pos - d.cursors[0].preRoll);
            d.rate = motor;
            if (valid < m)
            {   // the end of the track
                d.playing = false; playing = false;
                d.mode = Deck::tape; for (auto& c : d.cursors) c = {}; d.rate = 0.0; d.pos = last;
            }
        }
        else
        {
            for (int i = 0; i < m; ++i)
            {
                const double prev = d.pos;
                if (hand)
                {
                    d.target += glide;
                    d.h1 += (d.target - d.h1) * handCoef;
                    d.h2 += (d.h1 - d.h2) * handCoef;
                    d.pos = jlimit (0.0, last, d.h2);
                    d.rate = d.pos - prev;
                }
                else
                {
                    const float c = std::abs (motor) > std::abs (d.rate) ? startCoef : brakeCoef;
                    d.rate += (motor - d.rate) * c;
                    if (! playing && std::abs (d.rate) < 1.0e-4) d.rate = 0.0;
                    d.pos = jlimit (0.0, last, d.pos + d.rate);
                    if (looping && loopLen > 64.0 && d.rate > 0.0 && d.pos >= loopOutF) d.pos -= loopLen;   // round the loop
                    if (d.pos >= last && d.rate > 0.0) { d.playing = false; playing = false; d.rate = 0.0; }
                }
                float l = 0.0f, r = 0.0f;
                for (int s = 0; s < nsrc; ++s)
                {
                    const float g = g0s[s] + (g1s[s] - g0s[s]) * (float) (i + 1) / (float) m;
                    if (g == 0.0f) continue;
                    l += hermite (srcL[s], len, d.pos) * g;
                    r += hermite (srcR[s], len, d.pos) * g;
                }
                bufL[i] = l; bufR[i] = r;
            }
        }

        // a change of mode, or a jump: fade this step out and the next one in (no clicks)
        const float g0 = fadeIn ? 0.0f : 1.0f, g1 = change ? 0.0f : 1.0f;
        if (change)
        {
            if (jump) d.pos = jumpTo;
            if (d.mode == Deck::stretch) d.rate = motor;                // carry the speed into tape
            d.mode = want;
            for (auto& c : d.cursors) c = {};
            if (d.handNow) { d.h2 = d.pos; d.h1 = d.pos; d.target = d.pos; }
        }
        fadeIn = change;

        const float cutStep = (cutTarget - d.cutAmp);
        for (int i = 0; i < m; ++i)
        {
            float x[2] = { bufL[i], bufR[i] };
            for (int c = 0; c < 2; ++c)                     // DC blocker: a stopped record is silent
            {
                const float y = x[c] - d.dcX[c] + dcR * d.dcY[c];
                d.dcX[c] = x[c]; d.dcY[c] = y; x[c] = y;
            }
            if (filterOn)
                for (int c = 0; c < 2; ++c)
                {
                    const float v3 = x[c] - d.ic2[c];
                    const float v1 = fa1 * d.ic1[c] + fa2 * v3;
                    const float v2 = d.ic2[c] + fa2 * d.ic1[c] + fa3 * v3;
                    d.ic1[c] = 2.0f * v1 - d.ic1[c];
                    d.ic2[c] = 2.0f * v2 - d.ic2[c];
                    x[c] = fAmt < 0.0f ? v2 : x[c] - k * v1 - v2;
                }
            d.cutAmp += cutStep * cutCoef;
            const float ramp = g0 + (g1 - g0) * (float) (i + 1) / (float) m;
            const float gain = vol * d.cutAmp * ramp;
            const float l = x[0] * gain, r = x[1] * gain;
            L[off + i] += l;
            R[off + i] += r;
            peak = jmax (peak, std::abs (l), std::abs (r));
        }
    }

    d.posSec = d.pos / srcRate;
    d.tempoNow = tb > 0.0 ? tb * (d.rate != 0.0 ? std::abs (d.rate) / rr : ratio) : 0.0;
    d.atSpeed = stretching || (playing && ! hand && ! keylock);
    d.level = jmax (peak, d.level.load() * 0.85f);
    if (! canSync || ! playing) d.phase = 0.0f;
}

// ------------------------------------------------------------------------------- analysis

static std::vector<float> onsets (const SampleData& s, int hop, double maxSeconds)
{
    const int len = jmin (s.audio.getNumSamples(), (int) (s.sampleRate * maxSeconds));
    const int frames = len / hop;
    std::vector<float> en ((size_t) jmax (0, frames)), on ((size_t) jmax (0, frames), 0.0f);
    const float* l = s.audio.getReadPointer (0);
    const float* r = s.audio.getReadPointer (1);
    for (int f = 0; f < frames; ++f)
    {
        double sum = 0;
        for (int i = f * hop; i < (f + 1) * hop; ++i) { const float v = 0.5f * (l[i] + r[i]); sum += v * v; }
        en[(size_t) f] = std::log (1.0e-6f + (float) std::sqrt (sum / hop));
    }
    for (int f = 1; f < frames; ++f) on[(size_t) f] = jmax (0.0f, en[(size_t) f] - en[(size_t) f - 1]);
    return on;
}

// Best grid (tempo near `bpm`, and phase) through the onsets: sharpens the tempo so it holds over a whole song.
static std::pair<double, double> fitGrid (const std::vector<float>& on, double framesPerSec, double bpm)
{
    const int frames = (int) on.size();
    double bestScore = -1.0, bestBpm = bpm, bestPhase = 0.0;
    auto score = [&] (double b, double phase)
    {
        const double period = framesPerSec * 60.0 / b;
        double acc = 0.0;
        for (double t = phase; t < frames - 1; t += period)
        {
            const int i = (int) t;
            const float fr = (float) (t - i);
            acc += on[(size_t) i] * (1.0f - fr) + on[(size_t) i + 1] * fr;
        }
        return acc;
    };
    for (double b = bpm - 0.6; b <= bpm + 0.6001; b += 0.02)
    {
        const double period = framesPerSec * 60.0 / b;
        for (double ph = 0.0; ph < period; ph += 1.0)
            if (const double sc = score (b, ph); sc > bestScore) { bestScore = sc; bestBpm = b; bestPhase = ph; }
    }
    for (double ph = bestPhase - 1.0; ph <= bestPhase + 1.0; ph += 0.125)     // finer phase
        if (ph >= 0.0) if (const double sc = score (bestBpm, ph); sc > bestScore) { bestScore = sc; bestPhase = ph; }
    return { bestBpm, bestPhase };
}

double findBeatOffset (const SampleData& s, double bpm)
{
    if (bpm < 20.0) return 0.0;
    constexpr int hop = 256;
    const auto on = onsets (s, hop, 720.0);
    if (on.size() < 64) return 0.0;
    const double fps = s.sampleRate / hop;
    const double phase = fitGrid (on, fps, bpm).second;
    return jmax (0.0, (phase - 0.5) * hop / s.sampleRate);    // an onset frame means the rise happened during it
}

// Iterative radix-2 FFT (n a power of two).
static void fft (std::vector<std::complex<float>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const float ang = -MathConstants<float>::twoPi / (float) len;
        const std::complex<float> wl (std::cos (ang), std::sin (ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<float> w (1.0f, 0.0f);
            for (size_t j = 0; j < len / 2; ++j)
            {
                const auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v; a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

int detectKey (const SampleData& s)
{
    // mono, down to ~11 kHz (averaging), at most 8 minutes
    const int dec = jmax (1, (int) std::round (s.sampleRate / 11025.0));
    const double rate = s.sampleRate / dec;
    const int len = jmin (s.audio.getNumSamples(), (int) (s.sampleRate * 480.0)) / dec;
    if (len < 8192) return -1;
    std::vector<float> mono ((size_t) len);
    const float* l = s.audio.getReadPointer (0);
    const float* r = s.audio.getReadPointer (1);
    for (int i = 0; i < len; ++i)
    {
        float acc = 0;
        for (int j = 0; j < dec; ++j) acc += l[i * dec + j] + r[i * dec + j];
        mono[(size_t) i] = acc / (2.0f * dec);
    }

    // pitch-class energy (chroma) over the whole track
    constexpr int N = 8192, hop = 4096;
    std::vector<float> win (N);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (MathConstants<float>::twoPi * i / (N - 1));
    std::vector<int> pcOfBin (N / 2, -1);
    for (int b = 1; b < N / 2; ++b)
    {
        const double f = b * rate / N;
        if (f < 55.0 || f > 2000.0) continue;
        pcOfBin[(size_t) b] = ((int) std::lround (12.0 * std::log2 (f / 440.0)) + 69) % 12;
    }
    double chroma[12] {};
    std::vector<std::complex<float>> buf (N);
    for (int start = 0; start + N <= len; start += hop)
    {
        for (int i = 0; i < N; ++i) buf[(size_t) i] = { mono[(size_t) (start + i)] * win[(size_t) i], 0.0f };
        fft (buf);
        double frame[12] {}, total = 0;
        for (int b = 1; b < N / 2; ++b)
            if (pcOfBin[(size_t) b] >= 0) { const double m = std::abs (buf[(size_t) b]); frame[pcOfBin[(size_t) b]] += m; total += m; }
        if (total < 1.0e-3) continue;                               // silence
        for (int p = 0; p < 12; ++p) chroma[p] += frame[p] / total;
    }

    // best match with the Krumhansl-Schmuckler key profiles
    static const double major[12] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const double minor[12] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    auto corr = [&] (const double* prof, int tonic)
    {
        double mx = 0, my = 0;
        for (int i = 0; i < 12; ++i) { mx += chroma[(i + tonic) % 12]; my += prof[i]; }
        mx /= 12; my /= 12;
        double sxy = 0, sxx = 0, syy = 0;
        for (int i = 0; i < 12; ++i)
        {
            const double x = chroma[(i + tonic) % 12] - mx, y = prof[i] - my;
            sxy += x * y; sxx += x * x; syy += y * y;
        }
        return sxx > 0 && syy > 0 ? sxy / std::sqrt (sxx * syy) : -1.0;
    };
    int best = -1;
    double bestC = 0.2;                                             // below this it's too unclear to say
    for (int t = 0; t < 12; ++t)
    {
        if (const double c = corr (major, t); c > bestC) { bestC = c; best = t; }
        if (const double c = corr (minor, t); c > bestC) { bestC = c; best = 12 + t; }
    }
    return best;
}

// Tempo of a whole song: autocorrelation of the onsets over 70-180 BPM (no "whole bars in the file" snapping,
// which suits loops but not songs). 0 = couldn't tell.
static double songBpm (const SampleData& s)
{
    constexpr int hop = 512;
    const auto on0 = onsets (s, hop, 720.0);
    const int frames = (int) on0.size();
    if (frames < 64) return 0.0;
    std::vector<float> on (on0);
    float mean = 0; for (auto v : on) mean += v; mean /= (float) frames;
    for (auto& v : on) v = jmax (0.0f, v - mean);
    const double fr = s.sampleRate / hop;
    auto ac = [&] (int lag) { double acc = 0; for (int f = 0; f + lag < frames; ++f) acc += on[(size_t) f] * on[(size_t) f + lag]; return acc / (frames - lag); };
    const int lagMin = (int) std::floor (fr * 60.0 / 180.0), lagMax = (int) std::ceil (fr * 60.0 / 70.0);
    if (lagMax + 1 >= frames / 2) return 0.0;
    double best = 0.0; int bestLag = 0;
    for (int lag = lagMin; lag <= lagMax; ++lag)
        if (const double v = ac (lag); v > best) { best = v; bestLag = lag; }
    if (best <= 0.0) return 0.0;
    const double y0 = ac (bestLag - 1), y1 = ac (bestLag), y2 = ac (bestLag + 1);
    const double den = y0 - 2 * y1 + y2;
    const double lag = std::abs (den) > 1e-12 ? bestLag + 0.5 * (y0 - y2) / den : bestLag;
    return 60.0 * fr / lag;
}

Analysis analyse (const SampleData& s)
{
    Analysis a;
    double bpm = songBpm (s);
    if (bpm >= 20.0)
    {
        constexpr int hop = 256;
        const auto on = onsets (s, hop, 720.0);
        if (on.size() >= 64)
        {
            const double fps = s.sampleRate / hop;
            const auto [b, phase] = fitGrid (on, fps, bpm);
            bpm = std::round (b * 100.0) / 100.0;
            a.beatOffset = jmax (0.0, (phase - 0.5) * hop / s.sampleRate);
        }
        a.bpm = bpm;
    }
    a.key = detectKey (s);
    return a;
}

// ------------------------------------------------------------------------------- keys and tempo

static const char* const pcNames[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };

static int shifted (int key, int shift)
{
    if (key < 0) return -1;
    const int pc = ((key % 12) + shift % 12 + 24) % 12;
    return (key >= 12 ? 12 : 0) + pc;
}

String keyName (int key, int shift)
{
    key = shifted (key, shift);
    if (key < 0) return "?";
    return String (pcNames[key % 12]) + (key >= 12 ? "m" : "");
}

int camelotNumber (int key)
{
    if (key < 0) return 0;
    const int majorPc = key >= 12 ? (key % 12 + 3) % 12 : key;     // a minor key sits with its relative major
    return (majorPc * 7 + 7) % 12 + 1;
}

String camelot (int key, int shift)
{
    key = shifted (key, shift);
    if (key < 0) return "?";
    return String (camelotNumber (key)) + (key >= 12 ? "A" : "B");
}

bool keysFit (int a, int b)
{
    if (a < 0 || b < 0) return false;
    const int na = camelotNumber (a), nb = camelotNumber (b);
    if (na == nb) return true;                                      // same key, or its relative major / minor
    const int d = (na - nb + 12) % 12;
    return (a >= 12) == (b >= 12) && (d == 1 || d == 11);           // one step round the wheel
}

bool mashupFit (double bpmA, int keyA, double bpmB, int keyB, MashupFit& out)
{
    if (bpmA < 20.0 || bpmB < 20.0 || keyA < 0 || keyB < 0) return false;
    MashupFit f;
    double best = 1.0e9;
    for (double mul : { 1.0, 2.0, 0.5 })
    {
        const double s = bpmA / (bpmB * mul) - 1.0;
        if (std::abs (s) < std::abs (best) - 1.0e-9) { best = s; f.tempoMul = mul; }
    }
    if (std::abs (best) > mashupMaxStretch) return false;
    f.stretch = best;

    // keys: as they are, or B moved by up to 2 semitones (the smallest move wins)
    float keyPenalty = -1.0f;
    for (int k : { 0, 1, -1, 2, -2 })
    {
        const int kb = shifted (keyB, k);
        if (camelotNumber (kb) == camelotNumber (keyA)) { f.keyShift = k; f.sameKey = true; keyPenalty = k == 0 ? 0.0f : 6.0f + 6.0f * std::abs (k); break; }
        if (keysFit (keyA, kb)) { f.keyShift = k; f.sameKey = false; keyPenalty = (k == 0 ? 8.0f : 14.0f + 6.0f * std::abs (k)); break; }
    }
    if (keyPenalty < 0.0f) return false;
    f.score = jlimit (0.0f, 100.0f, 100.0f - (float) std::abs (best) * 400.0f - keyPenalty - (std::abs (f.tempoMul - 1.0) > 0.1 ? 3.0f : 0.0f));
    out = f;
    return true;
}

String mashupKeyText (int keyA, int keyB, const MashupFit& f)
{
    String s = camelot (keyA) + " + " + camelot (keyB, f.keyShift);
    if (f.keyShift != 0) s << "  (B " << (f.keyShift > 0 ? "+" : "") << f.keyShift << ")";
    return s;
}

bool tempoFits (double a, double b, double tolerance)
{
    if (a < 20.0 || b < 20.0) return false;
    for (double mul : { 1.0, 2.0, 0.5 })
        if (std::abs (a * mul - b) / b <= tolerance) return true;
    return false;
}

bool TapTempo::tap (double now)
{
    if (! taps.empty() && (now - taps.back() > gap || now <= taps.back())) taps.clear();
    taps.push_back (now);
    if ((int) taps.size() > keep) taps.erase (taps.begin());
    return taps.size() >= 4;
}

double TapTempo::bpm() const
{
    const int n = (int) taps.size();
    if (n < 2) return 0.0;
    // least squares: tap i at a + b * i  (b = seconds per beat)
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int i = 0; i < n; ++i) { sx += i; sy += taps[(size_t) i]; sxx += (double) i * i; sxy += i * taps[(size_t) i]; }
    const double den = n * sxx - sx * sx;
    const double b = den > 0 ? (n * sxy - sx * sy) / den : 0.0;
    return b > 0.0 ? 60.0 / b : 0.0;
}

double TapTempo::beatPhase() const
{
    const double b = bpm();
    if (b <= 0.0) return 0.0;
    const double period = 60.0 / b;
    const int n = (int) taps.size();
    double sum = 0.0;                                    // average the taps' positions on the fitted grid
    for (int i = 0; i < n; ++i) sum += taps[(size_t) i] - i * period;
    const double a = sum / n;
    return a - std::floor (a / period) * period;
}
}
