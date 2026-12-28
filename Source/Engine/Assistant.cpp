#include "Assistant.h"
#include "../MasterDsp.h"
#include "Modules/eq/Eq2Dsp.h"

using namespace juce;

namespace pbm
{
    namespace
    {
        const float intensityScale[5] = { 0.35f, 0.55f, 0.75f, 1.0f, 1.3f };

        // Klangtreue: so weit darf die fertige Kette die Tonbalance des Mixes höchstens verschieben (dB, 40 Hz..14 kHz)
        // und so weit die Breite (dB Seite zu Mitte). Bis "Ausgewogen" bleibt der Mix, wie er ist - nur klarer und lauter.
        const float toneLimitDb[5] = { 0.5f, 1.0f, 1.5f, 3.0f, 6.0f };
        const float widthLimitDb[5] = { 0.0f, 0.0f, 0.0f, 3.0f, 6.0f };
        // Klangtreue Stufen, nach dem Hörvergleich 26.12.2026: Anschlag von Kick und Bass (Low End, Contrast in %)
        // und sanft offenere Seiten (Stereo, Breite in % ab 1 kHz, darunter gut die Hälfte)
        const float punchContrast[3] = { 0.0f, 12.0f, 22.0f };
        const float openWidth[3] = { 0.0f, 9.0f, 18.0f };
        constexpr int reshapeFrom = 3;   // erst ab "Kräftig": Module, die den Mix umbauen (Rebalance, Low End und Breite nach Ziel, Stabilizer, Sättigung)

        int typeOf (const char* id) { return moduleIndex (id); }

        void setValue (Proposal& p, const char* module, const char* param, float v)
        {
            const int t = typeOf (module);
            const auto& m = modules()[(size_t) t];
            const int i = m.indexOf (param);
            jassert (i >= 0);
            if (i >= 0)
            {
                const auto& spec = m.params[(size_t) i];
                p.values[(size_t) t][(size_t) i] = jlimit (spec.min, spec.max, v);
            }
        }

        float bandMean (const Curve& c, int b)
        {
            static const double edges[Features::numBands + 1] = { 20.0, 60.0, 250.0, 800.0, 3000.0, 8000.0, 20000.0 };
            return curveMean (c, edges[b], edges[b + 1]);
        }

        /** Löst A x = b (n x n) per Gauß mit Pivotsuche. */
        template <int N>
        bool solve (std::array<std::array<double, N>, N> a, std::array<double, N> b, std::array<double, N>& x)
        {
            for (int col = 0; col < N; ++col)
            {
                int piv = col;
                for (int r = col + 1; r < N; ++r)
                    if (std::abs (a[(size_t) r][(size_t) col]) > std::abs (a[(size_t) piv][(size_t) col]))
                        piv = r;
                if (std::abs (a[(size_t) piv][(size_t) col]) < 1.0e-12)
                    return false;
                std::swap (a[(size_t) piv], a[(size_t) col]);
                std::swap (b[(size_t) piv], b[(size_t) col]);
                for (int r = 0; r < N; ++r)
                {
                    if (r == col) continue;
                    const double f = a[(size_t) r][(size_t) col] / a[(size_t) col][(size_t) col];
                    for (int c = col; c < N; ++c)
                        a[(size_t) r][(size_t) c] -= f * a[(size_t) col][(size_t) c];
                    b[(size_t) r] -= f * b[(size_t) col];
                }
            }
            for (int i = 0; i < N; ++i)
                x[(size_t) i] = b[(size_t) i] / a[(size_t) i][(size_t) i];
            return true;
        }

        //==============================================================================
        // EQ: 6 Bänder fest (Low Shelf, 4 Bell, High Shelf) + sanfter Low Cut bei 22 Hz
        struct EqBandDef { int type; float hz, q; };
        const EqBandDef eqDefs[6] = { { 1, 90.0f, 0.7f }, { 0, 220.0f, 0.8f }, { 0, 600.0f, 0.8f },
                                      { 0, 1800.0f, 0.8f }, { 0, 4500.0f, 0.8f }, { 2, 7500.0f, 0.7f } };

