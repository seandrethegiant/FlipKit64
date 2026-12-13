#include "SongSections.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>

namespace SongSections
{
const char* labelName (int label)
{
    static const char* names[numLabels] = { "Start", "End", "Intro", "Outro", "Break", "Bridge", "Instrumental", "Solo", "Verse", "Chorus" };
    return label >= 0 && label < numLabels ? names[label] : "?";
}

// ------------------------------------------------------------------------------- weights

namespace
{
    constexpr int C = 24, heads = 2, headDim = 12, kernel = 5, depth = 11, dilationMax = 3200;

    struct Attention { const float *qW, *qb, *kW, *kb, *vW, *vb, *rpb, *oW, *ob; };
    struct TimeLayer { const float *lnbW, *lnbB; Attention a1, a2; const float *lnaW, *lnaB, *iW, *iB, *oW, *oB; };   // 48 -> 192 -> 24
    struct InstLayer { const float *lnbW, *lnbB; Attention a; const float *lnaW, *lnaB, *iW, *iB, *oW, *oB; };       // 24 -> 96 -> 24
    struct Model
    {
        const float *c0W, *c0B, *c1W, *c1B, *c2W, *c2B, *enW, *enB;
        TimeLayer time[depth];
        InstLayer inst[depth];
        const float *nW, *nB;
        const float *headW[4], *headB[4];   // beat, downbeat, section, function
    };

    struct Reader
    {
        const float* p; const float* end; bool ok = true;
        const float* take (size_t n) { if (p + n > end) { ok = false; return p; } auto r = p; p += n; return r; }
    };

