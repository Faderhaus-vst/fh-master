#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

/** PB Master: Beschreibung der eingebauten Module (die Modul-Plugins, eingebunden per tools/import_modules.py).

    Jedes Modul hat eine feste Parameterliste (ParamSpec). Daraus entstehen
      - die Host-Parameter "<modul>_<id>" (Plugin.cpp),
      - die kompakte Bedienoberfläche (Ui/ModulePanel.h),
      - die Werte, mit denen der Kern rechnet: ein float-Feld in derselben Reihenfolge (roh, wie angezeigt:
        dB, Hz, ms, 0..1 bei Prozent, Index bei Auswahl, 0/1 bei Schaltern).
    Live kommen die Werte aus dem Parameterbaum, im Assistenten (Probelauf ohne Host) aus einem eigenen Feld. */
namespace pbm
{
    enum class Kind { real, percent, db, hz, ms, choice, toggle };

    struct ParamSpec
    {
        juce::String id;        // ohne Modul-Präfix, z.B. "b1_gain"
        juce::String key;       // Wörterbuch-Schlüssel des Namens, z.B. "p.gain"
        Kind kind = Kind::real;
        float min = 0.0f, max = 1.0f, def = 0.0f;
        juce::String unit;      // nur real: "%", ":1", "dB" ...
        float centre = 0.0f;    // real: Reglermitte
        int decimals = 1;
        juce::StringArray choices;   // Schlüssel
        int band = -1;          // Band (0..), -1 = gilt für das ganze Modul
    };

    ParamSpec pReal (juce::String id, juce::String key, float min, float max, float def, juce::String unit = {}, float centre = 0.0f, int decimals = 1);
    ParamSpec pPct (juce::String id, juce::String key, float def01);
    ParamSpec pDb (juce::String id, juce::String key, float min, float max, float def);
    ParamSpec pHz (juce::String id, juce::String key, float min, float max, float def);
    ParamSpec pMs (juce::String id, juce::String key, float min, float max, float def);
    ParamSpec pChoice (juce::String id, juce::String key, juce::StringArray choices, int def);
    ParamSpec pBool (juce::String id, juce::String key, bool def);

    /** Ein laufender Kern. Werte: Feld in der Reihenfolge der ParamSpec-Liste des Moduls. */
    class ModuleDsp
    {
    public:
        virtual ~ModuleDsp() = default;
        virtual void prepare (double sampleRate, int maxBlockSize, int numChannels) = 0;
        virtual void reset() = 0;
        virtual void process (juce::AudioBuffer<float>&, const float* values) = 0;

        /** Latenz in Samples nach dem letzten process() (bzw. nach prepare). */
        virtual int latency() const { return 0; }

        /** Für die Kachel: größte Pegeländerung im letzten Block (dB, negativ = Absenkung). */
        virtual float activityDb() const { return 0.0f; }

        /** Kerne mit eigenem Hintergrund-Thread rechnen im Probelauf synchron (Match EQ). */
        virtual void setOffline (bool) {}
    };

    struct ModuleInfo
    {
        juce::String id;          // "eq"
        juce::String nameKey;     // "m.eq"
        juce::uint32 colour = 0;  // Plugin-Farbe (pc) des eingebetteten Plugins, gelesen in Modules.cpp
        int numBands = 0;         // > 0: Bedienoberfläche mit Band-Auswahl
        bool embedded = false;    // ganzes Plugin eingebettet (Engine/Embedded.h): Parameter = die des Plugins
        bool legacy = false;      // abgelöst (es gibt eine "2"): nur noch für alte Projekte, nicht mehr im "+"-Menü
        std::vector<ParamSpec> params;
        std::function<std::unique_ptr<ModuleDsp>()> create;

        int indexOf (const juce::String& paramId) const
        {
            for (size_t i = 0; i < params.size(); ++i)
                if (params[i].id == paramId)
                    return (int) i;
            return -1;
        }
        std::vector<float> defaults() const
        {
            std::vector<float> v;
            for (auto& p : params)
                v.push_back (p.def);
            return v;
        }
    };

    /** Alle Module in fester Reihenfolge (Index = Modultyp). Nie umsortieren: die Reihenfolge ist egal für
        gespeicherte Projekte (die IDs zählen), aber Tests und Assistent benutzen die Indizes über moduleIndex. */
    const std::vector<ModuleInfo>& modules();
    int moduleIndex (const juce::String& id);
    /** Module für das "+"-Menü in Kettenreihenfolge, ohne abgelöste (legacy). */
    const std::vector<int>& menuOrder();
    inline int numModules() { return (int) modules().size(); }

    /** Match EQ: Referenz- (reference = true) bzw. eigene Kurve aus Audio lernen; nicht auf dem Audio-Thread. */
    bool matchLearn (ModuleDsp*, const juce::AudioBuffer<float>&, double sampleRate, bool reference, const juce::String& name);
    bool matchHasCurves (ModuleDsp*);
    juce::String matchCurvesToString (ModuleDsp*);           // gelernte Kurven für den Zustand
    void matchCurvesFromString (ModuleDsp*, const juce::String&);

    /** Volle Parameter-ID "<modul>_<param>". */
    /** Host-ID eines Modul-Parameters: "<modul>_<id>". Ausnahme: ein eigenes "solo" des Plugins (Low End, Spectral, Bass Control)
        hätte dieselbe ID wie das Solo des Moduls in der Kette (soloId) und heißt daher "<modul>_inner_solo". Das Modul-Solo behält
        seine ID, denn dessen Wert steht in alten Projekten; das innere Solo kommt dort aus dem Zustand des Plugins (EMBEDDED). */
    inline juce::String paramId (const ModuleInfo& m, const ParamSpec& p)
    {
        const bool taken = p.id == "solo" || p.id == "on" || p.id == "pos";
        return m.id + (taken ? "_inner_" : "_") + p.id;
    }
    inline juce::String onId (const ModuleInfo& m)   { return m.id + "_on"; }
    inline juce::String soloId (const ModuleInfo& m) { return m.id + "_solo"; }
    inline juce::String posId (const ModuleInfo& m)  { return m.id + "_pos"; }
}
