#include "MasterProcessor.h"
#include "Ui/MasterView.h"
#include "Engine/TestMaterial.h"

using namespace juce;
using namespace pbm;

EmbeddedHolder::EmbeddedHolder()
{
    for (int t = 0; t < numModules(); ++t)
        if (modules()[(size_t) t].embedded)
        {
            embedded[(size_t) t] = std::make_unique<EmbeddedModule> (modules()[(size_t) t].id);
            embedded[(size_t) t]->linked = true;
        }
}

std::array<EmbeddedModule*, maxModules> EmbeddedHolder::embeddedPointers() const
{
    std::array<EmbeddedModule*, maxModules> p {};
    for (size_t t = 0; t < p.size(); ++t)
        p[t] = embedded[t].get();
    return p;
}

MasterProcessor::MasterProcessor() : EmbeddedHolder(), pb::Processor (createLayout (embeddedPointers()))
{
    for (int t = 0; t < numModules(); ++t)
        if (embedded[(size_t) t] != nullptr)
            dsp.chain.install (t, embedded[(size_t) t].get());

    const auto& mods = modules();
    jassert ((int) mods.size() == maxModules);
    for (int t = 0; t < numModules(); ++t)
    {
        const auto& m = mods[(size_t) t];
        live.pos[(size_t) t] = params.getRawParameterValue (posId (m));
        live.on[(size_t) t] = params.getRawParameterValue (onId (m));
        live.solo[(size_t) t] = params.getRawParameterValue (soloId (m));
        for (auto& p : m.params)
            live.raw[(size_t) t].push_back (params.getRawParameterValue (paramId (m, p)));
        live.values[(size_t) t].assign (m.params.size(), 0.0f);
    }
    const char* ids[] = { gid::input, gid::output, gid::gainMatch, gid::dither, gid::shaping, gid::autoBlank, gid::mono,
                          gid::reference, gid::refMatch };
    for (int i = 0; i < 9; ++i)
        g[i] = params.getRawParameterValue (ids[i]);

    uiScale = jlimit (0.75f, 1.5f, (float) globalSettings().getDoubleValue ("uiScale", 1.0));
    ensureInstances();
    startTimerHz (10);
}

MasterProcessor::~MasterProcessor()
{
    stopTimer();
}

pb::Layout MasterProcessor::createLayout (const std::array<EmbeddedModule*, maxModules>& e)
{
    pb::Layout layout;
    addParameters (layout, e);
    return layout;
}

StringArray MasterProcessor::getEditorParameters() const
{
    return {};   // Ein-/Ausgang, Gain Match, Dither ... liegen in der rechten Spalte der Anzeige
}

AudioProcessorEditor* MasterProcessor::createEditor()
{
    if (SystemStats::getEnvironmentVariable ("PB_DEMO", {}).isNotEmpty())
        runDemo();
    return createMasterEditor (*this);
}

PropertiesFile& MasterProcessor::globalSettings()
{
    static PropertiesFile file ([]
    {
        PropertiesFile::Options o;
        o.applicationName = "FH Master";
        o.folderName = "Faderhaus";
        o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support";
        // Einmalige Übernahme aus dem alten Ordner (dort hieß das Plugin noch "PB Master")
        const auto file = o.getDefaultFile();
        if (! file.existsAsFile())
        {
            const auto old = file.getParentDirectory().getParentDirectory().getChildFile ("Patchbay").getChildFile ("PB Master.settings");
            if (old.existsAsFile() && file.getParentDirectory().createDirectory())
                old.copyFileTo (file);
        }
        return o;
    }());
    return file;
}

void MasterProcessor::setUiScale (float s)
{
    s = jlimit (0.75f, 1.5f, s);
    if (std::abs (s - uiScale) < 0.001f)
        return;
    uiScale = s;
    globalSettings().setValue ("uiScale", (double) s);
    globalSettings().saveIfNeeded();
    if (onUiScaleChanged)
        onUiScaleChanged();
}

float MasterProcessor::valueForMissingParameter (const String& id, float defaultNormalised) const
{
    if (id == "clip_pos")
        return 0.0f;   // Position 0 = nicht in der Kette
    return defaultNormalised;
}