    void readAttention (Reader& r, Attention& a, size_t rpbSize)
    {
        a.qW = r.take (C * C); a.qb = r.take (C); a.kW = r.take (C * C); a.kb = r.take (C);
        a.vW = r.take (C * C); a.vb = r.take (C); a.rpb = r.take (rpbSize); a.oW = r.take (C * C); a.ob = r.take (C);
    }
}

struct Weights
{
    std::vector<float> data;
    std::vector<Model> models;
};

int numModels (const Weights& w) { return (int) w.models.size(); }

std::shared_ptr<const Weights> loadWeights (const void* bytes, size_t size, std::string* error)
{
    auto fail = [error] (const char* m) { if (error) *error = m; return std::shared_ptr<const Weights>(); };
    // FKAIO1: float32 values, FKAIO2: float16 (half the size; the results are the same to well within a frame)
    const bool half = bytes != nullptr && size >= 16 && std::memcmp (bytes, "FKAIO2", 6) == 0;
    if (bytes == nullptr || size < 16 || (! half && std::memcmp (bytes, "FKAIO1", 6) != 0)) return fail ("not a FlipKit64 section model file");
    int32_t nModels = 0, nTensors = 0;
    std::memcpy (&nModels, (const char*) bytes + 8, 4);
    std::memcpy (&nTensors, (const char*) bytes + 12, 4);
    const size_t width = half ? 2 : 4;
    if (nModels < 1 || nModels > 64 || (size - 16) % width != 0) return fail ("bad section model header");
    auto w = std::make_shared<Weights>();
    w->data.resize ((size - 16) / width);
    if (half)
    {
        const auto* src = (const unsigned char*) bytes + 16;
        for (size_t i = 0; i < w->data.size(); ++i)
        {
            const uint32_t hbits = (uint32_t) src[2 * i] | ((uint32_t) src[2 * i + 1] << 8);    // little-endian IEEE half
            const uint32_t sign = (hbits & 0x8000u) << 16, exp = (hbits >> 10) & 0x1f, man = hbits & 0x3ff;
            float v;
            if (exp == 0) v = std::ldexp ((float) man, -24);                                   // zero / subnormal
            else if (exp == 31) v = man ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
            else v = std::ldexp ((float) (man | 0x400u), (int) exp - 25);
            uint32_t bits; std::memcpy (&bits, &v, 4); bits |= sign; std::memcpy (&v, &bits, 4);
            w->data[i] = v;
        }
    }
    else std::memcpy (w->data.data(), (const char*) bytes + 16, size - 16);
    const size_t perModel = w->data.size() / (size_t) nModels;
    if (perModel * (size_t) nModels != w->data.size()) return fail ("section model size doesn't divide by the model count");
    for (int m = 0; m < nModels; ++m)
    {
        Reader r { w->data.data() + perModel * (size_t) m, w->data.data() + perModel * (size_t) (m + 1) };
        Model md {};
        md.c0W = r.take (12 * 9); md.c0B = r.take (12);
        md.c1W = r.take (24 * 12 * 12); md.c1B = r.take (24);
        md.c2W = r.take (24 * 24 * 9); md.c2B = r.take (24);
        md.enW = r.take (C); md.enB = r.take (C);
        for (int i = 0; i < depth; ++i)
        {
            auto& t = md.time[i];
            t.lnbW = r.take (C); t.lnbB = r.take (C);
            readAttention (r, t.a1, heads * (2 * kernel - 1));
            readAttention (r, t.a2, heads * (2 * kernel - 1));
            t.lnaW = r.take (2 * C); t.lnaB = r.take (2 * C);
            t.iW = r.take (8 * C * 2 * C); t.iB = r.take (8 * C);
            t.oW = r.take (C * 8 * C); t.oB = r.take (C);
            auto& s = md.inst[i];
            s.lnbW = r.take (C); s.lnbB = r.take (C);
            readAttention (r, s.a, heads * (2 * kernel - 1) * (2 * kernel - 1));
            s.lnaW = r.take (C); s.lnaB = r.take (C);
            s.iW = r.take (4 * C * C); s.iB = r.take (4 * C);
            s.oW = r.take (C * 4 * C); s.oB = r.take (C);
        }
        md.nW = r.take (C); md.nB = r.take (C);
        const int classes[4] = { 1, 1, 1, numLabels };
        for (int h = 0; h < 4; ++h) { md.headW[h] = r.take ((size_t) classes[h] * numInstruments * C); md.headB[h] = r.take ((size_t) classes[h]); }
        if (! r.ok || r.p != r.end) return fail ("section model doesn't match the expected network");
        w->models.push_back (md);
    }
    return w;
}

// ------------------------------------------------------------------------------- spectrogram

namespace
{
    constexpr int fftSize = 2048, hop = 441, numFftBins = fftSize / 2;

    struct Filterbank
    {
        std::vector<int> start;              // per band: first bin
        std::vector<std::vector<float>> w;   // per band: weights from `start`
    };

    // madmom's LogarithmicFilterbank: 12 bands per octave, 30 Hz - 17 kHz, A4 = 440, unique bins,
    // overlapping triangles normalised to area 1, at 44.1 kHz with a 2048-point FFT.
    const Filterbank& filterbank()
    {
        static const Filterbank fb = []
        {
            std::vector<double> binf (numFftBins);
            for (int k = 0; k < numFftBins; ++k) binf[(size_t) k] = k * (double) sampleRate / fftSize;
            const double left = std::floor (std::log2 (30.0 / 440.0) * 12.0), right = std::ceil (std::log2 (17000.0 / 440.0) * 12.0);
            std::vector<double> freqs;
            for (double i = left; i < right; i += 1.0)
            {
                const double f = 440.0 * std::pow (2.0, i / 12.0);
                if (f >= 30.0 && f <= 17000.0) freqs.push_back (f);
            }
            std::vector<int> bins;
            for (double f : freqs)
            {
                int idx = (int) (std::lower_bound (binf.begin(), binf.end(), f) - binf.begin());
                idx = std::clamp (idx, 1, numFftBins - 1);
                if (f - binf[(size_t) idx - 1] < binf[(size_t) idx] - f) --idx;
                if (bins.empty() || bins.back() != idx) bins.push_back (idx);     // sorted already: unique = drop repeats
            }
            Filterbank out;
            std::vector<std::vector<float>> full;
            for (size_t b = 0; b + 3 <= bins.size(); ++b)
            {
                int s0 = bins[b], c0 = bins[b + 1], e0 = bins[b + 2];
                if (e0 - s0 < 2) { c0 = s0; e0 = s0 + 1; }
                const int c = c0 - s0, n = e0 - s0;
                std::vector<float> d ((size_t) n);
                for (int i = 0; i < c; ++i) d[(size_t) i] = (float) ((double) i / c);
                for (int i = 0; i < n - c; ++i) d[(size_t) (c + i)] = (float) (1.0 - (double) i / (n - c));
                float sum = 0.0f;
                for (float v : d) sum += v;
                for (float& v : d) v /= sum;
                out.start.push_back (s0);
                out.w.push_back (std::move (d));
            }
            return out;
        }();
        return fb;
    }

