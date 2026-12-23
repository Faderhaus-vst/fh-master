#include "Genres.h"

using namespace juce;

namespace pbm
{
    namespace
    {
        // Stützpunkte der Tonbalance (Hz) und Werte je Genre in dB (relativ, wird normiert)
        constexpr int numAnchors = 11;
        const double anchorHz[numAnchors] = { 30, 60, 100, 200, 400, 800, 1600, 3200, 6400, 10000, 16000 };

        Curve curveFrom (const float (&db)[numAnchors])
        {
            Curve c {};
            for (int i = 0; i < numPoints; ++i)
            {
                const double hz = pointHz (i);
                if (hz <= anchorHz[0])
                    c[(size_t) i] = db[0];
                else if (hz >= anchorHz[numAnchors - 1])
                    c[(size_t) i] = db[numAnchors - 1] - (float) (6.0 * std::log2 (hz / anchorHz[numAnchors - 1]));
                else
                    for (int a = 0; a + 1 < numAnchors; ++a)
                        if (hz >= anchorHz[a] && hz < anchorHz[a + 1])
                        {
                            const double t = std::log (hz / anchorHz[a]) / std::log (anchorHz[a + 1] / anchorHz[a]);
                            c[(size_t) i] = (float) (db[a] + t * (db[a + 1] - db[a]));
                        }
            }
            normaliseCurve (c);
            return c;
        }

        struct GenreDef
        {
            const char* key;
            float db[numAnchors];
            float width, plr, fullScale, tempo, pulse, onsets, vocal, tolerance;
        };

        const GenreDef defs[numGenres] = {
            //                 30    60   100   200   400   800  1.6k  3.2k  6.4k   10k   16k   width  plr   FS    bpm   pulse ons  voc  tol
            { "g.pop",       { -6.0f, 0.0f, 1.0f, 0.0f,-1.0f,-2.0f,-3.0f,-4.0f,-6.0f, -9.0f,-13.0f }, -9.0f,  9.0f, -9.0f, 115, 0.55f, 4.5f, -2.0f, 2.5f },
            { "g.hiphop",    { -1.0f, 3.5f, 3.0f, 0.0f,-2.0f,-4.0f,-5.0f,-6.0f,-8.0f,-10.0f,-14.0f }, -11.0f, 9.0f, -8.0f,  88, 0.60f, 4.0f, -3.0f, 2.5f },
            { "g.edm",       { -1.5f, 2.5f, 2.0f,-1.0f,-3.0f,-4.0f,-4.0f,-4.5f,-5.5f, -7.5f,-11.0f }, -7.0f,  8.0f, -7.0f, 126, 0.75f, 6.0f, -3.5f, 2.5f },
            { "g.rock",      { -9.0f,-3.0f, 0.0f, 0.5f, 0.5f,-0.5f,-2.0f,-4.0f,-7.0f,-10.0f,-15.0f }, -10.0f, 9.0f, -9.0f, 122, 0.55f, 5.0f, -2.0f, 2.5f },
            { "g.metal",     {-10.0f,-3.0f, 0.0f, 0.0f,-0.5f,-0.5f,-1.0f,-2.5f,-5.5f, -8.5f,-13.5f }, -9.0f,  8.0f, -8.0f, 140, 0.60f, 7.0f, -1.5f, 2.5f },
            { "g.rnb",       { -4.0f, 2.0f, 2.0f, 0.0f,-1.0f,-3.0f,-4.0f,-5.0f,-7.0f,-10.0f,-14.0f }, -9.0f, 10.0f,-10.0f,  95, 0.50f, 3.5f, -2.5f, 2.5f },
            { "g.acoustic",  {-14.0f,-7.0f,-3.0f, 0.0f, 0.5f,-0.5f,-2.0f,-4.0f,-7.0f,-10.0f,-15.0f }, -11.0f,12.0f,-12.0f, 100, 0.35f, 3.0f, -1.5f, 3.0f },
            { "g.jazz",      {-12.0f,-4.0f,-1.0f, 0.0f, 0.0f,-1.0f,-3.0f,-6.0f,-9.0f,-12.0f,-17.0f }, -9.0f, 14.0f,-14.0f, 130, 0.40f, 4.0f, -3.0f, 3.0f },
            { "g.orchestral",{-12.0f,-6.0f,-3.0f,-1.0f, 0.0f, 0.0f,-2.0f,-5.0f,-9.0f,-13.0f,-19.0f }, -6.0f, 17.0f,-18.0f,   0, 0.15f, 1.5f, -2.0f, 3.5f },
            { "g.lofi",      { -8.0f, 1.0f, 2.0f, 1.0f, 0.0f,-2.0f,-4.0f,-7.0f,-11.0f,-16.0f,-24.0f}, -10.0f,11.0f,-12.0f,  82, 0.55f, 3.0f, -4.0f, 3.0f },
        };

