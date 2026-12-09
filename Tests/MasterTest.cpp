// Messprogramm für PB Master - läuft im Release-CI, Release nur wenn alles grün ist.
#include "MasterDsp.h"
#include "PbTest.h"
#include "Engine/Assistant.h"
#include "Engine/Embedded.h"
#include "Engine/TestMaterial.h"
#include <algorithm>
#include <cstdio>

using namespace pbm;

namespace
{
    constexpr double sr = 48000.0;

    /** Kette aus Modul-IDs mit Standardwerten (plus Änderungen) - wie im Plugin, aber ohne Host. */
    struct TestChain
    {
        std::vector<int> types;
        std::array<std::vector<float>, maxModules> values;
        ChainState state;

        explicit TestChain (std::initializer_list<const char*> ids)
        {
            for (auto* id : ids)
                types.push_back (moduleIndex (id));
            for (int t = 0; t < numModules(); ++t)
                values[(size_t) t] = modules()[(size_t) t].defaults();
            build();
        }

        void set (const char* module, const char* param, float v)
        {
            const int t = moduleIndex (module);
            values[(size_t) t][(size_t) modules()[(size_t) t].indexOf (param)] = v;
        }

        void build()
        {
            state.count = (int) types.size();
            for (size_t i = 0; i < types.size(); ++i)
            {
                state.order[i] = types[i];
                state.active[(size_t) types[i]] = true;
                state.values[(size_t) types[i]] = values[(size_t) types[i]].data();
            }
        }

        void attach (MasterDsp& dsp)
        {
            dsp.chain.setOffline (true);
            for (auto t : types)
                dsp.chain.ensure (t);
        }
    };

    /** PB Multiband: vier lückenlose Bänder (20-120-1000-6000-20000 Hz) mit Ratio und Threshold. */
    void useMultibandBands (TestChain& c, float ratio, float thr)
    {
        const float edges[5] = { 20.0f, 120.0f, 1000.0f, 6000.0f, 20000.0f };
        for (int b = 0; b < 4; ++b)
        {
            const auto id = [b] (const char* what) { return "b" + juce::String (b + 1) + what; };
            c.set ("mb", id ("used").toRawUTF8(), 1.0f);
            c.set ("mb", id ("lo").toRawUTF8(), edges[b]);
            c.set ("mb", id ("hi").toRawUTF8(), edges[b + 1]);
            c.set ("mb", id ("ratio").toRawUTF8(), ratio);
            c.set ("mb", id ("thr").toRawUTF8(), thr);
        }
    }