    void fft (std::vector<std::complex<double>>& a)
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
            const double ang = -2.0 * 3.14159265358979323846 / (double) len;
            const std::complex<double> wl (std::cos (ang), std::sin (ang));
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<double> w (1.0, 0.0);
                for (size_t j = 0; j < len / 2; ++j)
                {
                    const auto u = a[i + j], v = a[i + j + len / 2] * w;
                    a[i + j] = u + v;
                    a[i + j + len / 2] = u - v;
                    w *= wl;
                }
            }
        }
    }
}

std::vector<float> spectrogram (const float* x, size_t n, int& frames)
{
    const auto& fb = filterbank();
    const int bands = (int) fb.w.size();
    frames = (int) std::ceil ((double) n / hop);
    std::vector<float> out ((size_t) frames * (size_t) bands);
    std::vector<double> window (fftSize);
    for (int i = 0; i < fftSize; ++i) window[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * i / (fftSize - 1));
    std::vector<std::complex<double>> buf (fftSize);
    std::vector<float> mag (numFftBins);
    for (int f = 0; f < frames; ++f)
    {
        const long long start = (long long) f * hop - fftSize / 2;
        for (int i = 0; i < fftSize; ++i)
        {
            const long long s = start + i;
            buf[(size_t) i] = { (s >= 0 && s < (long long) n) ? x[s] * window[(size_t) i] : 0.0, 0.0 };
        }
        fft (buf);
        for (int k = 0; k < numFftBins; ++k) mag[(size_t) k] = (float) std::abs (buf[(size_t) k]);
        for (int b = 0; b < bands; ++b)
        {
            const auto& w = fb.w[(size_t) b];
            const int s = fb.start[(size_t) b];
            float acc = 0.0f;
            for (size_t i = 0; i < w.size() && s + (int) i < numFftBins; ++i) acc += w[i] * mag[(size_t) s + i];
            out[(size_t) f * (size_t) bands + (size_t) b] = std::log10 (acc + 1.0f);
        }
    }
    return out;
}

// ------------------------------------------------------------------------------- the network

namespace
{
    inline float elu (float x) { return x > 0.0f ? x : std::expm1 (x); }
    inline float gelu (float x) { return 0.5f * x * (1.0f + std::erf (x * 0.70710678118654752f)); }

    void layerNorm (const float* x, float* y, int n, const float* w, const float* b)
    {
        float mean = 0.0f;
        for (int i = 0; i < n; ++i) mean += x[i];
        mean /= (float) n;
        float var = 0.0f;
        for (int i = 0; i < n; ++i) { const float d = x[i] - mean; var += d * d; }
        var /= (float) n;
        const float inv = 1.0f / std::sqrt (var + 1e-5f);
        for (int i = 0; i < n; ++i) y[i] = (x[i] - mean) * inv * w[i] + b[i];
    }

    // y[out] = b + W[out x in] . x
    inline void linear (const float* W, const float* b, const float* x, float* y, int in, int out)
    {
        for (int o = 0; o < out; ++o)
        {
            const float* row = W + (size_t) o * (size_t) in;
            float acc = b != nullptr ? b[o] : 0.0f;
            for (int i = 0; i < in; ++i) acc += row[i] * x[i];
            y[o] = acc;
        }
    }

