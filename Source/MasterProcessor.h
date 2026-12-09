#pragma once

#include "PbPlugin.h"
#include "MasterDsp.h"
#include "Engine/Params.h"
#include "Services.h"

/** PB Master: Mastering-Suite mit Assistent. Kette aus den eingebauten Modulen, Gain Match, Referenzen, Dither.
    Die Kette ist über Parameter gespeichert ("<modul>_pos" = Platz 1..22, 0 = nicht in der Kette): so landen
    Reihenfolge und Auswahl in Presets, Projekt und Undo-Verlauf, ohne eigenen Zustand. */
/** Die eingebetteten Plugins (live) entstehen vor dem Parameterbaum von PB Master, damit dessen verknüpfte
    Parameter auf sie zeigen können - und sterben erst nach ihm. Darum eine eigene Basisklasse vor pb::Processor. */
struct EmbeddedHolder
{
    EmbeddedHolder();
    std::array<std::unique_ptr<pbm::EmbeddedModule>, pbm::maxModules> embedded;
    std::array<pbm::EmbeddedModule*, pbm::maxModules> embeddedPointers() const;
};

class MasterProcessor : private EmbeddedHolder,
                        public pb::Processor,
                        private juce::Timer
{
public:
    MasterProcessor();
    ~MasterProcessor() override;

    static pb::Layout createLayout (const std::array<pbm::EmbeddedModule*, pbm::maxModules>&);

    /** Eingebettetes Plugin eines Modultyps (live), nullptr = Modul ist nur ein DSP-Kern. */
    pb::Processor* embeddedProcessor (int type) const
    {
        return juce::isPositiveAndBelow (type, pbm::maxModules) && embedded[(size_t) type] != nullptr ? &embedded[(size_t) type]->processor() : nullptr;
    }

    juce::StringArray getEditorParameters() const override;
    juce::Point<int> getEditorSize() const override { return { 1600, 900 }; }   // Grundgröße (100 %), skaliert 75-150 %
    juce::AudioProcessorEditor* createEditor() override;

    /** Fenstergröße in Prozent/100 (0,75 .. 1,5): im Projekt gespeichert, die zuletzt gewählte gilt für neue Instanzen. */
    float getUiScale() const noexcept { return uiScale; }
    void setUiScale (float);
    std::function<void()> onUiScaleChanged;
    juce::Colour getPluginColour() const override { return ds::alu::pluginColour ("Master"); }
    std::vector<pb::Preset> getFactoryPresets() const override;

    void prepareDsp (double sampleRate, int maxBlockSize, int numChannels) override;
    void resetDsp() override;
    void processDsp (juce::AudioBuffer<float>&) override;
    void setStateInformation (const void* data, int sizeInBytes) override;
    /** Ältere Projekte und Nutzer-Presets kennen den Clipper 2 noch nicht: dort bleibt er aus der Kette. */
    float valueForMissingParameter (const juce::String& id, float defaultNormalised) const override;
    void getStateInformation (juce::MemoryBlock&) override;

    //--- Kette (Message-Thread) -----------------------------------------------------------------
    /** Modultypen in der Reihenfolge der Kette. */
    std::vector<int> getChainOrder() const;
    void setChainOrder (const std::vector<int>& types);
    void addModule (int type, int atIndex = -1);
    void removeModule (int type);
    bool isInChain (int type) const;
    bool isModuleOn (int type) const;
    bool isModuleSolo (int type) const;
    void setModuleOn (int type, bool);
    void setModuleSolo (int type, bool);

    /** Wert eines Modul-Parameters (roh) lesen / setzen (mit Geste, für den Host sichtbar). */
    float moduleValue (int type, int paramIndex) const;
    void setModuleValue (int type, int paramIndex, float rawValue);
    void setParam (const juce::String& id, float rawValue);

    MasterDsp dsp;
    pbm::History history { *this };
    pbm::AssistantService assistant { *this };
    pbm::ReferenceService references { *this };

    /** PB_DEMO: Testmaterial durch Assistent und Kette (Vorschaubilder ohne Host). */
    void runDemo();

private:
    bool demoDone = false;
    float uiScale = 1.0f;
    static juce::PropertiesFile& globalSettings();
    void timerCallback() override;
    void ensureInstances();
    void buildState();

    struct Live
    {
        std::array<std::atomic<float>*, pbm::maxModules> pos {}, on {}, solo {};
        std::array<std::vector<std::atomic<float>*>, pbm::maxModules> raw;
        std::array<std::vector<float>, pbm::maxModules> values;
    } live;

    pbm::ChainState state;
    std::atomic<float>* g[9] {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MasterProcessor)
};
