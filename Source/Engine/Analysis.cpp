#include "Analysis.h"
#include "Modules/max/Loudness.h"
#include "Modules/max/TruePeak.h"

using namespace juce;

namespace pbm
{
    double pointHz (int i) noexcept
    {
        return 20.0 * std::pow (1000.0, (double) i / (double) (numPoints - 1));
    }

    int pointNear (double hz) noexcept
    {
        return jlimit (0, numPoints - 1, roundToInt (std::log (jmax (20.0, hz) / 20.0) / std::log (1000.0) * (numPoints - 1)));
    }

    float curveMean (const Curve& c, double loHz, double hiHz) noexcept
    {
        double s = 0.0;
        int n = 0;
        for (int i = 0; i < numPoints; ++i)
            if (pointHz (i) >= loHz && pointHz (i) <= hiHz)
            {
                s += c[(size_t) i];
                ++n;
            }
        return n > 0 ? (float) (s / n) : 0.0f;
    }

    void normaliseCurve (Curve& c) noexcept
    {
        const float m = curveMean (c, 100.0, 5000.0);
        for (auto& v : c)
            v -= m;
    }

    float Features::band (int index) const noexcept
    {
        static const double edges[numBands + 1] = { 20.0, 60.0, 250.0, 800.0, 3000.0, 8000.0, 20000.0 };
        const int b = jlimit (0, numBands - 1, index);
        return curveMean (tonal, edges[b], edges[b + 1]);
    }

    void binsToCurve (const std::vector<double>& power, int fftSize, double sampleRate, double octaves, Curve& out)
    {
        const int bins = fftSize / 2;
        const double binHz = sampleRate / fftSize;
        // kumulierte Summe für schnelle Bereichsmittel
        std::vector<double> cum ((size_t) bins + 1, 0.0);
        for (int k = 0; k < bins; ++k)
            cum[(size_t) k + 1] = cum[(size_t) k] + power[(size_t) k];

        const double half = std::pow (2.0, octaves * 0.5);
        for (int i = 0; i < numPoints; ++i)
        {
            const double hz = pointHz (i);
            const double lo = hz / half, hi = jmin (hz * half, sampleRate * 0.5);
            int k0 = jlimit (1, bins - 1, (int) std::floor (lo / binHz));
            int k1 = jlimit (k0 + 1, bins, (int) std::ceil (hi / binHz));
            const double mean = (cum[(size_t) k1] - cum[(size_t) k0]) / (double) (k1 - k0);
            // Leistung je Hz * Frequenz = Leistung je Oktave (bis auf eine Konstante): rosa bezogen
            out[(size_t) i] = (float) (10.0 * std::log10 (jmax (1.0e-20, mean * hz)));
        }
    }

    //==============================================================================
    LiveSpectrum::LiveSpectrum() : work ((size_t) size * 2, 0.0f) { smoothed.fill (-120.0f); }

    void LiveSpectrum::update (const float* samples, double sampleRate, float decay)
    {
        std::fill (work.begin(), work.end(), 0.0f);
        std::copy (samples, samples + size, work.begin());
        window.multiplyWithWindowingTable (work.data(), (size_t) size);
        fft.performFrequencyOnlyForwardTransform (work.data(), true);
        std::vector<double> power ((size_t) size / 2);
        const double norm = 4.0 / ((double) size * size);   // Hann-Fenster grob ausgeglichen
        for (int k = 0; k < size / 2; ++k)
            power[(size_t) k] = (double) work[(size_t) k] * work[(size_t) k] * norm;
        Curve c {};
        binsToCurve (power, size, sampleRate, 1.0 / 3.0, c);
        for (int i = 0; i < numPoints; ++i)
        {
            const float v = c[(size_t) i] - 30.0f;   // rosa bezogen: Pegel in eine anzeigbare Lage
            smoothed[(size_t) i] = smoothed[(size_t) i] < -110.0f ? v : decay * smoothed[(size_t) i] + (1.0f - decay) * v;
        }
    }