    // NATTEN 1-D neighbourhood for query i on an axis of `length` (kernel 5): first neighbour's class index,
    // its residue class, and where its relative-position bias starts.
    struct Neigh { int first; int step; int rpb0; };
    inline Neigh neighbours (int i, int length, int dilation)
    {
        const int q = i / dilation, residue = i % dilation;
        const int classLen = (length - residue + dilation - 1) / dilation;
        int s = std::max (0, q - (kernel - 1) / 2);
        s = std::min (s, classLen - kernel);
        return { s * dilation + residue, dilation, s - q + (kernel - 1) };
    }

    // The embeddings for one instrument: spectrogram (T x 81) -> T x 24
    void embed (const Model& m, const float* spec, int T, float* out)
    {
        // conv0 (1 -> 12, 3x3, time padded) + max-pool 3 over frequency + ELU: 12 x 26 per frame
        std::vector<float> s1 ((size_t) T * 12 * 26);
        float conv[79];
        for (int t = 0; t < T; ++t)
            for (int c = 0; c < 12; ++c)
            {
                const float* w = m.c0W + c * 9;
                for (int f = 0; f < 79; ++f)
                {
                    float acc = m.c0B[c];
                    for (int dt = -1; dt <= 1; ++dt)
                    {
                        const int tt = t + dt;
                        if (tt < 0 || tt >= T) continue;
                        const float* row = spec + (size_t) tt * numBins + f;
                        const float* wr = w + (dt + 1) * 3;
                        acc += wr[0] * row[0] + wr[1] * row[1] + wr[2] * row[2];
                    }
                    conv[f] = acc;
                }
                float* o = s1.data() + ((size_t) t * 12 + (size_t) c) * 26;
                for (int p = 0; p < 26; ++p) o[p] = elu (std::max (conv[3 * p], std::max (conv[3 * p + 1], conv[3 * p + 2])));
            }
        // conv1 (12 -> 24, 1x12) + pool 3 + ELU: 24 x 5 per frame
        std::vector<float> s2 ((size_t) T * 24 * 5);
        for (int t = 0; t < T; ++t)
        {
            const float* in = s1.data() + (size_t) t * 12 * 26;
            for (int c = 0; c < 24; ++c)
            {
                float v[15];
                for (int f = 0; f < 15; ++f)
                {
                    float acc = m.c1B[c];
                    for (int ci = 0; ci < 12; ++ci)
                    {
                        const float* w = m.c1W + ((size_t) c * 12 + (size_t) ci) * 12;
                        const float* x = in + ci * 26 + f;
                        for (int k = 0; k < 12; ++k) acc += w[k] * x[k];
                    }
                    v[f] = acc;
                }
                float* o = s2.data() + ((size_t) t * 24 + (size_t) c) * 5;
                for (int p = 0; p < 5; ++p) o[p] = elu (std::max (v[3 * p], std::max (v[3 * p + 1], v[3 * p + 2])));
            }
        }
        // conv2 (24 -> 24, 3x3, time padded) + pool 3 + ELU: 24 per frame, then the layer norm
        for (int t = 0; t < T; ++t)
        {
            float e[24];
            for (int c = 0; c < 24; ++c)
            {
                float v[3];
                for (int f = 0; f < 3; ++f)
                {
                    float acc = m.c2B[c];
                    for (int dt = -1; dt <= 1; ++dt)
                    {
                        const int tt = t + dt;
                        if (tt < 0 || tt >= T) continue;
                        const float* in = s2.data() + (size_t) tt * 24 * 5;
                        for (int ci = 0; ci < 24; ++ci)
                        {
                            const float* w = m.c2W + (((size_t) c * 24 + (size_t) ci) * 3 + (size_t) (dt + 1)) * 3;
                            const float* x = in + ci * 5 + f;
                            acc += w[0] * x[0] + w[1] * x[1] + w[2] * x[2];
                        }
                    }
                    v[f] = acc;
                }
                e[c] = elu (std::max (v[0], std::max (v[1], v[2])));
            }
            layerNorm (e, out + (size_t) t * C, C, m.enW, m.enB);
        }
    }

