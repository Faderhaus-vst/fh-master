// PB Master: die 22 eingebauten Module. Jedes ist wortwörtlich ein ganzes PB-Plugin (Prozessor, Anzeige, Wörterbuch aus
// dem Plugin-Repo, beim Konfigurieren per tools/import_modules.py eingebunden), eingebettet über Engine/Embedded.h.
// Parameter und Farbe kommen aus dem Plugin selbst; Master fügt nur Kette, Assistent, Kachelnamen und Preset-IDs hinzu.
#include "ModuleSpec.h"
#include "Embedded.h"
#include "Modules/match/MatchEqDsp.h"

using namespace juce;

// Öffentliche Schnittstelle von PB Match EQ (Source/Plugin.cpp): Kern des eingebetteten Plugins für den Assistenten
namespace pbm_match { MatchEqDsp& matchDsp (pb::Processor&); }

namespace pbm
{
    ParamSpec pReal (String id, String key, float min, float max, float def, String unit, float centre, int decimals)
    {
        ParamSpec p; p.id = id; p.key = key; p.kind = Kind::real; p.min = min; p.max = max; p.def = def;
        p.unit = unit; p.centre = centre; p.decimals = decimals; return p;
    }
    ParamSpec pPct (String id, String key, float def01)
    {
        ParamSpec p; p.id = id; p.key = key; p.kind = Kind::percent; p.min = 0.0f; p.max = 1.0f; p.def = def01; return p;
    }
    ParamSpec pDb (String id, String key, float min, float max, float def)
    {
        ParamSpec p; p.id = id; p.key = key; p.kind = Kind::db; p.min = min; p.max = max; p.def = def; p.unit = "dB"; return p;
    }
    ParamSpec pHz (String id, String key, float min, float max, float def)
    {
        ParamSpec p; p.id = id; p.key = key; p.kind = Kind::hz; p.min = min; p.max = max; p.def = def; p.unit = "Hz"; return p;
    }
    ParamSpec pMs (String id, String key, float min, float max, float def)
    {
        ParamSpec p; p.id = id; p.key = key; p.kind = Kind::ms; p.min = min; p.max = max; p.def = def; p.unit = "ms"; return p;
    }
    ParamSpec pChoice (String id, String key, StringArray choices, int def)
    {
        ParamSpec p; p.id = id; p.key = key; p.kind = Kind::choice; p.min = 0.0f; p.max = (float) (choices.size() - 1);
        p.def = (float) def; p.choices = choices; return p;
    }
    ParamSpec pBool (String id, String key, bool def)
    {
        ParamSpec p; p.id = id; p.key = key; p.kind = Kind::toggle; p.min = 0.0f; p.max = 1.0f; p.def = def ? 1.0f : 0.0f; return p;
    }

    namespace
    {
        /** Parameter und Farbe (pc) eines eingebetteten Plugins: einmal eine Instanz anlegen und lesen. */
        void readEmbedded (ModuleInfo& info)
        {
            EmbeddedModule prototype (info.id);
            info.params = specsOf (prototype.parameters());
            info.colour = prototype.processor().getPluginColour().getARGB();
        }

        /** Kern des Match EQ eines Moduls, nullptr wenn es keiner ist. */
        pbm_match::MatchEqDsp* matchCore (ModuleDsp* m)
        {
            auto* e = dynamic_cast<EmbeddedModule*> (m);
            return e != nullptr && e->id == "match" ? &pbm_match::matchDsp (e->processor()) : nullptr;
        }
    }

    void EmbeddedModule::setOffline (bool b)
    {
        if (auto* core = matchCore (this))
            core->setSynchronousDesign (b);   // Probelauf: Korrektur sofort rechnen statt im Hintergrund
    }

    bool matchLearn (ModuleDsp* m, const AudioBuffer<float>& audio, double sampleRate, bool reference, const String& name)
    {
        auto* core = matchCore (m);
        if (core == nullptr)
            return false;
        pbm_match::matcheq::Curve c {};
        if (! pbm_match::MatchEqDsp::learnOffline (audio, sampleRate, c))
            return false;
        core->setCurve (reference ? pbm_match::MatchEqDsp::reference : pbm_match::MatchEqDsp::own, c, name);
        return true;
    }

