#include "Services.h"
#include "MasterProcessor.h"

using namespace juce;

namespace pbm
{
    //==============================================================================
    // Assistent

    AssistantService::AssistantService (MasterProcessor& p) : Thread ("PB Master Assistant"), processor (p)
    {
        reloadCustomTargets();
    }

    AssistantService::~AssistantService()
    {
        stopThread (10000);
        if (learner != nullptr)
            learner->stopThread (10000);
    }

    void AssistantService::reloadCustomTargets() { customTargets = loadCustomTargets(); }

    AssistantOptions AssistantService::options() const
    {
        AssistantOptions o;
        o.genre = genre;
        o.customTarget = nullptr;
        for (auto& t : customTargets)
            if (customTarget.isNotEmpty() && t.nameKey == customTarget)
                o.customTarget = &t;
        o.intensity = jlimit (0, 4, intensity);
        o.loudness = (Loudness) jlimit (0, 4, loudness);
        o.customLufs = customLufs;
        o.useEq = allowed[0]; o.useDynamics = allowed[1]; o.useSaturation = allowed[2]; o.useImager = allowed[3];
        o.useLowEnd = allowed[4]; o.useStabilizer = allowed[5]; o.useClarity = allowed[6]; o.useRebalance = allowed[7];
        return o;
    }

    void AssistantService::startListening()
    {
        if (isThreadRunning())
            return;
        processor.dsp.startCapture (jlimit (8.0, MasterDsp::maxCaptureSeconds, (double) listenSeconds));
        status = Status::listening;
        applyWhenDone = oneClick;
        if (onChange) onChange();
    }

    void AssistantService::cancel()
    {
        processor.dsp.cancelCapture();
        signalThreadShouldExit();
        status = proposal != nullptr ? Status::done : Status::idle;
        if (onChange) onChange();
    }

    void AssistantService::recompute()
    {
        if (! hasCapture() || isThreadRunning())
            return;
        status = Status::thinking;
        applyWhenDone = oneClick;
        startThread();
        if (onChange) onChange();
    }

    float AssistantService::getProgress() const noexcept
    {
        return status == Status::listening ? processor.dsp.captureProgress() : status == Status::thinking ? 1.0f : 0.0f;
    }

    std::shared_ptr<const Proposal> AssistantService::getProposal() const
    {
        const ScopedLock sl (lock);
        return proposal;
    }

    bool AssistantService::getTarget (Target& t) const
    {
        if (auto p = getProposal(); p != nullptr && p->valid)
        {
            t = p->target;
            return true;
        }
        for (auto& c : customTargets)
            if (customTarget.isNotEmpty() && c.nameKey == customTarget)
            {
                t = c;
                return true;
            }
        if (isPositiveAndBelow (genre, numGenres))
        {
            t = genreTargets()[(size_t) genre];
            return true;
        }
        return false;
    }

    void AssistantService::run()
    {
        AudioBuffer<float> capture;
        AssistantOptions o;
        {
            const ScopedLock sl (lock);
            capture.makeCopyOf (lastCapture);
            o = options();
        }
        auto result = std::make_shared<Proposal> (propose (capture, captureRate, o, [this] { return threadShouldExit(); }));
        const ScopedLock sl (lock);
        pending = result;
    }

    void AssistantService::tick()
    {
        if (status == Status::listening && ! processor.dsp.isCapturing())
        {
            auto c = processor.dsp.takeCapture();
            if (c.getNumSamples() > 0)
            {
                {
                    const ScopedLock sl (lock);
                    lastCapture = std::move (c);
                    captureRate = processor.dsp.getSampleRate();
                }
                status = Status::thinking;
                startThread();
            }
            else
                status = Status::idle;
            if (onChange) onChange();
        }

        std::shared_ptr<const Proposal> done;
        {
            const ScopedLock sl (lock);
            if (pending != nullptr && ! isThreadRunning())
                done = std::exchange (pending, nullptr);
        }
        if (done != nullptr)
        {
            if (done->valid)
            {
                {
                    const ScopedLock sl (lock);
                    proposal = done;
                }
                status = Status::done;
                if (applyWhenDone)
                    apply();
            }
            else
                status = Status::failed;
            if (onChange) onChange();
        }
    }

    void AssistantService::apply()
    {
        auto p = getProposal();
        if (p == nullptr || ! p->valid)
            return;
        processor.history.setNextLabel ("hist.assistant");
        // Module der Kette: alle Werte setzen (auch Standardwerte), dann die Reihenfolge
        for (auto t : p->order)
        {
            const auto& m = modules()[(size_t) t];
            for (size_t i = 0; i < m.params.size(); ++i)
                processor.setModuleValue (t, (int) i, p->values[(size_t) t][i]);
            processor.setModuleOn (t, true);
            processor.setModuleSolo (t, false);
        }
        processor.setChainOrder (p->order);
        applyWhenDone = false;
        if (onChange) onChange();
    }