std::vector<pb::Preset> MasterProcessor::getFactoryPresets() const
{
    // Ganze Ketten als Startpunkte: Position (1..n, 0 = nicht drin) + Abweichungen vom Standard in Anzeige-Einheiten.
    // Standardkette ist EQ 2, Multiband, Stereo, Clipper 2, Maximizer - was davon nicht gebraucht wird, steht auf 0.
    // FH Bass Control ist durch FH Bass Control 2 abgelöst; der ist ein Bass-Enhancer für Bassspuren (Tonhöhe, Sub)
    // und gehört nicht in Mastering-Presets - Punch und Peak Control im Bass übernehmen Low End und Multiband.
    // Clipper 2 als Soft-Clip-Stufe vor dem Maximizer: Hard mit Knie, 4x Oversampling, Detail Preserve, Auto Gain
    // (pegelgleich - der Drive bestimmt nur, wie viel von den Spitzen abgeschnitten wird).
    return {
        { "pc.start", "preset.streamingClean", { { "eq_pos", 1 }, { "mb_pos", 2 }, { "img_pos", 0 }, { "clip_pos", 3 }, { "max_pos", 4 },
            { "mb_b1used", 1 }, { "mb_b1lo", 20 }, { "mb_b1hi", 120 }, { "mb_b2used", 1 }, { "mb_b2lo", 120 }, { "mb_b2hi", 1000 },
            { "mb_b3used", 1 }, { "mb_b3lo", 1000 }, { "mb_b3hi", 6000 }, { "mb_b4used", 1 }, { "mb_b4lo", 6000 }, { "mb_b4hi", 20000 },
            { "mb_b1thr", -26 }, { "mb_b1ratio", 1.4f }, { "mb_b2thr", -24 }, { "mb_b2ratio", 1.4f }, { "mb_b3thr", -24 },
            { "mb_b3ratio", 1.4f }, { "mb_b4thr", -28 }, { "mb_b4ratio", 1.4f },
            // höchstens 1 dB je Band: sonst verliert ein bassstarker Mix 3 bis 4 dB Bass
            { "mb_b1range", -1 }, { "mb_b2range", -1 }, { "mb_b3range", -1 }, { "mb_b4range", -1 },
            { "clip_knee", 60 }, { "clip_drive", 1.5f }, { "clip_autogain", 1 }, { "clip_os", 2 }, { "clip_preserve", 50 },
            { "max_gain", 6 }, { "max_output", -1 } } },
        { "pc.start", "preset.gentlePolish", { { "eq_pos", 1 }, { "mb_pos", 0 }, { "img_pos", 0 }, { "clip_pos", 0 }, { "clar_pos", 2 }, { "max_pos", 3 },
            { "eq_b6_used", 1 }, { "eq_b6_freq", 9500 }, { "eq_b6_type", 2 }, { "eq_b6_gain", 1.0f }, { "clar_amount", 15 },
            { "max_gain", 3 }, { "max_output", -1 } } },
        { "pc.loud", "preset.loudPunchy", { { "eq_pos", 1 }, { "low_pos", 2 }, { "mb_pos", 3 }, { "img_pos", 0 }, { "clip_pos", 4 }, { "max_pos", 5 },
            { "low_contrast", 15 }, { "mb_b1used", 1 }, { "mb_b1lo", 20 }, { "mb_b1hi", 120 }, { "mb_b2used", 1 }, { "mb_b2lo", 120 }, { "mb_b2hi", 1000 },
            { "mb_b3used", 1 }, { "mb_b3lo", 1000 }, { "mb_b3hi", 6000 }, { "mb_b4used", 1 }, { "mb_b4lo", 6000 }, { "mb_b4hi", 20000 },
            { "mb_b1thr", -24 }, { "mb_b1ratio", 2 }, { "mb_b2thr", -22 }, { "mb_b2ratio", 2 },
            { "mb_b3thr", -22 }, { "mb_b3ratio", 2 }, { "mb_b4thr", -26 }, { "mb_b4ratio", 2 },
            { "mb_b1range", -1.5f }, { "mb_b2range", -1.5f }, { "mb_b3range", -1.5f }, { "mb_b4range", -1.5f },
            { "clip_knee", 50 }, { "clip_drive", 3 }, { "clip_autogain", 1 }, { "clip_os", 2 }, { "clip_preserve", 50 },
            { "max_gain", 8 }, { "max_output", -0.3f }, { "max_softclip", 10 }, { "max_character", 3 } } },
        { "pc.loud", "preset.clubReady", { { "eq_pos", 1 }, { "low_pos", 2 }, { "mb_pos", 0 }, { "img_pos", 3 }, { "clip_pos", 4 }, { "max_pos", 5 },
            { "low_contrast", 30 }, { "img_bassMono", 120 }, { "img_width3", 10 }, { "img_width4", 15 },
            { "clip_knee", 40 }, { "clip_drive", 4 }, { "clip_autogain", 1 }, { "clip_os", 2 }, { "clip_preserve", 40 },
            { "max_gain", 9 }, { "max_output", -0.3f }, { "max_softclip", 10 } } },
        { "pc.character", "preset.warmVintage", { { "veq_pos", 1 }, { "vcomp_pos", 2 }, { "tape_pos", 3 }, { "eq_pos", 0 }, { "mb_pos", 0 },
            { "img_pos", 0 }, { "clip_pos", 0 }, { "vlim_pos", 4 }, { "max_pos", 0 }, { "veq_lowBoost", 3 }, { "veq_highBoost", 2 }, { "vcomp_mode", 3 },
            { "vcomp_threshold", -14 }, { "vcomp_ratio", 1.6f }, { "tape_drive", 4 }, { "vlim_threshold", -6 } } },
        { "pc.character", "preset.wideBright", { { "eq_pos", 1 }, { "sat_pos", 2 }, { "mb_pos", 0 }, { "img_pos", 3 }, { "clip_pos", 0 }, { "max_pos", 4 },
            { "eq_b6_used", 1 }, { "eq_b6_type", 2 }, { "eq_b6_freq", 9000 }, { "eq_b6_gain", 2 }, { "sat_b3_drive", 15 }, { "sat_b3_mix", 50 },
            { "img_width3", 20 }, { "img_width4", 30 }, { "max_gain", 6 } } },
        { "pc.character", "preset.lowEndControl", { { "eq_pos", 1 }, { "low_pos", 2 }, { "mb_pos", 3 }, { "img_pos", 4 }, { "clip_pos", 0 }, { "max_pos", 5 },
            { "low_mode", 1 }, { "low_contrast", -30 }, { "mb_b1used", 1 }, { "mb_b1lo", 20 }, { "mb_b1hi", 150 }, { "mb_b1thr", -24 },
            { "mb_b1ratio", 2 }, { "mb_b1att", 20 }, { "mb_b1rel", 150 }, { "img_bassMono", 140 }, { "max_gain", 6 } } },
        { "pc.repair", "preset.restoreDynamics", { { "unl_pos", 1 }, { "eq_pos", 2 }, { "mb_pos", 0 }, { "img_pos", 0 }, { "clip_pos", 0 }, { "max_pos", 3 },
            { "unl_amount", 60 }, { "max_gain", 2 }, { "max_output", -1 } } },
        { "pc.repair", "preset.tameResonances", { { "eq_pos", 1 }, { "spec_pos", 2 }, { "stab_pos", 3 }, { "mb_pos", 0 }, { "img_pos", 0 }, { "clip_pos", 0 }, { "max_pos", 4 },
            { "spec_detect", 1 }, { "spec_thrDown", -30 }, { "stab_amount", 40 }, { "max_gain", 4 } } },
    };
}