    // Self-attention over time for one instrument (dilated neighbourhood), queries t < T on a padded axis Tp.
    // x: Tp x 24 layer-normed (zero rows past T). Adds the result to `shortcut` into `out` (T x 24).
    void timeAttention (const Attention& a, const float* x, int T, int Tp, int dilation, const float* shortcut, float* out,
                        std::vector<float>& Q, std::vector<float>& K, std::vector<float>& V)
    {
        Q.resize ((size_t) Tp * C); K.resize ((size_t) Tp * C); V.resize ((size_t) Tp * C);
        const float scale = 1.0f / std::sqrt ((float) headDim);
        for (int t = 0; t < Tp; ++t)
        {
            const float* xi = x + (size_t) t * C;
            if (t < T) linear (a.qW, a.qb, xi, Q.data() + (size_t) t * C, C, C);
            linear (a.kW, a.kb, xi, K.data() + (size_t) t * C, C, C);
            linear (a.vW, a.vb, xi, V.data() + (size_t) t * C, C, C);
        }
        for (int t = 0; t < T; ++t)
        {
            const Neigh nb = neighbours (t, Tp, dilation);
            float ctx[C];
            for (int h = 0; h < heads; ++h)
            {
                const float* q = Q.data() + (size_t) t * C + h * headDim;
                float sc[kernel], mx = -std::numeric_limits<float>::infinity();
                for (int j = 0; j < kernel; ++j)
                {
                    const float* k = K.data() + (size_t) (nb.first + j * nb.step) * C + h * headDim;
                    float acc = 0.0f;
                    for (int c = 0; c < headDim; ++c) acc += q[c] * k[c];
                    sc[j] = acc * scale + a.rpb[h * (2 * kernel - 1) + nb.rpb0 + j];
                    mx = std::max (mx, sc[j]);
                }
                float sum = 0.0f;
                for (int j = 0; j < kernel; ++j) { sc[j] = std::exp (sc[j] - mx); sum += sc[j]; }
                for (int c = 0; c < headDim; ++c) ctx[h * headDim + c] = 0.0f;
                for (int j = 0; j < kernel; ++j)
                {
                    const float p = sc[j] / sum;
                    const float* v = V.data() + (size_t) (nb.first + j * nb.step) * C + h * headDim;
                    for (int c = 0; c < headDim; ++c) ctx[h * headDim + c] += p * v[c];
                }
            }
            float o[C];
            linear (a.oW, a.ob, ctx, o, C, C);
            for (int c = 0; c < C; ++c) out[(size_t) t * C + c] = shortcut[(size_t) t * C + c] + o[c];
        }
    }