        float bandOf (const Curve& c, int b)
        {
            static const double edges[Features::numBands + 1] = { 20.0, 60.0, 250.0, 800.0, 3000.0, 8000.0, 20000.0 };
            return curveMean (c, edges[b], edges[b + 1]);
        }

        float rmsDiff (const Curve& a, const Curve& b, double lo, double hi)
        {
            double s = 0.0;
            int n = 0;
            for (int i = 0; i < numPoints; ++i)
                if (pointHz (i) >= lo && pointHz (i) <= hi)
                {
                    const double d = a[(size_t) i] - b[(size_t) i];
                    s += d * d;
                    ++n;
                }
            return n > 0 ? (float) std::sqrt (s / n) : 0.0f;
        }
    }

    const std::vector<Target>& genreTargets()
    {
        static const std::vector<Target> list = []
        {
            std::vector<Target> v;
            for (auto& d : defs)
            {
                Target t;
                t.nameKey = d.key;
                t.tonal = curveFrom (d.db);
                t.widthDb = d.width;
                t.plrDb = d.plr;
                t.fullScaleLufs = d.fullScale;
                t.tempoBpm = d.tempo;
                t.pulse = d.pulse;
                t.onsetsPerSecond = d.onsets;
                t.vocalDb = d.vocal;
                t.toleranceDb = d.tolerance;
                v.push_back (t);
            }
            return v;
        }();
        return list;
    }

    int stabilizerTargetFor (int genre) noexcept
    {
        // Stabilizer-Ziele: 0 Ausgewogen, 1 Pop, 2 Rock, 3 Hip-Hop, 4 Elektronisch, 5 Akustik, 6 Orchester, 7 Warm, 8 Hell, 9 Linear
        static const int map[numGenres] = { 1, 3, 4, 2, 2, 3, 5, 5, 6, 7 };
        return isPositiveAndBelow (genre, numGenres) ? map[genre] : 0;
    }

    Detection detectGenre (const Features& f)
    {
        Detection d;
        if (! f.valid)
            return d;

        const auto& targets = genreTargets();
        std::array<float, numGenres> dist {};
        for (int g = 0; g < numGenres; ++g)
        {
            const auto& t = targets[(size_t) g];
            // Tonbalance in sechs Bändern (Sub und Bass sind das deutlichste Merkmal)
            static const float bandWeight[Features::numBands] = { 1.2f, 1.0f, 0.5f, 0.6f, 0.8f, 0.7f };
            float tonal = 0.0f;
            for (int b = 0; b < Features::numBands; ++b)
                tonal += bandWeight[b] * jmin (3.0f, std::abs (f.band (b) - bandOf (t.tonal, b)) / 4.0f);

            // Puls: Tempo (Halb/Doppelt gefaltet, mit kleinem Abzug) und ob überhaupt einer erwartet wird
            float tempo = 0.0f;
            if (t.tempoBpm > 0.0f && f.tempoBpm > 0.0f)
            {
                float oct = std::abs (std::log2 (f.tempoBpm / t.tempoBpm));
                oct = jmin (oct, std::abs (oct - 1.0f) + 0.12f);
                tempo = jmin (3.0f, oct / 0.12f);
            }
            else if (t.tempoBpm <= 0.0f)
                tempo = jmin (3.0f, f.pulse * 4.0f);
            else
                tempo = 2.0f;
            const float onsets = jmin (2.0f, std::abs (std::log2 (jmax (0.3f, f.onsetsPerSecond) / t.onsetsPerSecond)) / 0.8f);

            // Breite und Lautheitsbereich (Mischungen vor dem Mastering: nur grob)
            const float width = jmin (2.0f, std::abs (jlimit (-25.0f, 0.0f, f.widthDb) - t.widthDb) / 6.0f);
            const float lraWant = t.plrDb > 14.0f ? 9.0f : t.plrDb > 11.0f ? 5.0f : 3.0f;
            const float lra = jmin (2.0f, std::abs (f.lraLu - lraWant) / 4.0f);

            dist[(size_t) g] = tonal + 1.0f * tempo + 0.3f * onsets + 0.4f * width + 0.5f * lra;
        }

        // weiche Zuordnung
        float sum = 0.0f;
        for (int g = 0; g < numGenres; ++g)
        {
            d.score[(size_t) g] = std::exp (-dist[(size_t) g] * 1.2f);
            sum += d.score[(size_t) g];
        }
        int best = 0, second = -1;
        for (int g = 0; g < numGenres; ++g)
        {
            d.score[(size_t) g] /= jmax (1.0e-9f, sum);
            if (d.score[(size_t) g] > d.score[(size_t) best])
                best = g;
        }
        for (int g = 0; g < numGenres; ++g)
            if (g != best && (second < 0 || d.score[(size_t) g] > d.score[(size_t) second]))
                second = g;
        d.best = best;
        d.confidence = jlimit (0.0f, 1.0f, d.score[(size_t) best] - (second >= 0 ? d.score[(size_t) second] : 0.0f));
        return d;
    }