void MasterProcessor::runDemo()
{
    if (demoDone)
        return;
    demoDone = true;
    double sr = getSampleRate();
    if (sr <= 0.0)
    {
        sr = 48000.0;
        prepareToPlay (sr, 512);
    }
    const int style = SystemStats::getEnvironmentVariable ("PB_DEMO_STYLE", "0").getIntValue();
    const auto audio = testmaterial::make (style, sr, 12.0);
    assistant.runNow (audio, sr);
    ensureInstances();
    references.addBuffer ("Demo Reference (Rock)", testmaterial::make (testmaterial::rock, sr, 12.0), sr);
    references.addBuffer ("Demo Reference (Pop)", testmaterial::make (testmaterial::acoustic, sr, 12.0), sr);
    references.select (0);
    prepareToPlay (sr, 512);

    // Messung und Spektren füllen
    AudioBuffer<float> b (2, 512);
    MidiBuffer midi;
    for (int start = 0; start + 512 <= audio.getNumSamples(); start += 512)
    {
        for (int ch = 0; ch < 2; ++ch)
            b.copyFrom (ch, 0, audio, ch, start, 512);
        processBlock (b, midi);
    }
}

//==============================================================================
void MasterProcessor::timerCallback()
{
    ensureInstances();
    if (getSampleRate() > 0.0)
        references.sampleRateChanged (getSampleRate());
    assistant.tick();
    references.tick();
    history.tick();
}