    String matchCurvesToString (ModuleDsp* m)
    {
        auto* core = matchCore (m);
        if (core == nullptr)
            return {};
        const auto c = core->getCurves();
        const auto join = [] (const pbm_match::matcheq::Curve& curve)
        {
            StringArray s;
            for (auto v : curve) s.add (String (v, 2));
            return s.joinIntoString (" ");
        };
        StringArray lines;
        if (c.hasRef) lines.add ("R|" + c.refName + "|" + join (c.ref));
        if (c.hasOwn) lines.add ("O||" + join (c.own));
        return lines.joinIntoString ("\n");
    }

    void matchCurvesFromString (ModuleDsp* m, const String& text)
    {
        auto* core = matchCore (m);
        if (core == nullptr)
            return;
        for (auto& line : StringArray::fromLines (text))
        {
            const auto parts = StringArray::fromTokens (line, "|", {});
            if (parts.size() < 3) continue;
            const auto values = StringArray::fromTokens (parts[2], " ", {});
            if (values.size() != pbm_match::matcheq::numPoints) continue;
            pbm_match::matcheq::Curve c {};
            for (int i = 0; i < values.size(); ++i)
                c[(size_t) i] = values[i].getFloatValue();
            core->setCurve (parts[0] == "R" ? pbm_match::MatchEqDsp::reference : pbm_match::MatchEqDsp::own, c, parts[1]);
        }
    }

    bool matchHasCurves (ModuleDsp* m)
    {
        if (auto* core = matchCore (m))
        {
            const auto c = core->getCurves();
            return c.hasRef && c.hasOwn;
        }
        return false;
    }

    const std::vector<ModuleInfo>& modules()
    {
        static const std::vector<ModuleInfo> list = []
        {
            std::vector<ModuleInfo> m;
            // Typ-Index = Platz in dieser Liste (neue Module nur hinten anhängen); Farbe = Plugin-Farbe des Plugins.
            // "bass" (FH Bass Control) ist durch "bass2" (FH Bass Control 2) abgelöst: bleibt nur für alte Projekte.
            const char* all[] = { "eq", "mb", "sat", "img", "ts", "spec", "max", "lim", "vcomp", "vlim",
                                  "veq", "tape", "low", "bass", "stab", "clar", "match", "unl", "reb", "stem",
                                  "bass2", "clip" };
            for (auto* id : all)
            {
                ModuleInfo info;
                info.id = id;
                info.nameKey = "m." + String (id);
                info.embedded = true;
                info.legacy = info.id == "bass";
                readEmbedded (info);
                const String moduleId (id);
                info.create = [moduleId] { return std::make_unique<EmbeddedModule> (moduleId); };
                m.push_back (std::move (info));
            }
            return m;
        }();
        return list;
    }

    int moduleIndex (const String& id)
    {
        const auto& m = modules();
        for (size_t i = 0; i < m.size(); ++i)
            if (m[i].id == id)
                return (int) i;
        return -1;
    }

    const std::vector<int>& menuOrder()
    {
        static const std::vector<int> order = []
        {
            // Klangkette von vorne nach hinten: Reparatur, Ton, Dynamik, Farbe, Raum, Lautheit
            const char* ids[] = { "unl", "match", "eq", "veq", "stem", "spec", "reb", "low", "bass2", "mb", "vcomp",
                                  "ts", "sat", "tape", "stab", "clar", "img", "clip", "max", "lim", "vlim" };
            std::vector<int> v;
            for (auto* id : ids)
                if (const int t = moduleIndex (id); t >= 0 && ! modules()[(size_t) t].legacy)
                    v.push_back (t);
            for (int t = 0; t < numModules(); ++t)   // was oben fehlt, hinten anhängen
                if (! modules()[(size_t) t].legacy && std::find (v.begin(), v.end(), t) == v.end())
                    v.push_back (t);
            return v;
        }();
        return order;
    }
}