    Target targetFromReferences (const std::vector<Features>& refs, const String& name)
    {
        Target t;
        t.nameKey = name;
        t.custom = true;
        t.hasVocal = false;   // aus Dateien lässt sich keine Gesangsbalance ableiten (kein Rebalance)
        if (refs.empty())
            return t;
        Curve sum {};
        float width = 0, plr = 0, lufs = 0, tempo = 0, pulse = 0, onsets = 0;
        double spread = 0.0;
        for (auto& f : refs)
        {
            for (int i = 0; i < numPoints; ++i)
                sum[(size_t) i] += f.tonal[(size_t) i];
            width += f.widthDb;
            plr += f.plrDb;
            lufs += f.integratedLufs;
            tempo += f.tempoBpm;
            pulse += f.pulse;
            onsets += f.onsetsPerSecond;
        }
        const float k = 1.0f / (float) refs.size();
        for (auto& v : sum)
            v *= k;
        normaliseCurve (sum);
        t.tonal = sum;
        for (auto& f : refs)
            spread += rmsDiff (f.tonal, sum, 30.0, 16000.0);
        t.toleranceDb = jlimit (1.5f, 4.0f, 1.5f + (float) (spread * k));
        t.widthDb = width * k;
        t.plrDb = plr * k;
        t.fullScaleLufs = jlimit (-20.0f, -5.0f, lufs * k);
        t.tempoBpm = tempo * k;
        t.pulse = pulse * k;
        t.onsetsPerSecond = onsets * k;
        return t;
    }

    File customTargetFolder()
    {
        const auto docs = File::getSpecialLocation (File::userDocumentsDirectory);
        const auto folder = docs.getChildFile ("Faderhaus").getChildFile ("FH Master").getChildFile ("Targets");
        if (! folder.isDirectory())
        {
            // einmalige Übernahme aus dem alten Ordner (dort hieß das Plugin noch "PB Master")
            const auto old = docs.getChildFile ("Patchbay").getChildFile ("PB Master").getChildFile ("Targets");
            if (old.isDirectory() && folder.getParentDirectory().createDirectory())
                old.copyDirectoryTo (folder);
        }
        return folder;
    }

    bool saveCustomTarget (const Target& t)
    {
        auto folder = customTargetFolder();
        if (! folder.createDirectory())
            return false;
        XmlElement x ("PBTARGET");
        x.setAttribute ("name", t.nameKey);
        x.setAttribute ("tolerance", t.toleranceDb);
        x.setAttribute ("width", t.widthDb);
        x.setAttribute ("plr", t.plrDb);
        x.setAttribute ("fullScale", t.fullScaleLufs);
        x.setAttribute ("tempo", t.tempoBpm);
        x.setAttribute ("pulse", t.pulse);
        x.setAttribute ("onsets", t.onsetsPerSecond);
        StringArray values;
        for (auto v : t.tonal)
            values.add (String (v, 2));
        x.setAttribute ("tonal", values.joinIntoString (" "));
        const auto safe = File::createLegalFileName (t.nameKey).trim();
        return x.writeTo (folder.getChildFile ((safe.isEmpty() ? String ("Target") : safe) + ".pbtarget"));
    }

    std::vector<Target> loadCustomTargets()
    {
        std::vector<Target> list;
        auto files = customTargetFolder().findChildFiles (File::findFiles, false, "*.pbtarget");
        files.sort();
        for (auto& f : files)
        {
            auto x = XmlDocument::parse (f);
            if (x == nullptr || ! x->hasTagName ("PBTARGET"))
                continue;
            Target t;
            t.custom = true;
            t.hasVocal = false;
            t.nameKey = x->getStringAttribute ("name", f.getFileNameWithoutExtension());
            t.toleranceDb = (float) x->getDoubleAttribute ("tolerance", 2.5);
            t.widthDb = (float) x->getDoubleAttribute ("width", -9.0);
            t.plrDb = (float) x->getDoubleAttribute ("plr", 9.0);
            t.fullScaleLufs = (float) x->getDoubleAttribute ("fullScale", -9.0);
            t.tempoBpm = (float) x->getDoubleAttribute ("tempo", 0.0);
            t.pulse = (float) x->getDoubleAttribute ("pulse", 0.5);
            t.onsetsPerSecond = (float) x->getDoubleAttribute ("onsets", 4.0);
            auto values = StringArray::fromTokens (x->getStringAttribute ("tonal"), " ", {});
            if (values.size() != numPoints)
                continue;
            for (int i = 0; i < numPoints; ++i)
                t.tonal[(size_t) i] = values[i].getFloatValue();
            list.push_back (t);
        }
        return list;
    }
}