    // One encoder block for all instruments. h: K x T x 24, updated in place.
    void encoderBlock (const Model& m, int layer, std::vector<float>& h, int T)
    {
        const int dilation = std::min (1 << layer, dilationMax);
        const int window = kernel * dilation * 2;                         // double attention: two dilations
        const int Tp = std::max (T, window);
        const auto& L = m.time[layer];
        std::vector<float> x ((size_t) Tp * C), h1 ((size_t) T * C), h2 ((size_t) T * C), Q, K, V;
        for (int k = 0; k < numInstruments; ++k)
        {
            float* hk = h.data() + (size_t) k * T * C;
            std::fill (x.begin(), x.end(), 0.0f);
            for (int t = 0; t < T; ++t) layerNorm (hk + (size_t) t * C, x.data() + (size_t) t * C, C, L.lnbW, L.lnbB);
            timeAttention (L.a1, x.data(), T, Tp, dilation, hk, h1.data(), Q, K, V);
            timeAttention (L.a2, x.data(), T, Tp, dilation * 2, hk, h2.data(), Q, K, V);
            float cat[2 * C], n[2 * C], mid[8 * C], o[C];
            for (int t = 0; t < T; ++t)
            {
                const float* a = h1.data() + (size_t) t * C;
                const float* b = h2.data() + (size_t) t * C;
                std::copy (a, a + C, cat);
                std::copy (b, b + C, cat + C);
                layerNorm (cat, n, 2 * C, L.lnaW, L.lnaB);
                linear (L.iW, L.iB, n, mid, 2 * C, 8 * C);
                for (float& v : mid) v = gelu (v);
                linear (L.oW, L.oB, mid, o, 8 * C, C);
                for (int c = 0; c < C; ++c) hk[(size_t) t * C + c] = 0.5f * (a[c] + b[c]) + o[c];
            }
        }

        // across the instruments: 2-D neighbourhood (all 4 instruments, padded to 5, x 5 frames)
        const auto& S = m.inst[layer];
        constexpr int Kp = 5;
        const int Tq = std::max (T, kernel);
        std::vector<float> xs ((size_t) Kp * Tq * C, 0.0f), Qs (xs.size()), Ks (xs.size()), Vs (xs.size());
        for (int k = 0; k < numInstruments; ++k)
            for (int t = 0; t < T; ++t)
                layerNorm (h.data() + ((size_t) k * T + (size_t) t) * C, xs.data() + ((size_t) k * Tq + (size_t) t) * C, C, S.lnbW, S.lnbB);
        const float scale = 1.0f / std::sqrt ((float) headDim);
        for (size_t r = 0; r < (size_t) Kp * Tq; ++r)
        {
            linear (S.a.qW, S.a.qb, xs.data() + r * C, Qs.data() + r * C, C, C);
            linear (S.a.kW, S.a.kb, xs.data() + r * C, Ks.data() + r * C, C, C);
            linear (S.a.vW, S.a.vb, xs.data() + r * C, Vs.data() + r * C, C, C);
        }
        std::vector<float> hs ((size_t) numInstruments * T * C);
        constexpr int R = 2 * kernel - 1;
        for (int k = 0; k < numInstruments; ++k)
        {
            const Neigh nk = neighbours (k, Kp, 1);
            for (int t = 0; t < T; ++t)
            {
                const Neigh nt = neighbours (t, Tq, 1);
                float ctx[C];
                for (int hh = 0; hh < heads; ++hh)
                {
                    const float* q = Qs.data() + ((size_t) k * Tq + (size_t) t) * C + hh * headDim;
                    float sc[kernel * kernel], mx = -std::numeric_limits<float>::infinity();
                    for (int i = 0; i < kernel; ++i)
                        for (int j = 0; j < kernel; ++j)
                        {
                            const float* kv = Ks.data() + ((size_t) (nk.first + i) * Tq + (size_t) (nt.first + j)) * C + hh * headDim;
                            float acc = 0.0f;
                            for (int c = 0; c < headDim; ++c) acc += q[c] * kv[c];
                            const float s = acc * scale + S.a.rpb[(hh * R + nk.rpb0 + i) * R + nt.rpb0 + j];
                            sc[i * kernel + j] = s;
                            mx = std::max (mx, s);
                        }
                    float sum = 0.0f;
                    for (float& s : sc) { s = std::exp (s - mx); sum += s; }
                    for (int c = 0; c < headDim; ++c) ctx[hh * headDim + c] = 0.0f;
                    for (int i = 0; i < kernel; ++i)
                        for (int j = 0; j < kernel; ++j)
                        {
                            const float p = sc[i * kernel + j] / sum;
                            const float* v = Vs.data() + ((size_t) (nk.first + i) * Tq + (size_t) (nt.first + j)) * C + hh * headDim;
                            for (int c = 0; c < headDim; ++c) ctx[hh * headDim + c] += p * v[c];
                        }
                }
                float o[C];
                linear (S.a.oW, S.a.ob, ctx, o, C, C);
                const float* src = h.data() + ((size_t) k * T + (size_t) t) * C;
                float* dst = hs.data() + ((size_t) k * T + (size_t) t) * C;
                for (int c = 0; c < C; ++c) dst[c] = src[c] + o[c];
            }
        }
        float n[C], mid[4 * C], o[C];
        for (size_t r = 0; r < (size_t) numInstruments * T; ++r)
        {
            const float* a = hs.data() + r * C;
            layerNorm (a, n, C, S.lnaW, S.lnaB);
            linear (S.iW, S.iB, n, mid, C, 4 * C);
            for (float& v : mid) v = gelu (v);
            linear (S.oW, S.oB, mid, o, 4 * C, C);
            for (int c = 0; c < C; ++c) h[r * C + c] = a[c] + o[c];
        }
    }

