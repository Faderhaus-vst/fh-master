#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <cmath>

/** PB Master: synthetisches, ungemastertes Testmaterial in sechs Stilen (Messtest, Vorschaubilder mit PB_DEMO).
    Bewusst einfache Bausteine (Kick, Snare, Hi-Hat, Bass, Flächen, Gitarre, Zupfinstrument, Stimme, Becken),
    gemischt auf etwa -20 LUFS mit natürlicher Dynamik, damit der Assistent etwas zu tun hat. */
namespace pbm::testmaterial
{
    enum Style { edm = 0, hiphop, rock, orchestral, acoustic, jazz, numStyles };

    inline const char* styleName (int s)
    {
        static const char* n[] = { "EDM", "Hip-Hop", "Rock", "Orchestral", "Acoustic", "Jazz" };
        return n[juce::jlimit (0, numStyles - 1, s)];
    }

    /** Genre-Index (Genres.h) des Stils. */
    inline int genreOf (int s)
    {
        static const int g[] = { 2, 1, 3, 8, 6, 7 };
        return g[juce::jlimit (0, numStyles - 1, s)];
    }

    namespace detail
    {
        constexpr double twoPi = juce::MathConstants<double>::twoPi;

        inline double midiHz (double note) { return 440.0 * std::pow (2.0, (note - 69.0) / 12.0); }

        struct OnePole
        {
            double a = 0.0, z = 0.0;
            void set (double hz, double sr) { a = std::exp (-twoPi * hz / sr); }
            double lp (double x) { z = x + a * (z - x); return z; }
            double hp (double x) { return x - lp (x); }
        };