        std::array<float, 6> fitEq (const Curve& desired, double sr, float maxGain)
        {
            constexpr int N = 6;
            // Basis: Antwort je Band bei +1 dB (für Glocken/Regale in dB nahezu linear im Gain)
            std::array<Curve, N> basis {};
            for (int b = 0; b < N; ++b)
            {
                pbm_eq::Eq2Dsp::Band band;
                band.used = true;
                band.type = (pbm_eq::Eq2Dsp::Type) eqDefs[b].type;
                band.freqHz = eqDefs[b].hz;
                band.q = eqDefs[b].q;
                band.gainDb = 6.0f;
                for (int i = 0; i < numPoints; ++i)
                    basis[(size_t) b][(size_t) i] = (float) (20.0 * std::log10 (jmax (1.0e-9, std::abs (pbm_eq::Eq2Dsp::bandResponse (band, 6.0, pointHz (i), sr))))) / 6.0f;
            }
            std::array<std::array<double, N>, N> a {};
            std::array<double, N> rhs {}, g {};
            for (int i = 0; i < numPoints; ++i)
            {
                const double hz = pointHz (i);
                if (hz < 30.0 || hz > 16000.0)
                    continue;
                for (int r = 0; r < N; ++r)
                {
                    rhs[(size_t) r] += basis[(size_t) r][(size_t) i] * desired[(size_t) i];
                    for (int c = 0; c < N; ++c)
                        a[(size_t) r][(size_t) c] += basis[(size_t) r][(size_t) i] * basis[(size_t) c][(size_t) i];
                }
            }
            for (int r = 0; r < N; ++r)
                a[(size_t) r][(size_t) r] += 0.3;   // Regularisierung: kleine Gains bevorzugen
            std::array<float, 6> out {};
            if (solve<N> (a, rhs, g))
                for (int b = 0; b < N; ++b)
                    out[(size_t) b] = jlimit (-maxGain, maxGain, (float) g[(size_t) b]);
            return out;
        }

        /** Bandspitzen (dBFS, 95. Perzentil der 10-ms-Spitzen) für 4 Bänder an x1..x3. */
        std::array<float, 4> bandPeaks (const AudioBuffer<float>& audio, double sr, const std::array<float, 3>& x)
        {
            std::array<dsp::LinkwitzRileyFilter<float>, 3> split;
            dsp::ProcessSpec spec { sr, 512, 2 };
            for (int i = 0; i < 3; ++i)
            {
                split[(size_t) i].setType (dsp::LinkwitzRileyFilterType::lowpass);
                split[(size_t) i].setCutoffFrequency (x[(size_t) i]);
                split[(size_t) i].prepare (spec);
            }
            const int n = audio.getNumSamples(), win = jmax (1, (int) (sr * 0.01));
            std::array<std::vector<float>, 4> peaks;
            std::array<float, 4> cur {};
            for (int i = 0; i < n; ++i)
            {
                std::array<float, 4> band {};
                for (int ch = 0; ch < 2; ++ch)
                {
                    float rest = audio.getSample (jmin (ch, audio.getNumChannels() - 1), i);
                    for (int s = 0; s < 3; ++s)
                    {
                        float lo = 0.0f, hi = 0.0f;
                        split[(size_t) s].processSample (ch, rest, lo, hi);
                        band[(size_t) s] = jmax (band[(size_t) s], std::abs (lo));
                        rest = hi;
                    }
                    band[3] = jmax (band[3], std::abs (rest));
                }
                for (int b = 0; b < 4; ++b)
                    cur[(size_t) b] = jmax (cur[(size_t) b], band[(size_t) b]);
                if ((i + 1) % win == 0)
                    for (int b = 0; b < 4; ++b)
                    {
                        peaks[(size_t) b].push_back (Decibels::gainToDecibels (cur[(size_t) b], -100.0f));
                        cur[(size_t) b] = 0.0f;
                    }
            }
            std::array<float, 4> out {};
            for (int b = 0; b < 4; ++b)
            {
                auto& v = peaks[(size_t) b];
                if (v.empty()) { out[(size_t) b] = -100.0f; continue; }
                std::sort (v.begin(), v.end());
                out[(size_t) b] = v[(size_t) (0.95 * (v.size() - 1))];
            }
            return out;
        }

        void add (Proposal& p, const String& key, StringArray args = {})
        {
            p.summary.push_back ({ key, args });
        }

        String fmt (float v, int decimals = 1)
        {
            return String (v, decimals);
        }
    }

    //==============================================================================
    bool tonePointCounts (const Features& mix, int point) noexcept
    {
        return pointHz (point) >= 40.0 && pointHz (point) <= 14000.0
            && mix.tonal[(size_t) point] > *std::max_element (mix.tonal.begin(), mix.tonal.end()) - 25.0f;
    }