    // One model, all the way: logits for beat, downbeat, section (T each) and function (10 x T)
    void runModel (const Model& m, const std::array<const float*, numInstruments>& specs, int T, Activations& out,
                   const std::function<bool()>& step)
    {
        std::vector<float> h ((size_t) numInstruments * T * C);
        for (int k = 0; k < numInstruments; ++k)
            embed (m, specs[(size_t) k], T, h.data() + (size_t) k * T * C);
        if (! step()) return;
        for (int l = 0; l < depth; ++l)
        {
            encoderBlock (m, l, h, T);
            if (! step()) return;
        }
        out.frames = T;
        out.beat.assign ((size_t) T, 0.0f); out.downbeat.assign ((size_t) T, 0.0f); out.section.assign ((size_t) T, 0.0f);
        out.function.assign ((size_t) numLabels * T, 0.0f);
        float feat[numInstruments * C], y[numLabels];
        for (int t = 0; t < T; ++t)
        {
            for (int k = 0; k < numInstruments; ++k)
                layerNorm (h.data() + ((size_t) k * T + (size_t) t) * C, feat + k * C, C, m.nW, m.nB);
            linear (m.headW[0], m.headB[0], feat, y, numInstruments * C, 1); out.beat[(size_t) t] = y[0];
            linear (m.headW[1], m.headB[1], feat, y, numInstruments * C, 1); out.downbeat[(size_t) t] = y[0];
            linear (m.headW[2], m.headB[2], feat, y, numInstruments * C, 1); out.section[(size_t) t] = y[0];
            linear (m.headW[3], m.headB[3], feat, y, numInstruments * C, numLabels);
            for (int l = 0; l < numLabels; ++l) out.function[(size_t) l * T + (size_t) t] = y[l];
        }
    }
}

Activations run (const Weights& w, const std::array<const float*, numInstruments>& specs, int T, int threads,
                 std::function<bool (float)> progress)
{
    Activations total;
    const int nm = (int) w.models.size();
    if (nm == 0 || T <= 0) return total;
    std::vector<Activations> each ((size_t) nm);
    std::mutex lock;
    std::atomic<int> steps { 0 };
    std::atomic<bool> stop { false };
    const int totalSteps = nm * (depth + 1);
    auto step = [&]
    {
        const int s = ++steps;
        if (progress)
        {
            std::lock_guard<std::mutex> g (lock);
            if (! progress ((float) s / (float) totalSteps)) stop = true;
        }
        return ! stop.load();
    };
    std::atomic<int> next { 0 };
    auto worker = [&]
    {
        for (int i; ! stop.load() && (i = next++) < nm;)
            runModel (w.models[(size_t) i], specs, T, each[(size_t) i], step);
    };
    const int nt = std::max (1, std::min (threads, nm));
    std::vector<std::thread> pool;
    for (int i = 1; i < nt; ++i) pool.emplace_back (worker);
    worker();
    for (auto& th : pool) th.join();
    if (stop.load()) return total;

    // the ensemble: average the logits
    total.frames = T;
    total.beat.assign ((size_t) T, 0.0f); total.downbeat.assign ((size_t) T, 0.0f); total.section.assign ((size_t) T, 0.0f);
    total.function.assign ((size_t) numLabels * T, 0.0f);
    for (auto& a : each)
    {
        if (a.frames != T) return {};
        for (size_t i = 0; i < (size_t) T; ++i) { total.beat[i] += a.beat[i]; total.downbeat[i] += a.downbeat[i]; total.section[i] += a.section[i]; }
        for (size_t i = 0; i < total.function.size(); ++i) total.function[i] += a.function[i];
    }
    const float inv = 1.0f / (float) nm;
    for (auto* v : { &total.beat, &total.downbeat, &total.section, &total.function })
        for (float& x : *v) x *= inv;
    return total;
}