    //==============================================================================
    namespace
    {
        /** Tempo aus einer Onset-Hüllkurve (Abtastrate fps): Autokorrelation 60..180 BPM, Oktavfehler gedämpft. */
        void tempoFromOnsets (const std::vector<float>& onset, double fps, float& bpm, float& pulse)
        {
            bpm = 0.0f;
            pulse = 0.0f;
            const int n = (int) onset.size();
            if (n < (int) (fps * 4.0))
                return;
            double mean = 0.0;
            for (auto v : onset) mean += v;
            mean /= n;
            std::vector<double> x ((size_t) n);
            double energy = 0.0;
            for (int i = 0; i < n; ++i)
            {
                x[(size_t) i] = onset[(size_t) i] - mean;
                energy += x[(size_t) i] * x[(size_t) i];
            }
            if (energy <= 1.0e-12)
                return;

            const auto ac = [&] (int lag)
            {
                double s = 0.0;
                for (int i = lag; i < n; ++i)
                    s += x[(size_t) i] * x[(size_t) i - lag];
                return s / energy * (double) n / (double) (n - lag);
            };

            double best = -1.0;
            int bestLag = 0;
            const int lagMin = (int) std::floor (fps * 60.0 / 180.0), lagMax = (int) std::ceil (fps * 60.0 / 70.0);
            for (int lag = lagMin; lag <= lagMax && lag < n / 2; ++lag)
            {
                // Grundschlag plus doppelte Periode (Takt) zählt mit, Bevorzugung 90-140 BPM (Gauß um 115)
                const double b = 60.0 * fps / lag;
                const double prior = std::exp (-0.5 * std::pow (std::log2 (b / 115.0) / 0.9, 2.0));
                const double score = (ac (lag) + 0.5 * (2 * lag < n / 2 ? ac (2 * lag) : 0.0)) * (0.6 + 0.4 * prior);
                if (score > best)
                {
                    best = score;
                    bestLag = lag;
                }
            }
            if (bestLag > 0)
            {
                bpm = (float) (60.0 * fps / bestLag);
                pulse = (float) jlimit (0.0, 1.0, ac (bestLag));
            }
        }
    }

    Features analyse (const AudioBuffer<float>& audio, double sampleRate)
    {
        Features f;
        const int n = audio.getNumSamples();
        if (n < (int) (sampleRate * 1.0))
            return f;
        const int numCh = jmin (2, audio.getNumChannels());
        const float* l = audio.getReadPointer (0);
        const float* r = audio.getReadPointer (numCh > 1 ? 1 : 0);

        // Lautheit + True Peak + Kurzzeitwerte (alle 100 ms)
        pbm_max::LoudnessMeter meter;
        meter.prepare (sampleRate);
        pbm_max::PeakInterpolator tp[2];
        for (auto& t : tp)
            t.prepare (4, 8, false);
        std::vector<float> shortTerm;
        float peak = 0.0f;
        const int hop = (int) (sampleRate * 0.1);
        for (int start = 0; start < n; start += hop)
        {
            const int len = jmin (hop, n - start);
            const float* ptrs[2] = { l + start, r + start };
            meter.process (ptrs, 2, len);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < len; ++i)
                    peak = jmax (peak, std::abs (tp[c].push (ptrs[c][i])));
            if (start >= (int) (sampleRate * 3.0))
                shortTerm.push_back (meter.shortTerm.load());
        }
        f.integratedLufs = meter.integrated.load();
        f.truePeakDb = Decibels::gainToDecibels (peak, -100.0f);
        f.plrDb = f.truePeakDb - f.integratedLufs;
        if (! shortTerm.empty())
        {
            std::vector<float> st;
            for (auto v : shortTerm)
                if (v > f.integratedLufs - 20.0f && v > -70.0f)
                    st.push_back (v);
            if (! st.empty())
            {
                std::sort (st.begin(), st.end());
                f.shortTermMaxLufs = st.back();
                f.lraLu = st[(size_t) (0.95 * (st.size() - 1))] - st[(size_t) (0.10 * (st.size() - 1))];
            }
        }

        // Spektrum (Mitte, Seite) und Onset-Fluss
        constexpr int order = 13, size = 1 << order, half = size / 2;
        dsp::FFT fft (order);
        dsp::WindowingFunction<float> window ((size_t) size, dsp::WindowingFunction<float>::hann);
        std::vector<double> powMid ((size_t) half, 0.0), powSide ((size_t) half, 0.0);
        std::vector<float> wm ((size_t) size * 2), ws ((size_t) size * 2);
        int frames = 0;
        for (int start = 0; start + size <= n; start += size / 2)
        {
            std::fill (wm.begin(), wm.end(), 0.0f);
            std::fill (ws.begin(), ws.end(), 0.0f);
            for (int i = 0; i < size; ++i)
            {
                wm[(size_t) i] = 0.5f * (l[start + i] + r[start + i]);
                ws[(size_t) i] = 0.5f * (l[start + i] - r[start + i]);
            }
            window.multiplyWithWindowingTable (wm.data(), (size_t) size);
            window.multiplyWithWindowingTable (ws.data(), (size_t) size);
            fft.performFrequencyOnlyForwardTransform (wm.data(), true);
            fft.performFrequencyOnlyForwardTransform (ws.data(), true);
            for (int k = 0; k < half; ++k)
            {
                powMid[(size_t) k] += (double) wm[(size_t) k] * wm[(size_t) k];
                powSide[(size_t) k] += (double) ws[(size_t) k] * ws[(size_t) k];
            }
            ++frames;
        }
        if (frames == 0)
            return f;

        std::vector<double> powAll ((size_t) half);
        for (int k = 0; k < half; ++k)
            powAll[(size_t) k] = powMid[(size_t) k] + powSide[(size_t) k];
        binsToCurve (powAll, size, sampleRate, 1.0 / 3.0, f.tonal);
        normaliseCurve (f.tonal);
        f.vocalDb = curveMean (f.tonal, 1000.0, 4000.0);