void MasterProcessor::ensureInstances()
{
    for (int t = 0; t < numModules(); ++t)
        if (live.pos[(size_t) t]->load() > 0.5f)
            dsp.chain.ensure (t);
}

void MasterProcessor::prepareDsp (double newSampleRate, int maxBlockSize, int numChannels)
{
    ensureInstances();
    dsp.prepare (newSampleRate, maxBlockSize, numChannels);

    // Latenz gleich melden: ein stiller Block füllt die Latenzangaben aller Module
    AudioBuffer<float> silence (jmax (1, numChannels), jmin (64, jmax (1, maxBlockSize)));
    silence.clear();
    buildState();
    dsp.chain.process (silence, state);
    dsp.reset();
    setDspLatency (dsp.getLatency());
}

void MasterProcessor::resetDsp() { dsp.reset(); }

void MasterProcessor::buildState()
{
    // Kette aus den Positionen (Platz 1..20, gleiche Plätze nach Typ geordnet)
    int count = 0;
    bool anySolo = false;
    std::array<std::pair<int, int>, maxModules> entries {};
    for (int t = 0; t < numModules(); ++t)
    {
        const int p = roundToInt (live.pos[(size_t) t]->load());
        if (p > 0)
        {
            entries[(size_t) count++] = { p, t };
            anySolo = anySolo || live.solo[(size_t) t]->load() > 0.5f;
        }
    }
    std::sort (entries.begin(), entries.begin() + count);

    state.count = count;
    for (int i = 0; i < count; ++i)
    {
        const int t = entries[(size_t) i].second;
        state.order[(size_t) i] = t;
        const bool on = live.on[(size_t) t]->load() > 0.5f;
        const bool solo = live.solo[(size_t) t]->load() > 0.5f;
        state.active[(size_t) t] = on && (! anySolo || solo);
        auto& v = live.values[(size_t) t];
        const auto& raw = live.raw[(size_t) t];
        for (size_t k = 0; k < v.size(); ++k)
            v[k] = raw[k]->load (std::memory_order_relaxed);
        state.values[(size_t) t] = v.data();
    }
}

void MasterProcessor::processDsp (AudioBuffer<float>& buffer)
{
    buildState();
    MasterDsp::Settings s;
    s.inputDb = g[0]->load();
    s.outputDb = g[1]->load();
    s.gainMatch = g[2]->load() > 0.5f;
    s.ditherBits = roundToInt (g[3]->load());
    s.shaping = roundToInt (g[4]->load());
    s.autoBlank = g[5]->load() > 0.5f;
    s.mono = g[6]->load() > 0.5f;
    s.reference = g[7]->load() > 0.5f;
    s.refMatch = g[8]->load() > 0.5f;
    dsp.process (buffer, s, state);
    setDspLatency (dsp.getLatency());
}

void MasterProcessor::getStateInformation (MemoryBlock& dest)
{
    assistant.writeState (params.state);
    references.writeState (params.state);
    params.state.setProperty ("uiScale", uiScale, nullptr);
    // Zustand der eingebetteten Plugins, der kein Parameter ist (gelernte Kurven, eigene Zielkurve ...):
    // ihr eigener Zustand je Modul, beim Laden nach den Parametern zurückgegeben
    params.state.removeProperty ("matchCurves", nullptr);
    auto plugins = params.state.getOrCreateChildWithName ("EMBEDDED", nullptr);
    for (int t = 0; t < numModules(); ++t)
        if (embedded[(size_t) t] != nullptr)
        {
            MemoryBlock block;
            embedded[(size_t) t]->processor().getStateInformation (block);
            plugins.setProperty (modules()[(size_t) t].id, block.toBase64Encoding(), nullptr);
        }
    pb::Processor::getStateInformation (dest);
}

void MasterProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    pb::Processor::setStateInformation (data, sizeInBytes);
    ensureInstances();
    const auto plugins = params.state.getChildWithName ("EMBEDDED");
    for (int t = 0; t < numModules(); ++t)
        if (embedded[(size_t) t] != nullptr && plugins.hasProperty (modules()[(size_t) t].id))
        {
            MemoryBlock block;
            if (block.fromBase64Encoding (plugins.getProperty (modules()[(size_t) t].id).toString()))
                embedded[(size_t) t]->processor().setStateInformation (block.getData(), (int) block.getSize());
        }
    assistant.readState (params.state);
    references.readState (params.state);
    if (params.state.hasProperty ("uiScale"))
    {
        uiScale = jlimit (0.75f, 1.5f, (float) params.state.getProperty ("uiScale"));
        if (onUiScaleChanged)
            onUiScaleChanged();
    }
    history.clear();
}

//==============================================================================
std::vector<int> MasterProcessor::getChainOrder() const
{
    std::vector<std::pair<int, int>> e;
    for (int t = 0; t < numModules(); ++t)
    {
        const int p = roundToInt (live.pos[(size_t) t]->load());
        if (p > 0)
            e.push_back ({ p, t });
    }
    std::sort (e.begin(), e.end());
    std::vector<int> order;
    for (auto& x : e)
        order.push_back (x.second);
    return order;
}

void MasterProcessor::setParam (const String& id, float rawValue)
{
    if (auto* p = params.getParameter (id))
    {
        const float norm = p->convertTo0to1 (rawValue);
        if (std::abs (p->getValue() - norm) < 1.0e-7f)
            return;
        p->beginChangeGesture();
        p->setValueNotifyingHost (norm);
        p->endChangeGesture();
    }
}

void MasterProcessor::setChainOrder (const std::vector<int>& types)
{
    std::array<int, maxModules> pos {};
    for (size_t i = 0; i < types.size(); ++i)
        if (isPositiveAndBelow (types[i], numModules()))
            pos[(size_t) types[i]] = (int) i + 1;
    for (int t = 0; t < numModules(); ++t)
    {
        if (pos[(size_t) t] > 0)
            dsp.chain.ensure (t);
        setParam (posId (modules()[(size_t) t]), (float) pos[(size_t) t]);
    }
}

void MasterProcessor::addModule (int type, int atIndex)
{
    auto order = getChainOrder();
    if (std::find (order.begin(), order.end(), type) != order.end())
        return;
    if (atIndex < 0 || atIndex > (int) order.size())
        atIndex = (int) order.size();
    order.insert (order.begin() + atIndex, type);
    setChainOrder (order);
}

void MasterProcessor::removeModule (int type)
{
    auto order = getChainOrder();
    order.erase (std::remove (order.begin(), order.end(), type), order.end());
    setChainOrder (order);
}

bool MasterProcessor::isInChain (int type) const  { return live.pos[(size_t) type]->load() > 0.5f; }
bool MasterProcessor::isModuleOn (int type) const { return live.on[(size_t) type]->load() > 0.5f; }
bool MasterProcessor::isModuleSolo (int type) const { return live.solo[(size_t) type]->load() > 0.5f; }
void MasterProcessor::setModuleOn (int type, bool b)   { setParam (onId (modules()[(size_t) type]), b ? 1.0f : 0.0f); }
void MasterProcessor::setModuleSolo (int type, bool b) { setParam (soloId (modules()[(size_t) type]), b ? 1.0f : 0.0f); }

float MasterProcessor::moduleValue (int type, int paramIndex) const
{
    return live.raw[(size_t) type][(size_t) paramIndex]->load();
}

void MasterProcessor::setModuleValue (int type, int paramIndex, float rawValue)
{
    const auto& m = modules()[(size_t) type];
    setParam (paramId (m, m.params[(size_t) paramIndex]), rawValue);
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MasterProcessor(); }