    Curve airLift (const Features& mix, const Target& t, int intensity) noexcept
    {
        // Verlauf nach dem Hörvergleich 26.12.2026 (Hip-Hop, Referenz-Mastering): Mitten unberührt, Präsenz leicht, Luft deutlich
        static const float hz[7] = { 2000.0f, 3150.0f, 5000.0f, 8000.0f, 10000.0f, 12500.0f, 20000.0f };
        static const float db[7] = { 0.0f, 0.9f, 1.4f, 2.6f, 3.3f, 4.0f, 4.0f };
        static const float amount[5] = { 0.35f, 0.65f, 1.0f, 1.0f, 1.0f };
        // Fehlen dem Mix gegen das Ziel Höhen? Ab 0,5 dB darunter voll, ab 2,5 dB darüber gar nicht
        const float missing = curveMean (t.tonal, 4000.0, 14000.0) - curveMean (mix.tonal, 4000.0, 14000.0);
        const float scale = amount[jlimit (0, 4, intensity)] * jlimit (0.0f, 1.0f, (missing + 2.5f) / 3.0f);
        Curve c {};
        for (int i = 0; i < numPoints; ++i)
        {
            const float f = (float) pointHz (i);
            float v = f >= hz[6] ? db[6] : 0.0f;
            for (int s = 0; s < 6; ++s)
                if (f >= hz[s] && f < hz[s + 1])
                    v = jmap (std::log (f / hz[s]) / std::log (hz[s + 1] / hz[s]), db[s], db[s + 1]);
            c[(size_t) i] = scale * v;
        }
        return c;
    }

    float targetLufsFor (const Target& t, Loudness l, float customLufs) noexcept
    {
        switch (l)
        {
            case Loudness::fullScale: return t.fullScaleLufs;
            case Loudness::custom:    return jlimit (-30.0f, -4.0f, customLufs);
            case Loudness::loud:      return -9.0f;
            case Loudness::club:      return -6.0f;
            case Loudness::streaming:
            default:                  return -14.0f;
        }
    }

