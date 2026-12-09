#pragma once

#include "ModuleSpec.h"
#include "PbPlugin.h"

/** PB Master: ein Modul, das ein ganzes PB-Plugin einbettet (Prozessor-Klasse aus dem Plugin-Repo, im Build-Ordner unter pbm/Modules/<id>/Plugin.cpp,
    beim Konfigurieren per tools/import_modules.py eingebunden). Gerechnet wird mit dem processDsp() des Plugins, die Oberfläche ist sein
    eigener Kit-Editor (ohne Kopf, siehe Ui/MasterView.cpp).

    Zwei Arten von Instanzen:
      - live (linked = true): gehört dem MasterProcessor, ihre Parameter sind mit den Host-Parametern
        "<modul>_<id>" verknüpft (LinkedParam in Params.cpp). Die Werte im Feld von process() werden ignoriert.
      - Probelauf (Assistent, Tests): eigener Prozessor, die Werte im Feld werden vor jedem Block übernommen. */
namespace pbm
{
    class EmbeddedModule : public ModuleDsp
    {
    public:
        explicit EmbeddedModule (const juce::String& moduleId);
        ~EmbeddedModule() override;

        void prepare (double sampleRate, int maxBlockSize, int numChannels) override;
        void reset() override;
        void process (juce::AudioBuffer<float>&, const float* values) override;
        int latency() const override;
        void setOffline (bool) override;   // Match EQ: Korrektur synchron (Modules.cpp)

        pb::Processor& processor() noexcept { return *proc; }

        /** Parameter des Plugins ohne Bypass, in der Reihenfolge der ParamSpec-Liste des Moduls. */
        const std::vector<juce::RangedAudioParameter*>& parameters() const noexcept { return params; }

        bool linked = false;
        const juce::String id;

    private:
        std::unique_ptr<pb::Processor> proc;
        std::vector<juce::RangedAudioParameter*> params;
        std::vector<float> lastValues;
        int channels = 2;
    };

    /** Parameterbeschreibung (für Felder, Assistent, Presets) aus den Parametern eines Plugins. */
    std::vector<ParamSpec> specsOf (const std::vector<juce::RangedAudioParameter*>&);

    /** Parameter eines Plugins ohne Bypass. */
    std::vector<juce::RangedAudioParameter*> pluginParameters (juce::AudioProcessor&);
}