    /** Verzerrungsgrad der Lautheits-Strecke (dB, Rest zu Ausgang): Ein- und Ausgang in 4 Bänder geteilt
        (Linkwitz-Riley 120 Hz / 1 kHz / 6 kHz wie der Multiband des Assistenten, beide gleich gefiltert), je 10-ms-Block und Band die beste Verstärkung
        g = <x,y>/<x,x> abgezogen. Was übrig bleibt, ist nicht durch langsame Pegeländerung je Band erklärbar:
        Clip- und Limiter-Verzerrung, schnelle Gain-Modulation (Pumpen innerhalb eines Blocks), Obertöne. */
    float distortionDb (const juce::AudioBuffer<float>& x, const juce::AudioBuffer<float>& y)
    {
        const int n = juce::jmin (x.getNumSamples(), y.getNumSamples()), win = (int) (sr * 0.01);
        double res = 0.0, tot = 0.0;
        for (int ch = 0; ch < 2; ++ch)
        {
            std::array<juce::dsp::LinkwitzRileyFilter<float>, 3> fx, fy;
            juce::dsp::ProcessSpec spec { sr, 512, 1 };
            const float hz[3] = { 120.0f, 1000.0f, 6000.0f };   // wie die Multiband-Bänder des Assistenten
            for (int s = 0; s < 3; ++s)
                for (auto* f : { &fx[(size_t) s], &fy[(size_t) s] })
                {
                    f->setType (juce::dsp::LinkwitzRileyFilterType::lowpass);
                    f->setCutoffFrequency (hz[s]);
                    f->prepare (spec);
                }
            std::array<std::vector<float>, 4> bx, by;
            for (auto& v : bx) v.resize ((size_t) n);
            for (auto& v : by) v.resize ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                float rx = x.getSample (juce::jmin (ch, x.getNumChannels() - 1), i), ry = y.getSample (ch, i);
                for (int s = 0; s < 3; ++s)
                {
                    float lo, hi;
                    fx[(size_t) s].processSample (0, rx, lo, hi); bx[(size_t) s][(size_t) i] = lo; rx = hi;
                    fy[(size_t) s].processSample (0, ry, lo, hi); by[(size_t) s][(size_t) i] = lo; ry = hi;
                }
                bx[3][(size_t) i] = rx; by[3][(size_t) i] = ry;
            }
            for (int start = (int) sr; start + win <= n; start += win)   // erste Sekunde (Einschwingen) auslassen
                for (int b = 0; b < 4; ++b)
                {
                    double xx = 0.0, xy = 0.0, yy = 0.0;
                    for (int i = start; i < start + win; ++i)
                    {
                        const double a = bx[(size_t) b][(size_t) i], c = by[(size_t) b][(size_t) i];
                        xx += a * a; xy += a * c; yy += c * c;
                    }
                    const double g = xx > 1.0e-12 ? xy / xx : 0.0;
                    res += juce::jmax (0.0, yy - 2.0 * g * xy + g * g * xx);
                    tot += yy;
                }
        }
        return (float) (10.0 * std::log10 (juce::jmax (1.0e-20, res) / juce::jmax (1.0e-20, tot)));
    }

    struct LoudResult { float lufs, tp, dist; juce::String chain; };

    /** Assistent nur mit Lautheits-Strecke (ohne Ton, Breite, Farbe): eigenes Ziel lufs. */
    LoudResult loudnessRun (const juce::AudioBuffer<float>& audio, float lufs, bool classic, const AssistantOptions::Tuning& tuning = {})
    {
        AssistantOptions o;
        o.loudness = Loudness::custom;
        o.customLufs = lufs;
        o.useEq = o.useSaturation = o.useImager = o.useLowEnd = o.useStabilizer = o.useClarity = o.useRebalance = false;
        o.useDynamics = juce::SystemStats::getEnvironmentVariable ("PBM_NODYN", {}).isEmpty();
        o.classicLoudness = classic;
        o.tuning = tuning;
        const auto p = propose (audio, sr, o);
        const auto out = render (audio, sr, p.order, p.values);
        const auto fa = analyse (out, sr);
        juce::StringArray chain;
        for (auto t : p.order)
            chain.add (modules()[(size_t) t].id);
        const auto value = [&p] (const char* m, const char* id) { const int t = moduleIndex (m); return p.values[(size_t) t][(size_t) modules()[(size_t) t].indexOf (id)]; };
        chain.add ("g" + juce::String (value ("max", "gain"), 1));
        if (p.order.size() > 1 && p.order[p.order.size() - 2] == moduleIndex ("clip"))
            chain.add ("c" + juce::String (value ("clip", "ceiling"), 1));
        chain.add ("x" + juce::String (p.passes));
        return { fa.integratedLufs, fa.truePeakDb, distortionDb (audio, out), chain.joinIntoString (" ") };
    }

    /** LUFS bei gleichem Verzerrungsgrad: Ziele -16 .. -5 durchgehen, linear zwischen den Messpunkten. */
    float lufsAtDistortion (const juce::AudioBuffer<float>& audio, float distDb, bool classic, const AssistantOptions::Tuning& tuning = {},
                            bool print = false)
    {
        float prevL = -100.0f, prevD = -200.0f;
        for (float target = -16.0f; target <= -4.5f; target += 1.0f)
        {
            const auto res = loudnessRun (audio, target, classic, tuning);
            if (print)
                std::printf ("       %s Ziel %5.1f -> %6.2f LUFS, TP %5.2f, Verzerrung %6.1f dB  [%s]\n", classic ? "alt " : "neu ",
                             target, res.lufs, res.tp, res.dist, res.chain.toRawUTF8());
            if (res.dist >= distDb)
                return prevD < -150.0f ? res.lufs : prevL + (res.lufs - prevL) * (distDb - prevD) / juce::jmax (0.01f, res.dist - prevD);
            prevL = res.lufs;
            prevD = res.dist;
        }
        return prevL;   // bis zum lautesten Ziel unter der Grenze
    }

    void run (MasterDsp& dsp, pbtest::Buffer& b, const MasterDsp::Settings& s, const ChainState& st, int block = 512)
    {
        for (int start = 0; start < b.getNumSamples(); start += block)
        {
            const int n = juce::jmin (block, b.getNumSamples() - start);
            juce::AudioBuffer<float> part (b.getArrayOfWritePointers(), b.getNumChannels(), start, n);
            dsp.process (part, s, st);
        }
    }
}