    AudioBuffer<float> render (const AudioBuffer<float>& audio, double sr, const std::vector<int>& order,
                               const std::array<std::vector<float>, maxModules>& values)
    {
        auto dspHeap = std::make_unique<MasterDsp>();   // grosses Objekt (Kette + Messpuffer): nicht auf den Stack
        auto& dsp = *dspHeap;
        dsp.chain.setOffline (true);
        ChainState st;
        st.count = (int) order.size();
        for (size_t i = 0; i < order.size(); ++i)
        {
            const int t = order[i];
            dsp.chain.ensure (t);
            st.order[i] = t;
            st.active[(size_t) t] = true;
            st.values[(size_t) t] = values[(size_t) t].data();
        }
        constexpr int block = 512;
        dsp.prepare (sr, block, 2);
        AudioBuffer<float> out (2, audio.getNumSamples());
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, 0, audio, jmin (ch, audio.getNumChannels() - 1), 0, audio.getNumSamples());
        MasterDsp::Settings s;
        for (int start = 0; start < out.getNumSamples(); start += block)
        {
            const int n = jmin (block, out.getNumSamples() - start);
            AudioBuffer<float> part (out.getArrayOfWritePointers(), 2, start, n);
            dsp.process (part, s, st);
        }
        // Latenz abschneiden, damit die Messung nur das echte Signal sieht
        const int lat = jlimit (0, out.getNumSamples() - 1, dsp.getLatency());
        AudioBuffer<float> trimmed (2, out.getNumSamples() - lat);
        for (int ch = 0; ch < 2; ++ch)
            trimmed.copyFrom (ch, 0, out, ch, lat, trimmed.getNumSamples());
        return trimmed;
    }

    namespace
    {
        /** Lautheits-Strecke bis 2026-12 (Maximizer allein, Soft Clip im Maximizer) - nur noch für den Vergleich im Messtest. */
        Proposal finishClassic (Proposal& p, const AudioBuffer<float>& capture, double sr, const AssistantOptions& o, const Features& f,
                                const Target& t, float k, bool fullScale, std::vector<int>& order, const std::function<bool()>& shouldExit)
        {
            const int mx = typeOf ("max");
            order.push_back (mx);
            setValue (p, "max", "mode", 1.0f);
            setValue (p, "max", "output", p.ceilingDb);
            setValue (p, "max", "truepeak", fullScale ? 0.0f : 1.0f);
            setValue (p, "max", "character", 5.0f);
            if (o.intensity >= 3)
                setValue (p, "max", "softclip", 10.0f * k);
            if (fullScale || p.targetLufs > -10.0f)
            {
                setValue (p, "max", "character", 3.0f);
                setValue (p, "max", "softclip", jmax (30.0f, 10.0f * k));
            }
            if (o.intensity >= 3 && f.plrDb > t.plrDb)
                setValue (p, "max", "upward", 1.0f * k);
            p.order = order;
            float u = p.targetLufs - f.integratedLufs, uPrev = 0.0f, lufsPrev = 0.0f;
            bool hasPrev = false;
            AudioBuffer<float> out;
            for (int pass = 0; pass < 8; ++pass)
            {
                if (shouldExit && shouldExit())
                    return {};
                u = jlimit (o.useEq ? -24.0f : 0.0f, 24.0f, u);
                setValue (p, "max", "gain", jmax (0.0f, u));
                if (o.useEq)
                    setValue (p, "eq", "output", jmin (0.0f, u));
                out = render (capture, sr, p.order, p.values);
                const auto lufs = analyse (out, sr).integratedLufs;
                ++p.passes;
                const float err = p.targetLufs - lufs;
                if (std::abs (err) <= 0.3f)
                    break;
                float slope = 0.8f;
                if (hasPrev && std::abs (u - uPrev) > 0.05f)
                    slope = jlimit (0.08f, 1.2f, (lufs - lufsPrev) / (u - uPrev));
                uPrev = u; lufsPrev = lufs; hasPrev = true;
                if (u >= 24.0f && err > 0.0f)
                    break;
                u += jlimit (-12.0f, 12.0f, err / slope);
            }
            p.after = analyse (out, sr);
            add (p, "as.loudness", { fmt (f.integratedLufs), fmt (p.targetLufs) });
            if (p.after.integratedLufs < p.targetLufs - 0.5f)
                add (p, "as.loudnessLimit", { fmt (p.after.integratedLufs) });
            p.valid = true;
            return p;
        }
    }

    Proposal propose (const AudioBuffer<float>& capture, double sr, const AssistantOptions& o, const std::function<bool()>& shouldExit)
    {
        Proposal p;
        p.before = analyse (capture, sr);
        if (! p.before.valid)
            return p;
        const auto& f = p.before;
        p.detection = detectGenre (f);

        if (o.customTarget != nullptr)
        {
            p.target = *o.customTarget;
            p.genre = -1;
            add (p, "as.targetCustom", { p.target.nameKey });
        }
        else
        {
            p.genre = isPositiveAndBelow (o.genre, numGenres) ? o.genre : jmax (0, p.detection.best);
            p.target = genreTargets()[(size_t) p.genre];
            if (o.genre < 0)
                add (p, "as.genreDetected", { p.target.nameKey, String (roundToInt (100.0f * p.detection.score[(size_t) p.genre])) });
            else
                add (p, "as.genreChosen", { p.target.nameKey });
        }
        const auto& t = p.target;
        const int level = jlimit (0, 4, o.intensity);
        const float k = intensityScale[level];
        const float toneLimit = toneLimitDb[level];
        const bool reshape = level >= reshapeFrom;
        p.targetLufs = targetLufsFor (t, o.loudness, o.customLufs);
        // Ein Master wird nie leiser als der Mix. Nur ein selbst eingestelltes Ziel darf auch darunter liegen.
        if (o.loudness != Loudness::custom && ! o.classicLoudness)
            p.targetLufs = jmax (p.targetLufs, f.integratedLufs);
        const bool fullScale = o.loudness == Loudness::fullScale;
        p.ceilingDb = fullScale ? -0.1f : -1.0f;
        // Messtest: dichtere Multiband-Einstellung bei lauten Zielen (tuning.density). Gemessen ohne Vorteil
        // bei gleicher Lautheit (mehr Verzerrung), daher im Standard aus.
        const float push = o.classicLoudness ? 0.0f : jmax (0.0f, o.tuning.density);

        for (int m = 0; m < numModules(); ++m)
            p.values[(size_t) m] = modules()[(size_t) m].defaults();

        //--- Tonbalance --------------------------------------------------------------------
        Curve diff {};
        for (int i = 0; i < numPoints; ++i)
            diff[(size_t) i] = t.tonal[(size_t) i] - f.tonal[(size_t) i];
        // Glätten (2/3 Oktave), Korridor abziehen (innerhalb der Toleranz nichts tun)
        Curve desired {};
        const Curve air = airLift (f, t, level);
        const int span = jmax (1, roundToInt (numPoints / 30.0 * 2.0 / 3.0));
        for (int i = 0; i < numPoints; ++i)
        {
            double s = 0.0; int c = 0;
            for (int j = jmax (0, i - span); j <= jmin (numPoints - 1, i + span); ++j, ++c)
                s += diff[(size_t) j];
            const float d = (float) (s / c);
            const float dead = t.toleranceDb * (reshape ? 0.6f : 1.0f);
            desired[(size_t) i] = jlimit (-toneLimit, toneLimit, k * (d - jlimit (-dead, dead, d)));
            // Offenheit: nicht auf eine Anhebung obendrauf, nur bis zu ihrer Höhe; eine gewollte Absenkung bleibt erhalten
            desired[(size_t) i] = desired[(size_t) i] > 0.0f ? jmax (desired[(size_t) i], air[(size_t) i]) : desired[(size_t) i] + air[(size_t) i];
        }

        // Befund je Band für die Zusammenfassung
        {
            static const char* names[Features::numBands] = { "sub", "bass", "lowmid", "mid", "presence", "air" };
            int findings = 0;
            for (int b = 0; b < Features::numBands; ++b)
            {
                const float d = f.band (b) - bandMean (t.tonal, b);   // > 0: zu stark
                const float tol = t.toleranceDb + (b == 0 ? 2.0f : 0.0f);
                if (std::abs (d) > tol)
                {
                    add (p, "as." + String (names[b]) + (d > 0 ? ".high" : ".low") + (std::abs (d) > tol + 3.0f ? "2" : "1"));
                    ++findings;
                }
            }
            if (findings == 0)
                add (p, "as.balanced");
        }

        const auto setEq = [&] (const Curve& wanted)
        {
            const auto gains = fitEq (wanted, sr, 3.0f + 4.0f * k);
            for (int b = 0; b < 6; ++b)
            {
                const String id = "b" + String (b + 1) + "_";
                const bool used = std::abs (gains[(size_t) b]) >= 0.25f;
                setValue (p, "eq", (id + "used").toRawUTF8(), used ? 1.0f : 0.0f);
                setValue (p, "eq", (id + "type").toRawUTF8(), (float) eqDefs[b].type);
                setValue (p, "eq", (id + "freq").toRawUTF8(), eqDefs[b].hz);
                setValue (p, "eq", (id + "q").toRawUTF8(), eqDefs[b].q);
                setValue (p, "eq", (id + "gain").toRawUTF8(), gains[(size_t) b]);
            }
        };

        std::vector<int> order;
        if (o.useEq)
        {
            order.push_back (typeOf ("eq"));
            setEq (desired);
            if (reshape)
            {
                // Band 7: sanfter Low Cut gegen Rumpeln. Nimmt tiefen 808s hörbar Sub und dreht die Phase (höhere Spitzen),
                // deshalb nicht in den klangtreuen Stufen.
                setValue (p, "eq", "b7_used", 1.0f);
                setValue (p, "eq", "b7_type", 3.0f);
                setValue (p, "eq", "b7_freq", 22.0f);
                setValue (p, "eq", "b7_q", 0.707f);
            }
        }

        //--- Gesangsbalance ----------------------------------------------------------------
        if (o.useRebalance && t.hasVocal && reshape)
        {
            const float d = t.vocalDb - f.vocalDb;
            if (std::abs (d) > 2.0f)
            {
                order.push_back (typeOf ("reb"));
                setValue (p, "reb", "vocals", jlimit (-3.0f, 3.0f, 0.6f * k * d));
                add (p, d > 0 ? "as.vocalLow" : "as.vocalHigh");
            }
        }

        //--- Bass-Kontrolle ------------------------------------------------------------------
        if (o.useLowEnd && reshape)
        {
            const float d = f.band (1) - bandMean (t.tonal, 1);
            if (std::abs (d) > t.toleranceDb)
            {
                order.push_back (typeOf ("low"));
                if (d > 0)
                {
                    setValue (p, "low", "mode", 1.0f);   // Smooth: gleichmäßiger
                    setValue (p, "low", "contrast", -jmin (60.0f, 25.0f * k + 4.0f * (d - t.toleranceDb)));
                }
                else
                {
                    setValue (p, "low", "mode", 0.0f);   // Punchy
                    setValue (p, "low", "contrast", jmin (50.0f, 20.0f * k));
                }
                setValue (p, "low", "low", 30.0f);
                setValue (p, "low", "high", 200.0f);
            }
        }

        if (o.useLowEnd && ! reshape && punchContrast[level] > 0.0f && f.band (1) - f.band (2) > 1.0f)
        {
            // Nur bei tragendem Bass: Anschläge kommen durch, gehaltene Töne treten etwas zurück
            order.push_back (typeOf ("low"));
            setValue (p, "low", "mode", 0.0f);   // Punchy
            setValue (p, "low", "contrast", punchContrast[level]);
            setValue (p, "low", "gain", -0.03f * punchContrast[level]);   // Pegel des Bands bleibt, wo er war
            setValue (p, "low", "low", 30.0f);
            setValue (p, "low", "high", 160.0f);
        }

        //--- Dynamik -------------------------------------------------------------------------
        if (o.useDynamics)
        {
            const float excess = f.plrDb - t.plrDb;
            if (excess > 1.0f || o.intensity >= 3)
            {
                const std::array<float, 3> x { 120.0f, 1000.0f, 6000.0f };
                const auto peaks = bandPeaks (capture, sr, x);
                const int mb = typeOf ("mb");
                order.push_back (mb);
                static const float att[4] = { 30.0f, 20.0f, 10.0f, 5.0f }, rel[4] = { 200.0f, 150.0f, 100.0f, 80.0f };
                // lautere Ziele: dichter (tiefere Schwelle, etwas mehr Ratio), damit der Limiter weniger tun muss
                // klangtreue Stufen: nur die Spitzen anfassen, höchstens 2 dB je Band
                const float depth = reshape ? 2.0f + 2.5f * k + jlimit (0.0f, 4.0f, 0.4f * excess) + 1.5f * push : 1.0f + 2.0f * k;
                const float ratio = reshape ? 1.3f + 0.9f * k + 0.3f * push : 1.2f + 0.4f * k;
                const float range = reshape ? 3.0f + 5.0f * k + 1.5f * push : 2.0f;
                for (int b = 0; b < 4; ++b)
                {
                    // PB Multiband: Bänder mit eigenen Grenzen ("b1lo"/"b1hi"), lückenlos an den Trennfrequenzen
                    const String id = "b" + String (b + 1);
                    setValue (p, "mb", (id + "used").toRawUTF8(), b == 0 && ! reshape ? 0.0f : 1.0f);   // klangtreu: Kick nicht anfassen
                    setValue (p, "mb", (id + "lo").toRawUTF8(), b == 0 ? 20.0f : x[(size_t) b - 1]);
                    setValue (p, "mb", (id + "hi").toRawUTF8(), b == 3 ? 20000.0f : x[(size_t) b]);
                    setValue (p, "mb", (id + "thr").toRawUTF8(), peaks[(size_t) b] - depth);
                    setValue (p, "mb", (id + "ratio").toRawUTF8(), ratio);
                    setValue (p, "mb", (id + "att").toRawUTF8(), att[b]);
                    setValue (p, "mb", (id + "rel").toRawUTF8(), rel[b]);
                    setValue (p, "mb", (id + "range").toRawUTF8(), -range);
                }
                if (excess > 1.0f)
                    add (p, "as.dynamic");
            }
            else if (excess < -3.0f)
                add (p, "as.dense");
        }

        //--- Glanz ---------------------------------------------------------------------------
        if (o.useSaturation && reshape)
        {
            const float d = f.band (5) - bandMean (t.tonal, 5);
            if (d < -1.0f)
            {
                order.push_back (typeOf ("sat"));
                setValue (p, "sat", "xo1", 200.0f);
                setValue (p, "sat", "xo2", 5000.0f);
                setValue (p, "sat", "b1_drive", 0.0f);   // PB Saturation 2 färbt im Standard alle Bänder leicht - hier nur die Höhen
                setValue (p, "sat", "b2_drive", 0.0f);
                setValue (p, "sat", "b3_style", 0.0f);   // Tube
                setValue (p, "sat", "b3_drive", jmin (0.4f, 0.12f * k + 0.02f * -d));
                setValue (p, "sat", "b3_mix", 0.5f);
                setValue (p, "sat", "autogain", 1.0f);
            }
        }

        //--- Breite --------------------------------------------------------------------------
        if (o.useImager)
        {
            const float d = t.widthDb - jlimit (-30.0f, 0.0f, f.widthDb);   // dB, die die Seite lauter soll
            const bool bassWide = f.lowWidthDb > (reshape ? -15.0f : -3.0f);   // klangtreu: nur, wenn der Bass kaum noch Mitte hat
            const bool narrow = reshape && d > 1.5f && f.widthDb > -28.0f;     // fast Mono: nichts erfinden (nie Stereoize)
            const bool wide = reshape && d < -2.0f;
            // Klangtreu: Seiten etwas öffnen, nie bei fast Mono und nicht, wenn der Mix schon breit ist (ab -8 dB weniger, ab -5 dB nichts)
            const float open = reshape || f.widthDb <= -28.0f ? 0.0f : openWidth[level] * jlimit (0.0f, 1.0f, (-5.0f - f.widthDb) / 3.0f);
            if (narrow || wide || bassWide || open >= 1.0f)
            {
                order.push_back (typeOf ("img"));
                if (narrow || wide)
                {
                    const float want = jlimit (-widthLimitDb[level], jmin (4.0f, widthLimitDb[level]), k * d);
                    const float w = (std::pow (10.0f, want / 20.0f) - 1.0f) * 100.0f;
                    setValue (p, "img", "width2", 0.5f * w);
                    setValue (p, "img", "width3", w);
                    setValue (p, "img", "width4", w);
                    add (p, narrow ? "as.narrow" : "as.wide");
                }
                else if (open >= 1.0f)
                {
                    setValue (p, "img", "width2", 0.55f * open);
                    setValue (p, "img", "width3", open);
                    setValue (p, "img", "width4", open);
                }
                if (bassWide)
                {
                    setValue (p, "img", "bassMono", 120.0f);   // PB Stereo 2: am linken Anschlag aus, sonst Trennfrequenz
                    add (p, "as.bassWide");
                }
            }
            else if (f.widthDb <= -28.0f)
                add (p, "as.mono");
        }

        //--- Stabilizer / Clarity ---------------------------------------------------------
        if (o.useStabilizer && reshape)   // regelt laufend auf eine Genre-Kurve
        {
            order.push_back (typeOf ("stab"));
            setValue (p, "stab", "target", (float) (p.genre >= 0 ? stabilizerTargetFor (p.genre) : 0));
            setValue (p, "stab", "amount", jmin (0.6f, 0.25f * k));
        }
        if (o.useClarity && o.intensity >= 1)
        {
            order.push_back (typeOf ("clar"));
            setValue (p, "clar", "amount", jmin (0.5f, 0.4f * k));   // das "klarer": holt nur verdeckte Details, pegelgleich
        }

        //--- Lautheit ------------------------------------------------------------------------
        if (o.classicLoudness)
            return finishClassic (p, capture, sr, o, f, t, k, fullScale, order, shouldExit);

        // Clipper 2 vor dem Maximizer: der Limiter regelt die ersten limiterShare dB, was eine Spitze darüber hinaus
        // bräuchte, schneidet der Clipper (sonst zieht der Limiter für einzelne Spitzen tief herunter = Pumpen).
        // Die Grenze wandert mit dem Gain: Ceiling - Gain + limiterShare (vor dem Maximizer gemessen).
        const int clipType = typeOf ("clip");
        // Messung 2026-12 (Tabelle im README): mit diesem Maximizer bringt aktives Vorclippen bei gleicher Lautheit
        // und gleichem True Peak keine geringere Verzerrung (0,5..1,7 dB mehr). Standard daher: Clipper 2 sitzt
        // vor dem Maximizer, greift aber erst über 0 dBFS (Schutz, ohne Oversampling = ohne FIR-Rest) - zum Nachstellen.
        // Nur der Messtest (tuning.clipDb > 0) schaltet die mitwandernde Clip-Grenze ein.
        const float limiterShare = o.tuning.clipDb > 0.0f ? o.tuning.clipDb : 0.0f;
        const bool clipTracksGain = limiterShare > 0.0f;
        {
            order.push_back (clipType);
            setValue (p, "clip", "shape", 0.0f);       // Hard mit Knie: unter dem Knie unberührt
            setValue (p, "clip", "knee", 0.5f);
            setValue (p, "clip", "ceiling", 0.0f);
            setValue (p, "clip", "os", o.tuning.os >= 0 ? (float) o.tuning.os : (clipTracksGain ? 2.0f : 0.0f));
            setValue (p, "clip", "preserve", o.tuning.preserve >= 0.0f ? o.tuning.preserve : 0.5f);
            setValue (p, "clip", "focus", 3000.0f);
            setValue (p, "clip", "mix", 1.0f);
        }

        // Maximizer wie bisher bewährt (Adaptiv, Soft Clip im Maximizer bei lauten Zielen)
        const int mx = typeOf ("max");
        order.push_back (mx);
        setValue (p, "max", "mode", (float) (o.tuning.maxMode >= 0 ? o.tuning.maxMode : 1));
        setValue (p, "max", "output", p.ceilingDb);   // PB Maximizer: Output = Ceiling
        setValue (p, "max", "truepeak", fullScale ? 0.0f : 1.0f);
        setValue (p, "max", "character", 5.0f);
        if (o.intensity >= 3)
            setValue (p, "max", "softclip", 10.0f * k);   // Prozent
        if (fullScale || p.targetLufs > -10.0f)
        {
            setValue (p, "max", "character", 3.0f);
            setValue (p, "max", "softclip", jmax (30.0f, 10.0f * k));
        }
        if (o.tuning.character >= 0.0f)
            setValue (p, "max", "character", o.tuning.character);
        if (o.intensity >= 3 && f.plrDb > t.plrDb)
            setValue (p, "max", "upward", 1.0f * k);

        p.order = order;

        // Probeläufe: Gain nachregeln, bis das Ziel getroffen ist
        // Stellgröße u: > 0 Maximizer-Gain, < 0 vorne leiser (EQ-Ausgang), falls schon lauter als das Ziel - dann
        // wandert die Clip-Grenze mit. Sekantenverfahren: 1 dB mehr Gain bringt oft deutlich weniger als 1 LU.
        float u = p.targetLufs - f.integratedLufs;
        float uPrev = 0.0f, lufsPrev = 0.0f;
        bool hasPrev = false;
        AudioBuffer<float> out;
        int toneFixes = 0;
        const Curve wanted = desired;   // vor den Korrekturen
        const float loudestPoint = *std::max_element (f.tonal.begin(), f.tonal.end());
        for (int pass = 0; pass < 10; ++pass)
        {
            if (shouldExit && shouldExit())
                return {};
            u = jlimit (o.useEq ? -24.0f : 0.0f, 24.0f, u);
            setValue (p, "max", "gain", jmax (0.0f, u));
            if (o.useEq)
                setValue (p, "eq", "output", jmin (0.0f, u));
            if (clipTracksGain)
                setValue (p, "clip", "ceiling", jlimit (-24.0f, 0.0f, p.ceilingDb - jmax (0.0f, u) + limiterShare));
            out = render (capture, sr, p.order, p.values);
            const auto measured = analyse (out, sr);
            const auto lufs = measured.integratedLufs;
            ++p.passes;

            // Klangtreue nachmessen: was die ganze Kette (auch Multiband, Clarity, Limiter) über die Grenze hinaus verschiebt,
            // nimmt der EQ wieder zurück
            bool toneChanged = false;
            if (o.useEq && toneFixes < 4)
            {
                float worst = 0.0f;
                Curve over {};
                for (int i = 0; i < numPoints; ++i)
                {
                    // Die Höhenanhebung soll auch ankommen (EQ-Näherung, Multiband und Limiter nehmen etwas davon weg):
                    // dort engere Untergrenze, auch für leisere Höhen
                    const float lift = air[(size_t) i];
                    const bool lifted = lift > 0.1f && pointHz (i) <= 14000.0 && f.tonal[(size_t) i] > loudestPoint - 40.0f;
                    if (lifted || tonePointCounts (f, i))
                    {
                        const float low = lifted ? jmin (wanted[(size_t) i], lift) - jmin (0.3f, toneLimit) : lift - toneLimit;
                        const float shift = measured.tonal[(size_t) i] - f.tonal[(size_t) i];
                        over[(size_t) i] = shift - jlimit (jmin (low, lift), jmax (toneLimit, lift), shift);
                        worst = jmax (worst, std::abs (over[(size_t) i]));
                    }
                }
                if (worst > 0.25f)
                {
                    for (int i = 0; i < numPoints; ++i)
                    {
                        desired[(size_t) i] -= 1.3f * over[(size_t) i];
                        if (air[(size_t) i] > 0.0f)   // nie beliebig nachschieben, wenn oben nichts ankommt
                            desired[(size_t) i] = jmin (desired[(size_t) i], jmax (wanted[(size_t) i], air[(size_t) i]) + 2.0f);
                    }
                    setEq (desired);
                    ++toneFixes;
                    toneChanged = true;
                }
            }

            const float err = p.targetLufs - lufs;
            if (std::abs (err) <= 0.3f)
            {
                if (toneChanged)
                    continue;   // Lautheit passt, EQ hat sich geändert: noch einmal rechnen
                break;
            }
            float slope = 0.8f;
            if (hasPrev && std::abs (u - uPrev) > 0.05f)
                slope = jlimit (0.08f, 1.2f, (lufs - lufsPrev) / (u - uPrev));
            uPrev = u;
            lufsPrev = lufs;
            hasPrev = true;
            if (u >= 24.0f && err > 0.0f)
                break;   // mehr geht nicht
            u += jlimit (-12.0f, 12.0f, err / slope);
        }
        p.after = analyse (out, sr);
        add (p, "as.loudness", { fmt (f.integratedLufs), fmt (p.targetLufs) });
        if (p.after.integratedLufs < p.targetLufs - 0.5f)
            add (p, "as.loudnessLimit", { fmt (p.after.integratedLufs) });
        p.valid = true;
        return p;
    }
}