        const auto sumRange = [&] (const std::vector<double>& p, double lo, double hi)
        {
            double s = 0.0;
            const double binHz = sampleRate / size;
            for (int k = jmax (1, (int) (lo / binHz)); k < jmin (half, (int) (hi / binHz)); ++k)
                s += p[(size_t) k];
            return s;
        };
        f.widthDb = (float) (10.0 * std::log10 (jmax (1.0e-12, sumRange (powSide, 150.0, 16000.0)) / jmax (1.0e-12, sumRange (powMid, 150.0, 16000.0))));
        f.lowWidthDb = (float) (10.0 * std::log10 (jmax (1.0e-12, sumRange (powSide, 20.0, 150.0)) / jmax (1.0e-12, sumRange (powMid, 20.0, 150.0))));
        f.widthDb = jlimit (-40.0f, 10.0f, f.widthDb);
        f.lowWidthDb = jlimit (-40.0f, 10.0f, f.lowWidthDb);

        double sLR = 0.0, sLL = 0.0, sRR = 0.0;
        for (int i = 0; i < n; ++i)
        {
            sLR += (double) l[i] * r[i];
            sLL += (double) l[i] * l[i];
            sRR += (double) r[i] * r[i];
        }
        f.correlation = (float) (sLR / jmax (1.0e-12, std::sqrt (sLL * sRR)));

        // Onsets: Spektralfluss auf kurzen Fenstern (1024, Hop 512) in Bändern, positive Änderung
        {
            constexpr int o2 = 10, s2 = 1 << o2, h2 = s2 / 2;
            dsp::FFT f2 (o2);
            dsp::WindowingFunction<float> w2 ((size_t) s2, dsp::WindowingFunction<float>::hann);
            std::vector<float> buf ((size_t) s2 * 2), prev ((size_t) h2, 0.0f);
            std::vector<float> flux, lowFlux;
            const double fps = sampleRate / h2;
            for (int start = 0; start + s2 <= n; start += h2)
            {
                std::fill (buf.begin(), buf.end(), 0.0f);
                for (int i = 0; i < s2; ++i)
                    buf[(size_t) i] = 0.5f * (l[start + i] + r[start + i]);
                w2.multiplyWithWindowingTable (buf.data(), (size_t) s2);
                f2.performFrequencyOnlyForwardTransform (buf.data(), true);
                double s = 0.0, low = 0.0;
                const int lowBins = jmax (2, (int) (200.0 / (sampleRate / s2)));
                for (int k = 1; k < h2; ++k)
                {
                    const float mag = std::log1p (100.0f * buf[(size_t) k]);
                    const float d = jmax (0.0f, mag - prev[(size_t) k]);
                    s += d;
                    if (k <= lowBins)
                        low += d;
                    prev[(size_t) k] = mag;
                }
                flux.push_back ((float) s);
                lowFlux.push_back ((float) low);
            }
            // Spitzen zählen (über gleitendem Mittel)
            int onsets = 0;
            const int win = jmax (1, (int) (fps * 0.25));
            for (int i = 1; i + 1 < (int) flux.size(); ++i)
            {
                double m = 0.0;
                int c = 0;
                for (int j = jmax (0, i - win); j < jmin ((int) flux.size(), i + win); ++j, ++c)
                    m += flux[(size_t) j];
                m /= jmax (1, c);
                if (flux[(size_t) i] > 1.5 * m && flux[(size_t) i] >= flux[(size_t) i - 1] && flux[(size_t) i] > flux[(size_t) i + 1])
                    ++onsets;
            }
            f.onsetsPerSecond = (float) (onsets / (n / sampleRate));
            // Tempo: Hüllkurve aus allem plus dem tiefen Band (Kick) - beide auf gleiches Mittel gebracht
            double mAll = 0.0, mLow = 0.0;
            for (size_t i = 0; i < flux.size(); ++i) { mAll += flux[i]; mLow += lowFlux[i]; }
            std::vector<float> env (flux.size());
            const double kLow = mLow > 1.0e-9 ? mAll / mLow : 0.0;
            for (size_t i = 0; i < flux.size(); ++i)
                env[i] = (float) (flux[i] + 1.5 * kLow * lowFlux[i]);
            // leicht glätten (3 Frames): schmale Spitzen + nicht ganzzahlige Periode würden sonst falsche Vielfache bevorzugen
            for (int pass = 0; pass < 2; ++pass)
            {
                auto copy = env;
                for (size_t i = 1; i + 1 < env.size(); ++i)
                    env[i] = 0.25f * copy[i - 1] + 0.5f * copy[i] + 0.25f * copy[i + 1];
            }
            tempoFromOnsets (env, fps, f.tempoBpm, f.pulse);
        }

        f.seconds = n / sampleRate;
        f.valid = f.integratedLufs > -70.0f;
        return f;
    }
}