        struct Biquad
        {
            juce::IIRFilter f;
            void bandPass (double sr, double hz, double q) { f.setCoefficients (juce::IIRCoefficients::makeBandPass (sr, hz, q)); }
            void highPass (double sr, double hz) { f.setCoefficients (juce::IIRCoefficients::makeHighPass (sr, hz)); }
            void lowPass (double sr, double hz) { f.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, hz)); }
            float operator() (float x) { return f.processSingleSampleRaw (x); }
        };

        inline double saw (double phase) { return 2.0 * (phase - std::floor (phase + 0.5)); }
    }

    inline juce::AudioBuffer<float> make (int style, double sr, double seconds, int seed = 7)
    {
        using namespace detail;
        const int n = (int) (seconds * sr);
        juce::AudioBuffer<float> out (2, n);
        out.clear();
        juce::Random rng (seed + style * 101);

        const double bpm = style == edm ? 126.0 : style == hiphop ? 88.0 : style == rock ? 122.0
                         : style == acoustic ? 100.0 : style == jazz ? 132.0 : 70.0;
        const double beat = 60.0 / bpm;

        // Akkordfolge (MIDI-Grundtöne), ein Akkord je Takt
        const int roots[4] = { 45, 41, 48, 43 };

        Biquad snareBp, hatHp[2], voiceF[3], guitarLp[2], rideHp, airHp[2];
        snareBp.bandPass (sr, 1800.0, 0.7);
        for (auto& h : hatHp) h.highPass (sr, 7500.0);
        voiceF[0].bandPass (sr, 700.0, 4.0);
        voiceF[1].bandPass (sr, 1200.0, 5.0);
        voiceF[2].bandPass (sr, 2600.0, 6.0);
        for (auto& g : guitarLp) g.lowPass (sr, 6500.0);
        rideHp.highPass (sr, 5000.0);
        for (auto& a : airHp) a.highPass (sr, 9000.0);
        OnePole bassLp, padLp[2];
        bassLp.set (style == hiphop ? 180.0 : style == edm ? 160.0 : 400.0, sr);
        padLp[0].set (2200.0, sr);
        padLp[1].set (2200.0, sr);

        // Karplus-Strong-Saiten (Akustik)
        std::vector<std::vector<float>> strings (6);
        std::vector<int> stringPos (6, 0);

        double phBass = 0.0, phVoice = 0.0;
        std::array<double, 6> phPad {}, phGtr {};
        float hatEnv = 0.0f, snareEnv = 0.0f, rideEnv = 0.0f;

        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr;
            const double bt = std::fmod (t, beat);           // Zeit seit dem Schlag
            const int beatIndex = (int) (t / beat);
            const int bar = beatIndex / 4;
            const int inBar = beatIndex % 4;
            const double root = roots[bar % 4];
            const bool beatStart = (i == 0) || ((int) ((t - 1.0 / sr) / beat) != beatIndex);
            double l = 0.0, r = 0.0;

            // --- Schlagzeug ---
            if (style == edm || style == hiphop || style == rock)
            {
                const bool kickNow = style == edm ? true : style == hiphop ? (inBar == 0 || (inBar == 2 && bar % 2 == 1)) : (inBar == 0 || inBar == 2);
                if (kickNow)
                {
                    const double decay = style == hiphop ? 0.55 : 0.18;
                    const double f0 = style == hiphop ? 46.0 : 52.0;
                    const double ph = twoPi * (f0 * bt + (140.0 - f0) * 0.012 * (1.0 - std::exp (-bt / 0.012)));
                    const double k = (style == hiphop ? 0.75 : 0.85) * std::exp (-bt / decay) * std::sin (ph);
                    l += k; r += k;
                }
                if (beatStart && (inBar == 1 || inBar == 3))
                    snareEnv = 1.0f;
                const double sn = snareEnv * (0.35 * snareBp ((float) (rng.nextFloat() * 2.0f - 1.0f)) * 3.0 + 0.12 * std::sin (twoPi * 185.0 * bt));
                snareEnv *= (float) std::exp (-1.0 / (0.12 * sr));
                l += sn; r += sn;

                // Hi-Hat: 8tel (EDM: offbeat betont)
                const double eighth = beat * 0.5;
                if (std::fmod (t, eighth) < 1.0 / sr)
                    hatEnv = (style == edm && std::fmod (t, beat) > eighth * 0.5) ? 1.0f : 0.5f;
                const float noise = rng.nextFloat() * 2.0f - 1.0f;
                const double hatAmp = style == rock ? 0.35 : 0.22;
                l += hatAmp * hatEnv * hatHp[0] (noise);
                r += hatAmp * hatEnv * hatHp[1] (noise * 0.8f + 0.2f * (rng.nextFloat() * 2.0f - 1.0f));
                hatEnv *= (float) std::exp (-1.0 / (0.035 * sr));
            }

            // --- Bass ---
            if (style == edm || style == hiphop || style == rock)
            {
                const double hz = midiHz (root - 12.0);
                phBass += hz / sr;
                double b = style == hiphop ? std::sin (twoPi * phBass) : saw (phBass);
                b = bassLp.lp (b);
                const double duck = style == edm ? (1.0 - 0.8 * std::exp (-bt / 0.12)) : 1.0;
                const double amp = style == hiphop ? 0.5 : style == edm ? 0.5 : 0.28;
                l += amp * duck * b; r += amp * duck * b;
            }
            if (style == jazz)
            {
                // laufender Bass, eine Note je Schlag
                static const int walk[8] = { 0, 4, 7, 9, 12, 9, 7, 4 };
                const double hz = midiHz (root - 12.0 + walk[beatIndex % 8]);
                phBass += hz / sr;
                const double env = std::exp (-bt / 0.35);
                const double b = 0.22 * env * (std::sin (twoPi * phBass) + 0.4 * std::sin (2.0 * twoPi * phBass));
                l += b; r += b;
            }

            // --- Flächen / Streicher ---
            if (style == edm || style == orchestral || style == jazz)
            {
                const int chord[3] = { 0, 4, 7 };
                const double swell = style == orchestral ? 0.25 + 0.75 * std::pow (0.5 + 0.5 * std::sin (twoPi * t / 7.0), 2.0) : 1.0;
                double pl = 0.0, pr = 0.0;
                for (int v = 0; v < 6; ++v)
                {
                    const double hz = midiHz (root + 12.0 + chord[v % 3] + (style == orchestral ? -12.0 * (v / 3) : 0.0)) * (1.0 + 0.003 * (v - 2.5));
                    phPad[(size_t) v] += hz / sr;
                    const double s = style == jazz ? (std::sin (twoPi * phPad[(size_t) v]) + 0.5 * std::sin (2.0 * twoPi * phPad[(size_t) v]) + 0.25 * std::sin (3.0 * twoPi * phPad[(size_t) v])) * std::exp (-bt / 0.6) : saw (phPad[(size_t) v]);
                    (v % 2 == 0 ? pl : pr) += s;
                }
                const double amp = style == orchestral ? 0.22 : style == jazz ? 0.15 : 0.10;
                l += amp * swell * padLp[0].lp (pl);
                r += amp * swell * padLp[1].lp (pr);
            }

            // --- Verzerrte Gitarre (Rock), links und rechts eigene Spur ---
            if (style == rock)
            {
                const int chord[3] = { 0, 7, 12 };
                for (int side = 0; side < 2; ++side)
                {
                    double g = 0.0;
                    for (int v = 0; v < 3; ++v)
                    {
                        auto& ph = phGtr[(size_t) (side * 3 + v)];
                        ph += midiHz (root + chord[v]) * (1.0 + 0.004 * (side - 0.5)) / sr;
                        g += saw (ph);
                    }
                    g = std::tanh (4.0 * g) * 0.45;
                    const double palm = 0.6 + 0.4 * std::exp (-std::fmod (t, beat * 0.5) / 0.1);
                    (side == 0 ? l : r) += guitarLp[side] ((float) (g * palm));
                }
            }

            // --- Zupfinstrument (Akustik): Schlag je Viertel ---
            if (style == acoustic)
            {
                if (beatStart)
                {
                    const int chord[6] = { 0, 7, 12, 16, 19, 24 };
                    for (int s = 0; s < 6; ++s)
                    {
                        const int len = juce::jmax (2, (int) (sr / midiHz (root + chord[s])));
                        strings[(size_t) s].assign ((size_t) len, 0.0f);
                        for (auto& x : strings[(size_t) s]) x = (rng.nextFloat() * 2.0f - 1.0f) * 0.5f;
                        stringPos[(size_t) s] = 0;
                    }
                }
                double pl = 0.0, pr = 0.0;
                for (int s = 0; s < 6; ++s)
                {
                    auto& buf = strings[(size_t) s];
                    if (buf.empty()) continue;
                    auto& p = stringPos[(size_t) s];
                    const int next = (p + 1) % (int) buf.size();
                    const float y = buf[(size_t) p];
                    buf[(size_t) p] = 0.497f * (buf[(size_t) p] + buf[(size_t) next]);
                    p = next;
                    (s % 2 == 0 ? pl : pr) += y;
                }
                l += 0.45 * (pl + 0.4 * pr);
                r += 0.45 * (pr + 0.4 * pl);
            }

            // --- Stimme (Mitte) in Pop-artigen Stilen ---
            if (style == hiphop || style == acoustic || style == rock)
            {
                const double vib = 1.0 + 0.01 * std::sin (twoPi * 5.5 * t);
                const double hz = midiHz (root + 24.0 + ((beatIndex / 2) % 3) * 2.0) * vib;
                phVoice += hz / sr;
                const float src = (float) saw (phVoice);
                const double phrase = (std::fmod (t, beat * 8.0) < beat * 6.0) ? 1.0 : 0.0;
                const double v = phrase * 0.6 * (voiceF[0] (src) + 0.7 * voiceF[1] (src) + 0.4 * voiceF[2] (src));
                l += v; r += v;
            }

            // --- Becken (Jazz, Swing-Achtel) ---
            if (style == jazz)
            {
                const double sw = std::fmod (t, beat);
                if (sw < 1.0 / sr || std::abs (sw - beat * 0.66) < 0.5 / sr)
                    rideEnv = 1.0f;
                const double ride = rideEnv * rideHp ((float) (rng.nextFloat() * 2.0f - 1.0f)) * 0.06;
                rideEnv *= (float) std::exp (-1.0 / (0.25 * sr));
                l += ride * 0.8; r += ride;
            }

            // Orchester: etwas Raum (Seite) und Luft
            if (style == orchestral)
            {
                const float noise = rng.nextFloat() * 2.0f - 1.0f;
                l += 0.004 * airHp[0] (noise);
                r += 0.004 * airHp[1] (-noise);
            }

            out.setSample (0, i, (float) l);
            out.setSample (1, i, (float) r);
        }

        // auf etwa -20 dB RMS bringen (Mischpegel vor dem Mastering)
        double e = 0.0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
                e += (double) out.getSample (ch, i) * out.getSample (ch, i);
        const double rms = std::sqrt (e / (2.0 * juce::jmax (1, n)));
        if (rms > 0.0)
            out.applyGain ((float) (0.1 / rms));
        return out;
    }
}