// ------------------------------------------------------------------------------- post-processing

std::vector<Section> sections (const Activations& a)
{
    const int T = a.frames;
    std::vector<Section> out;
    if (T <= 0) return out;
    std::vector<double> p ((size_t) T), lm ((size_t) T, 0.0);
    for (int t = 0; t < T; ++t) p[(size_t) t] = 1.0 / (1.0 + std::exp (-(double) a.section[(size_t) t]));
    // local maxima over +-2 beats' worth of frames (min_hops_per_beat 24 x 4 + 1)
    const int half = (4 * 24 + 1) / 2;
    for (int t = 0; t < T; ++t)
    {
        double mx = -std::numeric_limits<double>::infinity();
        for (int u = std::max (0, t - half); u <= std::min (T - 1, t + half); ++u) mx = std::max (mx, p[(size_t) u]);
        if (p[(size_t) t] == mx) lm[(size_t) t] = p[(size_t) t];
    }
    // peak picking: the biggest within 12 s either side, and above the average around it
    const int win = 12 * fps;
    std::vector<double> csum ((size_t) T + 1, 0.0);
    for (int t = 0; t < T; ++t) csum[(size_t) t + 1] = csum[(size_t) t] + lm[(size_t) t];
    auto sumRange = [&] (int a0, int b0) { a0 = std::clamp (a0, 0, T); b0 = std::clamp (b0, 0, T); return b0 > a0 ? csum[(size_t) b0] - csum[(size_t) a0] : 0.0; };
    std::vector<int> bounds;
    for (int t = 0; t < T; ++t)
    {
        if (lm[(size_t) t] <= 0.0) continue;
        double mx = 0.0;
        for (int u = std::max (0, t - win); u <= std::min (T - 1, t + win); ++u) mx = std::max (mx, lm[(size_t) u]);
        if (lm[(size_t) t] != mx) continue;
        const double past = sumRange (t - win, t) / win, future = sumRange (t + 1, t + 1 + win) / win;
        if (lm[(size_t) t] - 0.5 * (past + future) > 0.0) bounds.push_back (t);
    }
    std::vector<int> edges { 0 };
    for (int b : bounds) if (b > 0) edges.push_back (b);
    edges.push_back (T);
    for (size_t s = 0; s + 1 < edges.size(); ++s)
    {
        const int e0 = edges[s], e1 = edges[s + 1];
        double best = -1.0; int label = 0;
        for (int l = 0; l < numLabels; ++l)
        {
            double acc = 0.0;
            for (int t = e0; t < e1; ++t)
            {
                // softmax over labels at frame t
                double mx = -std::numeric_limits<double>::infinity();
                for (int k = 0; k < numLabels; ++k) mx = std::max (mx, (double) a.function[(size_t) k * T + (size_t) t]);
                double z = 0.0;
                for (int k = 0; k < numLabels; ++k) z += std::exp ((double) a.function[(size_t) k * T + (size_t) t] - mx);
                acc += std::exp ((double) a.function[(size_t) l * T + (size_t) t] - mx) / z;
            }
            if (acc > best) { best = acc; label = l; }
        }
        out.push_back ({ e0 / (double) fps, e1 / (double) fps, label });
    }
    return out;
}
}