    void AssistantService::runNow (const AudioBuffer<float>& capture, double sampleRate)
    {
        {
            const ScopedLock sl (lock);
            lastCapture.makeCopyOf (capture);
            captureRate = sampleRate;
        }
        auto p = std::make_shared<Proposal> (propose (capture, sampleRate, options()));
        {
            const ScopedLock sl (lock);
            proposal = p;
        }
        status = p->valid ? Status::done : Status::failed;
        apply();
    }

    void AssistantService::learnTarget (const Array<File>& files, const String& name)
    {
        if (learning.load() || files.isEmpty())
            return;
        struct Learner : Thread
        {
            Learner (AssistantService& s, Array<File> f, String n) : Thread ("PB Master Target"), owner (s), files (std::move (f)), name (std::move (n)) {}
            void run() override
            {
                AudioFormatManager fm;
                fm.registerBasicFormats();
                std::vector<Features> feats;
                for (auto& file : files)
                {
                    if (threadShouldExit()) break;
                    std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (file));
                    if (r == nullptr) continue;
                    // lautester Teil: ganze Datei (bis 10 min), die Analyse gewichtet laute Stellen über das Gating
                    const int n = (int) std::min<int64> (r->lengthInSamples, (int64) (r->sampleRate * 600.0));
                    AudioBuffer<float> b (2, jmax (1, n));
                    r->read (&b, 0, n, 0, true, true);
                    auto f = analyse (b, r->sampleRate);
                    if (f.valid) feats.push_back (f);
                }
                if (! feats.empty())
                {
                    auto t = targetFromReferences (feats, name);
                    saveCustomTarget (t);
                }
                MessageManager::callAsync ([ok = ! feats.empty(), n = name, weak = WeakReference<AssistantService> (&owner)]
                {
                    auto* s = weak.get();
                    if (s == nullptr)
                        return;
                    s->reloadCustomTargets();
                    if (ok) { s->customTarget = n; s->genre = -1; }
                    s->learning.store (false);
                    if (s->onChange) s->onChange();
                });
            }
            AssistantService& owner;
            Array<File> files;
            String name;
        };
        if (learner != nullptr)
            learner->stopThread (5000);
        learning.store (true);
        learner = std::make_unique<Learner> (*this, files, name);
        learner->startThread();
        if (onChange) onChange();
    }

    void AssistantService::writeState (ValueTree& root) const
    {
        auto v = root.getOrCreateChildWithName ("ASSISTANT", nullptr);
        v.setProperty ("genre", genre, nullptr);
        v.setProperty ("custom", customTarget, nullptr);
        v.setProperty ("intensity", intensity, nullptr);
        v.setProperty ("loudness", loudness, nullptr);
        v.setProperty ("customLufs", customLufs, nullptr);
        v.setProperty ("seconds", listenSeconds, nullptr);
        v.setProperty ("oneClick", oneClick, nullptr);
        String a;
        for (auto b : allowed) a << (b ? "1" : "0");
        v.setProperty ("allowed", a, nullptr);
        // letzte Zusammenfassung und Ziel (zur Anzeige nach dem Neuladen)
        v.removeAllChildren (nullptr);
        if (auto p = getProposal(); p != nullptr && p->valid)
        {
            ValueTree s ("SUMMARY");
            for (auto& item : p->summary)
            {
                ValueTree i ("ITEM");
                i.setProperty ("key", item.key, nullptr);
                i.setProperty ("args", item.args.joinIntoString ("\t"), nullptr);
                s.appendChild (i, nullptr);
            }
            StringArray tonal;
            for (auto x : p->target.tonal) tonal.add (String (x, 2));
            s.setProperty ("target", p->target.nameKey, nullptr);
            s.setProperty ("custom", p->target.custom, nullptr);
            s.setProperty ("tolerance", p->target.toleranceDb, nullptr);
            s.setProperty ("tonal", tonal.joinIntoString (" "), nullptr);
            s.setProperty ("genreIndex", p->genre, nullptr);
            s.setProperty ("lufs", p->targetLufs, nullptr);
            v.appendChild (s, nullptr);
        }
    }

    void AssistantService::readState (const ValueTree& root)
    {
        auto v = root.getChildWithName ("ASSISTANT");
        if (! v.isValid())
            return;
        genre = v.getProperty ("genre", -1);
        customTarget = v.getProperty ("custom", "").toString();
        intensity = v.getProperty ("intensity", 2);
        loudness = v.getProperty ("loudness", 0);
        customLufs = v.getProperty ("customLufs", -12.0f);
        listenSeconds = v.getProperty ("seconds", 12.0f);
        oneClick = v.getProperty ("oneClick", true);
        const auto a = v.getProperty ("allowed", "11111111").toString();
        for (int i = 0; i < (int) allowed.size(); ++i)
            allowed[(size_t) i] = a[i] != '0';
        auto s = v.getChildWithName ("SUMMARY");
        if (s.isValid())
        {
            auto p = std::make_shared<Proposal>();
            p->valid = true;
            for (const auto& item : s)
                p->summary.push_back ({ item.getProperty ("key").toString(), StringArray::fromTokens (item.getProperty ("args").toString(), "\t", {}) });
            p->target.nameKey = s.getProperty ("target").toString();
            p->target.custom = s.getProperty ("custom", false);
            p->target.toleranceDb = s.getProperty ("tolerance", 2.5f);
            p->genre = s.getProperty ("genreIndex", -1);
            p->targetLufs = s.getProperty ("lufs", -14.0f);
            auto tonal = StringArray::fromTokens (s.getProperty ("tonal").toString(), " ", {});
            for (int i = 0; i < jmin (numPoints, tonal.size()); ++i)
                p->target.tonal[(size_t) i] = tonal[i].getFloatValue();
            const ScopedLock sl (lock);
            proposal = p;
            status = Status::done;
        }
        if (onChange) onChange();
    }

    //==============================================================================
    // Referenzen

    ReferenceService::ReferenceService (MasterProcessor& p) : processor (p) {}

    ReferenceService::~ReferenceService()
    {
        pool.removeAllJobs (true, 10000);
    }

    bool ReferenceService::canRead (const File& f)
    {
        static const StringArray ext { ".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3", ".m4a", ".aac", ".wma" };
        return ext.contains (f.getFileExtension().toLowerCase());
    }

    void ReferenceService::add (const File& f)
    {
        if ((int) tracks.size() >= maxTracks || ! f.existsAsFile())
            return;
        for (auto& t : tracks)
            if (t->file == f)
                return;
        auto t = std::make_shared<Track>();
        t->file = f;
        t->name = f.getFileNameWithoutExtension();
        tracks.push_back (t);
        if (selected < 0)
            selected = (int) tracks.size() - 1;
        load (t);
        if (onChange) onChange();
    }

    void ReferenceService::addBuffer (const String& name, const AudioBuffer<float>& b, double sr)
    {
        auto t = std::make_shared<Track>();
        t->name = name;
        t->features = analyse (b, sr);
        t->audio = std::make_shared<AudioBuffer<float>> (b);
        t->audioRate = sr;
        t->loaded = true;
        tracks.push_back (t);
        selected = (int) tracks.size() - 1;
        pushToDsp();
        if (onChange) onChange();
    }

    void ReferenceService::remove (int index)
    {
        if (! isPositiveAndBelow (index, (int) tracks.size()))
            return;
        tracks.erase (tracks.begin() + index);
        if (selected >= (int) tracks.size())
            selected = (int) tracks.size() - 1;
        pushToDsp();
        if (onChange) onChange();
    }

    void ReferenceService::select (int index)
    {
        if (! isPositiveAndBelow (index, (int) tracks.size()))
            return;
        selected = index;
        pushToDsp();
        if (onChange) onChange();
    }

    void ReferenceService::sampleRateChanged (double sr)
    {
        if (sr == hostRate)
            return;
        hostRate = sr;
        for (auto& t : tracks)
            if (t->file != File() && t->audioRate != sr)
                load (t);   // neu einlesen in der neuen Rate
    }

    void ReferenceService::load (std::shared_ptr<Track> t)
    {
        const double target = hostRate > 0.0 ? hostRate : 48000.0;
        pool.addJob ([this, t, target]
        {
            AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r (fm.createReaderFor (t->file));
            if (r == nullptr || r->lengthInSamples <= 0)
            {
                t->failed = true;
                finished.fetch_add (1);
                return;
            }
            const int n = (int) std::min<int64> (r->lengthInSamples, (int64) (r->sampleRate * 600.0));
            AudioBuffer<float> b (2, n);
            r->read (&b, 0, n, 0, true, true);
            auto features = analyse (b, r->sampleRate);

            // lautester Ausschnitt (Kurzzeit-RMS über loopSeconds, Schritt 1 s)
            const int loopLen = jmin (n, (int) (loopSeconds * r->sampleRate));
            int bestStart = 0;
            double best = -1.0;
            const int step = (int) r->sampleRate;
            for (int s = 0; s + loopLen <= n; s += step)
            {
                double e = 0.0;
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float* d = b.getReadPointer (ch) + s;
                    for (int i = 0; i < loopLen; i += 16)
                        e += (double) d[i] * d[i];
                }
                if (e > best) { best = e; bestStart = s; }
            }

            // auf die Host-Rate bringen
            const double ratio = r->sampleRate / target;
            const int outLen = (int) (loopLen / ratio);
            auto audio = std::make_shared<AudioBuffer<float>> (2, jmax (1, outLen));
            for (int ch = 0; ch < 2; ++ch)
            {
                if (std::abs (ratio - 1.0) < 1.0e-9)
                    audio->copyFrom (ch, 0, b, ch, bestStart, jmin (loopLen, outLen));
                else
                {
                    LagrangeInterpolator interp;
                    interp.process (ratio, b.getReadPointer (ch) + bestStart, audio->getWritePointer (ch), outLen);
                }
            }
            t->features = features;
            t->audio = audio;
            t->audioRate = target;
            t->loaded = true;
            finished.fetch_add (1);
        });
    }

    void ReferenceService::tick()
    {
        if (finished.exchange (0) > 0)
        {
            pushToDsp();
            if (onChange) onChange();
        }
    }

    void ReferenceService::pushToDsp()
    {
        if (isPositiveAndBelow (selected, (int) tracks.size()) && tracks[(size_t) selected]->loaded)
            processor.dsp.setReference (tracks[(size_t) selected]->audio, tracks[(size_t) selected]->features.integratedLufs);
        else
            processor.dsp.setReference (nullptr, -100.0f);
    }

    void ReferenceService::writeState (ValueTree& root) const
    {
        auto v = root.getOrCreateChildWithName ("REFERENCES", nullptr);
        v.removeAllChildren (nullptr);
        v.setProperty ("selected", selected, nullptr);
        for (auto& t : tracks)
        {
            if (t->file == File())
                continue;
            ValueTree x ("TRACK");
            x.setProperty ("file", t->file.getFullPathName(), nullptr);
            v.appendChild (x, nullptr);
        }
    }

    void ReferenceService::readState (const ValueTree& root)
    {
        auto v = root.getChildWithName ("REFERENCES");
        if (! v.isValid())
            return;
        tracks.clear();
        selected = -1;
        for (const auto& x : v)
            add (File (x.getProperty ("file").toString()));
        const int s = v.getProperty ("selected", -1);
        if (isPositiveAndBelow (s, (int) tracks.size()))
            selected = s;
        pushToDsp();
        if (onChange) onChange();
    }

    //==============================================================================
    // Verlauf

    History::History (AudioProcessor& p) : processor (p)
    {
        for (auto* x : p.getParameters())
            if (x != p.getBypassParameter())
                params.add (x);
        entries.push_back ({ "hist.start", snapshot() });
        position = 0;
    }

    std::vector<float> History::snapshot() const
    {
        std::vector<float> v ((size_t) params.size());
        for (int i = 0; i < params.size(); ++i)
            v[(size_t) i] = params[i]->getValue();
        return v;
    }

    void History::clear()
    {
        entries.clear();
        entries.push_back ({ "hist.start", snapshot() });
        position = 0;
        pendingChange = false;
        if (onChange) onChange();
    }

    void History::tick()
    {
        const auto now = snapshot();
        const auto& current = entries[(size_t) position].values;
        if (now == current)
        {
            pendingChange = false;
            return;
        }
        if (! pendingChange || now != pendingValues)
        {
            pendingValues = now;
            pendingChange = true;
            stableTicks = 0;
            return;
        }
        if (++stableTicks < 3)
            return;

        // Eintrag: benannt nach dem Auslöser oder dem ersten geänderten Parameter
        String label = nextLabel;
        int changed = 0;
        for (size_t i = 0; i < now.size(); ++i)
            if (std::abs (now[i] - current[i]) > 1.0e-6f)
            {
                if (label.isEmpty())
                    label = params[(int) i]->getName (40);
                ++changed;
            }
        nextLabel = {};
        entries.resize ((size_t) position + 1);
        entries.push_back ({ label, now });
        if ((int) entries.size() > maxEntries)
            entries.erase (entries.begin() + 1);
        position = (int) entries.size() - 1;
        pendingChange = false;
        if (onChange) onChange();
    }

    void History::restore (const std::vector<float>& v)
    {
        for (int i = 0; i < params.size() && i < (int) v.size(); ++i)
            if (std::abs (params[i]->getValue() - v[(size_t) i]) > 1.0e-7f)
            {
                params[i]->beginChangeGesture();
                params[i]->setValueNotifyingHost (v[(size_t) i]);
                params[i]->endChangeGesture();
            }
        pendingChange = false;
    }

    void History::undo()   { jumpTo (position - 1); }
    void History::redo()   { jumpTo (position + 1); }

    void History::jumpTo (int index)
    {
        if (! isPositiveAndBelow (index, (int) entries.size()) || index == position)
            return;
        position = index;
        restore (entries[(size_t) index].values);
        if (onChange) onChange();
    }
}