int main()
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);   // bei Absturz steht die letzte Zeile im Log
    // Eingebettete Plugins sind ganze pb::Processor (Parameterbaum mit Timer, Wörterbuch): Message-Thread nötig
    const juce::ScopedJuceInitialiser_GUI juceInit;

    pbtest::Report r ("PB Master");

    // Studie der Lautheits-Strecke (nur auf Wunsch, PBM_LOUDNESS_STUDY=1): Tabelle alt/neu je Stil, Stellgrößen
    // über PBM_CLIP, PBM_MODE, PBM_CHAR, PBM_DENSITY, PBM_PRESERVE, Verzerrungsgrenze PBM_DIST (dB)
    if (juce::SystemStats::getEnvironmentVariable ("PBM_LOUDNESS_STUDY", {}).isNotEmpty())
    {
        const auto env = [] (const char* name, float def) { const auto v = juce::SystemStats::getEnvironmentVariable (name, {}); return v.isEmpty() ? def : v.getFloatValue(); };
        AssistantOptions::Tuning tu;
        tu.clipDb = env ("PBM_CLIP", -1.0f);
        tu.maxMode = (int) env ("PBM_MODE", -1.0f);
        tu.character = env ("PBM_CHAR", -1.0f);
        tu.density = env ("PBM_DENSITY", -1.0f);
        tu.preserve = env ("PBM_PRESERVE", -1.0f);
        tu.os = (int) env ("PBM_OS", -1.0f);
        const float limit = env ("PBM_DIST", -30.0f);
        const bool verbose = env ("PBM_VERBOSE", 0.0f) > 0.5f;
        const bool onlyNew = env ("PBM_ONLY_NEW", 0.0f) > 0.5f;
        for (int s : { (int) testmaterial::edm, (int) testmaterial::hiphop, (int) testmaterial::rock, (int) testmaterial::acoustic })
        {
            const auto audio = testmaterial::make (s, sr, 12.0);
            for (float target : { -14.0f, -11.0f, -9.0f, -7.0f, -6.0f })
            {
                const auto x = onlyNew ? LoudResult { 0, 0, 0, {} } : loudnessRun (audio, target, true);
                const auto y = loudnessRun (audio, target, false, tu);
                std::printf ("TABELLE %-10s Ziel %5.1f | alt %6.2f LUFS TP %5.2f V %6.1f dB [%s] | neu %6.2f LUFS TP %5.2f V %6.1f dB [%s]\n",
                             testmaterial::styleName (s), target, x.lufs, x.tp, x.dist, x.chain.toRawUTF8(), y.lufs, y.tp, y.dist, y.chain.toRawUTF8());
            }
            const float a = onlyNew ? 0.0f : lufsAtDistortion (audio, limit, true, {}, verbose);
            const float b = lufsAtDistortion (audio, limit, false, tu, verbose);
            std::printf ("STUDIE %-10s bei Verzerrung %.0f dB: alt %6.2f LUFS, neu %6.2f LUFS (%+.2f LU)\n", testmaterial::styleName (s), limit, a, b, b - a);
        }
        return 0;
    }

    // 1) alle Module einzeln: Standardwerte, keine NaN, Stille bleibt still
    for (int t = 0; t < numModules(); ++t)
    {
        const auto& m = modules()[(size_t) t];
        MasterDsp dsp;
        TestChain c { m.id.toRawUTF8() };
        c.attach (dsp);
        dsp.prepare (sr, 512, 2);
        MasterDsp::Settings s;
        auto x = pbtest::silence (0.5, sr);
        run (dsp, x, s, c.state);
        auto n = pbtest::noise (1.0, sr, 0.5f);
        run (dsp, n, s, c.state);
        r.check (pbtest::peak (x) < 1.0e-4f && pbtest::allFinite (n), "Modul " + m.id + ": Stille still, Rauschen ohne NaN");
    }

    // 1b) Latenz: Impuls durch Kette mit Latenz (Stabilizer neutral, Rebalance neutral, Maximizer ohne Regelung)
    {
        MasterDsp dsp;
        TestChain c { "eq", "stab", "reb", "max" };
        c.set ("stab", "amount", 0.0f);
        c.set ("max", "output", 0.0f);
        c.attach (dsp);
        dsp.prepare (sr, 512, 2);
        MasterDsp::Settings s;
        auto x = pbtest::silence (1.0, sr);
        x.setSample (0, 100, 0.25f);
        x.setSample (1, 100, 0.25f);
        run (dsp, x, s, c.state);
        int peakAt = 0;
        for (int i = 0; i < x.getNumSamples(); ++i)
            if (std::abs (x.getSample (0, i)) > std::abs (x.getSample (0, peakAt)))
                peakAt = i;
        const int lat = dsp.getLatency();
        r.check (lat > 0 && std::abs ((peakAt - 100) - lat) <= 1,
                 "Latenz der Kette gemeldet = gemessen (" + juce::String (lat) + " / " + juce::String (peakAt - 100) + " Samples)");

        // Bypass eines Moduls mit Latenz: gleiche Latenz, Impuls bleibt an derselben Stelle
        MasterDsp dsp2;
        c.attach (dsp2);
        dsp2.prepare (sr, 512, 2);
        auto st = c.state;
        st.active[(size_t) moduleIndex ("stab")] = false;
        auto y = pbtest::silence (1.0, sr);
        y.setSample (0, 100, 0.25f);
        y.setSample (1, 100, 0.25f);
        run (dsp2, y, s, st);
        int peakY = 0;
        for (int i = 0; i < y.getNumSamples(); ++i)
            if (std::abs (y.getSample (0, i)) > std::abs (y.getSample (0, peakY)))
                peakY = i;
        r.check (dsp2.getLatency() == lat && peakY == peakAt, "Bypass eines Moduls: Latenz und Lage bleiben (" + juce::String (peakY - 100) + ")");
    }

    // 1c) Bypass/Solo: aktives Modul wirkt, abgeschaltetes nicht (EQ +6 dB bei 1 kHz)
    {
        TestChain c { "eq" };
        c.set ("eq", "b4_used", 1.0f);
        c.set ("eq", "b4_freq", 1000.0f);
        c.set ("eq", "b4_gain", 6.0f);
        c.set ("eq", "b4_q", 1.0f);
        const auto level = [&] (bool active)
        {
            MasterDsp dsp;
            c.attach (dsp);
            dsp.prepare (sr, 512, 2);
            auto st = c.state;
            st.active[(size_t) moduleIndex ("eq")] = active;
            auto x = pbtest::sine (1000.0, 1.0, sr, 0.25f);
            run (dsp, x, MasterDsp::Settings(), st);
            return pbtest::rmsDb (x, (int) (0.5 * sr));
        };
        const float on = level (true), off = level (false);
        r.check (std::abs ((on - off) - 6.0f) < 0.3f, "EQ an: +6 dB bei 1 kHz, aus: neutral (" + juce::String (on - off, 2) + " dB)");
    }

    // 1d) Dither: 16 Bit ohne Rauschformung -> Werte auf dem 16-Bit-Raster, Stille bleibt Stille (Auto-Blank)
    {
        MasterDsp dsp;
        TestChain c { "eq" };
        c.attach (dsp);
        dsp.prepare (sr, 512, 2);
        MasterDsp::Settings s;
        s.ditherBits = 3;   // 16 Bit
        s.shaping = 0;
        auto x = pbtest::sine (440.0, 0.5, sr, 0.3f);
        run (dsp, x, s, c.state);
        bool onGrid = true;
        for (int i = 0; i < x.getNumSamples(); ++i)
        {
            const double q = x.getSample (0, i) * 32768.0;
            onGrid = onGrid && std::abs (q - std::round (q)) < 1.0e-3;
        }
        auto quiet = pbtest::silence (2.0, sr);
        run (dsp, quiet, s, c.state);
        r.check (onGrid, "Dither 16 Bit: Ausgang auf dem 16-Bit-Raster");
        r.check (pbtest::peak (quiet, (int) (1.0 * sr)) == 0.0f, "Dither: nach 0,7 s Stille kein Rauschen (Auto-Blank)");
    }

    // 1e) Gain Match: Maximizer +10 dB, mit Gain Match landet der Ausgang wieder bei der Eingangslautheit
    {
        MasterDsp dsp;
        TestChain c { "max" };
        c.set ("max", "gain", 10.0f);
        c.attach (dsp);
        dsp.prepare (sr, 512, 2);
        MasterDsp::Settings s;
        s.gainMatch = true;
        auto x = testmaterial::make (testmaterial::rock, sr, 8.0);
        run (dsp, x, s, c.state);
        const float diff = dsp.outMeter.shortTerm.load() - dsp.inMeter.shortTerm.load();
        r.check (std::abs (diff) < 1.0f, "Gain Match: Ausgang = Eingangslautheit (" + juce::String (diff, 2) + " LU)");
    }

    // 1f) Referenz: wird statt des Ausgangs gespielt und auf dessen Lautheit gebracht
    {
        MasterDsp dsp;
        TestChain c { "eq" };
        c.attach (dsp);
        dsp.prepare (sr, 512, 2);
        auto ref = std::make_shared<juce::AudioBuffer<float>> (testmaterial::make (testmaterial::acoustic, sr, 6.0));
        ref->applyGain (0.5f);
        dsp.setReference (ref, analyse (*ref, sr).integratedLufs);
        MasterDsp::Settings s;
        auto warm = testmaterial::make (testmaterial::rock, sr, 6.0);
        run (dsp, warm, s, c.state);   // eigener Ausgang misst sich ein
        s.reference = true;
        auto x = testmaterial::make (testmaterial::rock, sr, 6.0);
        run (dsp, x, s, c.state);
        const float own = analyse (warm, sr).integratedLufs, heard = analyse (x, sr).integratedLufs;
        r.check (std::abs (own - heard) < 1.0f, "Referenz: lautheitsangeglichen gespielt (" + juce::String (heard - own, 2) + " LU)");
    }

    // 1g) CPU: typische Assistenten-Kette (8 Module) in Echtzeit-Anteilen eines Kerns
    {
        MasterDsp dsp;
        TestChain c { "eq", "low", "mb", "sat", "img", "stab", "clar", "max" };
        useMultibandBands (c, 2.0f, -30.0f);
        c.set ("sat", "b3_drive", 0.2f);
        c.set ("max", "gain", 6.0f);
        c.attach (dsp);
        dsp.prepare (sr, 512, 2);
        auto x = testmaterial::make (testmaterial::edm, sr, 10.0);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        run (dsp, x, MasterDsp::Settings(), c.state);
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        const double load = ms / 10000.0 * 100.0;
        std::printf ("     CPU: 8 Module, 10 s Audio in %.0f ms = %.1f %% eines Kerns\n", ms, load);
        r.check (load < 35.0, "CPU: Assistenten-Kette unter 35 % eines Kerns (" + juce::String (load, 1) + " %)");
    }

    // 1h) Eingebettete Plugins: volle Parameter, Werte aus dem Feld wirken
    {
        // Eingebettete Plugins (ganze PB-Plugins): volle Parameterliste, Werte aus dem Feld wirken
        {
            int complete = 0, total = 0;
            for (auto& mi : modules())
            {
                EmbeddedModule probe (mi.id);
                total += (int) mi.params.size();
                if (mi.embedded && mi.params.size() == probe.parameters().size() && mi.params.size() >= 5)
                    ++complete;
                else
                    std::printf ("     %s: %d / %d Parameter\n", mi.id.toRawUTF8(), (int) mi.params.size(), (int) probe.parameters().size());
            }
            r.check (complete == numModules(), "Eingebettet: alle " + juce::String (numModules()) + " Module als ganze Plugins ("
                     + juce::String (total) + " Parameter)");

            // Stem EQ: alter Zustand ohne die Typ-Parameter (vor "Filtertyp je Band") lädt weiter - Werte bleiben,
            // jeder Typ steht auf seinem Standard (= bisheriger fester Typ). Gilt für alte Master-Presets.
            {
                EmbeddedModule before ("stem");
                auto* gain = before.processor().params.getParameter ("vGain2");
                auto* typeNow = before.processor().params.getParameter ("vType2");
                bool ok = gain != nullptr && typeNow != nullptr;
                if (ok)
                {
                    gain->setValueNotifyingHost (gain->convertTo0to1 (4.5f));
                    typeNow->setValueNotifyingHost (typeNow->convertTo0to1 (0.0f));
                    juce::MemoryBlock block;
                    before.processor().getStateInformation (block);
                    auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                    ok = xml != nullptr;
                    int removed = 0;
                    if (ok)
                        for (auto* c = xml->getFirstChildElement(); c != nullptr;)
                        {
                            auto* next = c->getNextElement();
                            if (c->getStringAttribute ("id").contains ("Type")) { xml->removeChildElement (c, true); ++removed; }
                            c = next;
                        }
                    juce::MemoryBlock old;
                    if (ok) juce::AudioProcessor::copyXmlToBinary (*xml, old);
                    EmbeddedModule after ("stem");
                    if (ok) after.processor().setStateInformation (old.getData(), (int) old.getSize());
                    auto& ap = after.processor().params;
                    bool typesDefault = removed > 0;
                    for (auto* prm : after.parameters())
                        if (prm->getParameterID().contains ("Type"))
                            typesDefault = typesDefault && std::abs (prm->getValue() - prm->getDefaultValue()) < 1.0e-6f;
                    ok = ok && typesDefault && std::abs (ap.getRawParameterValue ("vGain2")->load() - 4.5f) < 0.01f;
                }
                r.check (ok, "Eingebettet stem: alter Zustand ohne Typ-Parameter lädt (Gain bleibt, Typen auf Standard)");
            }

            // Multiband: Kompression in allen vier Bändern senkt den Pegel; Solo von Band 1 blendet 5 kHz aus
            const auto levelMb = [&] (bool compress, bool solo, double hz)
            {
                auto dHeap = std::make_unique<MasterDsp>(); auto& d = *dHeap;
                TestChain s { "mb" };
                useMultibandBands (s, compress ? 8.0f : 1.0f, -40.0f);
                s.set ("mb", "b1solo", solo ? 1.0f : 0.0f);
                s.attach (d);
                d.prepare (sr, 512, 2);
                auto y = pbtest::sine (hz, 1.0, sr, 0.25f);
                run (d, y, MasterDsp::Settings(), s.state);
                return pbtest::rmsDb (y, (int) (0.5 * sr));
            };
            const float open = levelMb (false, false, 5000.0), squeezed = levelMb (true, false, 5000.0), solo = levelMb (false, true, 5000.0);
            r.check (open - squeezed > 6.0f, "Eingebettet mb: Kompression wirkt (" + pbtest::fmt (open - squeezed, 1) + " dB)");
            r.check (open - solo > 30.0f, "Eingebettet mb: Solo von Band 1 blendet 5 kHz aus (" + pbtest::fmt (open - solo, 1) + " dB)");

            // Imager: Breite +100 % in allen Bändern macht die Seite lauter, die Mitte bleibt
            const auto sideMid = [&] (float width)
            {
                auto dHeap = std::make_unique<MasterDsp>(); auto& d = *dHeap;
                TestChain s { "img" };
                for (auto* w : { "width1", "width2", "width3", "width4" })
                    s.set ("img", w, width);
                s.attach (d);
                d.prepare (sr, 512, 2);
                auto y = pbtest::noise (1.0, sr, 0.2f);
                auto common = pbtest::noise (1.0, sr, 0.2f, 1, 9);
                for (int ch = 0; ch < 2; ++ch)
                    y.addFrom (ch, 0, common, 0, 0, y.getNumSamples(), 2.0f);   // überwiegend Mitte
                run (d, y, MasterDsp::Settings(), s.state);
                double m = 0.0, sd = 0.0;
                for (int i = (int) (0.3 * sr); i < y.getNumSamples(); ++i)
                {
                    const double l = y.getSample (0, i), rr = y.getSample (1, i);
                    m += (l + rr) * (l + rr);
                    sd += (l - rr) * (l - rr);
                }
                return std::make_pair ((float) (10.0 * std::log10 (sd / m)), (float) (10.0 * std::log10 (m)));
            };
            const auto neutral = sideMid (0.0f), wide = sideMid (100.0f);
            r.check (wide.first - neutral.first > 4.0f && std::abs (wide.second - neutral.second) < 0.5f,
                     "Eingebettet img: Breite +100 % hebt die Seite (" + pbtest::fmt (wide.first - neutral.first, 1) + " dB), Mitte bleibt");

            // Maximizer: Ausgang (Ceiling) hält
            {
                auto dHeap = std::make_unique<MasterDsp>(); auto& d = *dHeap;
                TestChain s { "max" };
                s.set ("max", "gain", 12.0f);
                s.set ("max", "output", -1.0f);
                s.set ("max", "truepeak", 0.0f);
                s.attach (d);
                d.prepare (sr, 512, 2);
                auto y = testmaterial::make (testmaterial::rock, sr, 3.0);
                run (d, y, MasterDsp::Settings(), s.state);
                const float pk = pbtest::peakDb (y, (int) (1.0 * sr));
                r.check (pk <= -0.95f && pk > -3.0f, "Eingebettet max: Output -1 dB hält (" + pbtest::fmt (pk, 2) + " dB)");
            }
        }

    }

    // 2) Genre-Erkennung auf Testmaterial (6 Stile, je 12 s)
    {
        int top1 = 0, top2 = 0;
        for (auto& t : genreTargets())
        {
            Features ft;
            ft.tonal = t.tonal;
            std::printf ("     Ziel %-14s sub %5.1f bass %5.1f lm %5.1f mid %5.1f pr %5.1f air %5.1f\n", t.nameKey.toRawUTF8(),
                         ft.band (0), ft.band (1), ft.band (2), ft.band (3), ft.band (4), ft.band (5));
        }
        for (int s = 0; s < testmaterial::numStyles; ++s)
        {
            const auto audio = testmaterial::make (s, sr, 12.0);
            const auto f = analyse (audio, sr);
            const auto d = detectGenre (f);
            std::array<int, numGenres> rank {};
            for (int g = 0; g < numGenres; ++g) rank[(size_t) g] = g;
            std::sort (rank.begin(), rank.end(), [&] (int a, int b) { return d.score[(size_t) a] > d.score[(size_t) b]; });
            const int want = testmaterial::genreOf (s);
            top1 += rank[0] == want ? 1 : 0;
            top2 += (rank[0] == want || rank[1] == want) ? 1 : 0;
            std::printf ("     %-10s LUFS %6.1f PLR %5.1f LRA %4.1f W %6.1f LW %6.1f BPM %5.1f puls %.2f ons %.1f | sub %5.1f bass %5.1f lm %5.1f mid %5.1f pr %5.1f air %5.1f -> %s %.2f, %s %.2f\n",
                         testmaterial::styleName (s), f.integratedLufs, f.plrDb, f.lraLu, f.widthDb, f.lowWidthDb, f.tempoBpm, f.pulse, f.onsetsPerSecond,
                         f.band (0), f.band (1), f.band (2), f.band (3), f.band (4), f.band (5),
                         genreTargets()[(size_t) rank[0]].nameKey.toRawUTF8(), d.score[(size_t) rank[0]],
                         genreTargets()[(size_t) rank[1]].nameKey.toRawUTF8(), d.score[(size_t) rank[1]]);
        }
        r.check (top1 >= 5, "Genre-Erkennung: mindestens 5 von 6 Stilen richtig (" + juce::String (top1) + ")");
        r.check (top2 == testmaterial::numStyles, "Genre-Erkennung: richtiges Genre immer unter den ersten zwei (" + juce::String (top2) + ")");
    }

    // 3) Assistent: Kette auf Testmaterial, trifft das Lautheitsziel (Messung der fertigen Kette), Tonbalance näher am Ziel
    {
        const auto tonalDistance = [] (const Features& f, const Target& t)
        {
            double s = 0.0; int n = 0;
            for (int i = 0; i < numPoints; ++i)
                if (pointHz (i) >= 40.0 && pointHz (i) <= 14000.0)
                {
                    const double d = f.tonal[(size_t) i] - t.tonal[(size_t) i];
                    s += d * d; ++n;
                }
            return (float) std::sqrt (s / juce::jmax (1, n));
        };

        for (int s = 0; s < testmaterial::numStyles; ++s)
        {
            const auto audio = testmaterial::make (s, sr, 12.0);
            AssistantOptions o;
            const auto p = propose (audio, sr, o);
            if (! r.check (p.valid, juce::String ("Assistent ") + testmaterial::styleName (s) + ": Vorschlag"))
                continue;
            const auto out = render (audio, sr, p.order, p.values);
            const auto fa = analyse (out, sr);
            juce::StringArray chain;
            for (auto t : p.order)
                chain.add (modules()[(size_t) t].id);
            std::printf ("     %-10s %s | %.1f -> %.1f LUFS (Ziel %.1f), TP %.2f, Ton %.2f -> %.2f dB, %d Laeufe\n", testmaterial::styleName (s),
                         chain.joinIntoString (" ").toRawUTF8(), p.before.integratedLufs, fa.integratedLufs, p.targetLufs, fa.truePeakDb,
                         tonalDistance (p.before, p.target), tonalDistance (fa, p.target), p.passes);
            r.check (std::abs (fa.integratedLufs - p.targetLufs) <= 0.5f,
                     juce::String ("Assistent ") + testmaterial::styleName (s) + ": Streaming-Ziel -14 LUFS getroffen (" + juce::String (fa.integratedLufs, 2) + ")");
            r.check (fa.truePeakDb <= p.ceilingDb + 0.3f, juce::String ("Assistent ") + testmaterial::styleName (s) + ": True Peak unter -1 dB (+0,3 Messrand)");
            r.check (tonalDistance (fa, p.target) < tonalDistance (p.before, p.target),
                     juce::String ("Assistent ") + testmaterial::styleName (s) + ": Tonbalance näher am Ziel");
        }

        // Full Scale und eigenes Ziel
        const auto audio = testmaterial::make (testmaterial::edm, sr, 12.0);
        AssistantOptions o;
        o.loudness = Loudness::fullScale;
        auto p = propose (audio, sr, o);
        const auto rendered = render (audio, sr, p.order, p.values);
        auto fa = analyse (rendered, sr);
        // Full Scale: True Peak aus (wie üblich) - geprüft wird die Sample-Spitze gegen die Ceiling -0,1 dB
        r.check (pbtest::peakDb (rendered) <= -0.05f, "Assistent Full Scale: Sample-Spitze unter -0,1 dB Ceiling (" + juce::String (pbtest::peakDb (rendered), 2) + ")");
        r.check (p.valid && std::abs (fa.integratedLufs - p.targetLufs) <= 0.5f,
                 "Assistent Full Scale: Ziel " + juce::String (p.targetLufs, 1) + " LUFS getroffen (" + juce::String (fa.integratedLufs, 2) + ", Gain "
                 + juce::String (p.values[(size_t) moduleIndex ("max")][0], 1) + " dB, " + juce::String (p.passes) + " Laeufe)");
        o.loudness = Loudness::custom;
        o.customLufs = -11.0f;
        o.intensity = 0;
        p = propose (audio, sr, o);
        fa = analyse (render (audio, sr, p.order, p.values), sr);
        r.check (p.valid && std::abs (fa.integratedLufs + 11.0f) <= 0.5f, "Assistent eigenes Ziel -11 LUFS, Dezent (" + juce::String (fa.integratedLufs, 2) + ")");

        // Laut (-9) und Club (-6): Ziel getroffen, True Peak unter -1 dBTP, Clipper 2 direkt vor dem Maximizer
        for (auto l : { Loudness::loud, Loudness::club })
        {
            AssistantOptions lo;
            lo.loudness = l;
            const auto pl = propose (audio, sr, lo);
            const auto fl = analyse (render (audio, sr, pl.order, pl.values), sr);
            const auto name = juce::String (l == Loudness::loud ? "Laut" : "Club");
            const auto n = pl.order.size();
            r.check (pl.valid && n >= 2 && pl.order[n - 2] == moduleIndex ("clip") && pl.order[n - 1] == moduleIndex ("max"),
                     "Assistent " + name + ": Clipper 2 direkt vor dem Maximizer");
            r.check (std::abs (fl.integratedLufs - pl.targetLufs) <= 0.5f,
                     "Assistent " + name + ": Ziel " + juce::String (pl.targetLufs, 0) + " LUFS getroffen (" + juce::String (fl.integratedLufs, 2) + ")");
            r.check (fl.truePeakDb <= -0.7f, "Assistent " + name + ": True Peak unter -1 dBTP (+0,3 Messrand, " + juce::String (fl.truePeakDb, 2) + ")");
        }

        // Lautheits-Strecke gegen die bisherige (Maximizer allein), Club -6 LUFS: gleiche Lautheit, Verzerrung nicht schlechter
        const auto hiphop = testmaterial::make (testmaterial::hiphop, sr, 12.0);
        const auto before = loudnessRun (hiphop, -6.0f, true), after = loudnessRun (hiphop, -6.0f, false);
        r.check (std::abs (after.lufs - before.lufs) <= 0.5f && after.dist <= before.dist + 1.0f,
                 "Lautheits-Strecke -6 LUFS (Hip-Hop): neu " + juce::String (after.lufs, 2) + " LUFS / Verzerrung " + juce::String (after.dist, 1)
                 + " dB, bisher " + juce::String (before.lufs, 2) + " / " + juce::String (before.dist, 1) + " dB");
    }

    return r.finish();
}
