#include "Embedded.h"
#include "Modules/Embedded.h"

using namespace juce;

namespace pbm
{
    namespace
    {
        /** Plugins anlegen und abbauen nur mit gesperrtem Message-Thread: Parameterbaum und Wörterbuch melden sich
            dort an (Timer, Listener). Auf dem Message-Thread selbst (oder ohne MessageManager) gibt es nichts zu sperren. */
        template <typename Fn>
        void onMessageThreadLock (Fn&& fn)
        {
            auto* mm = MessageManager::getInstanceWithoutCreating();
            if (mm == nullptr || mm->isThisTheMessageThread())
            {
                fn();
                return;
            }
            const MessageManagerLock lock (Thread::getCurrentThread());
            fn();   // auch ohne Sperre (Thread soll enden): lieber rechnen als hängen
        }
    }

    std::vector<RangedAudioParameter*> pluginParameters (AudioProcessor& p)
    {
        std::vector<RangedAudioParameter*> out;
        for (auto* x : p.getParameters())
            if (auto* r = dynamic_cast<RangedAudioParameter*> (x))
                if (x != p.getBypassParameter() && r->getParameterID() != "bypass")
                    out.push_back (r);
        return out;
    }

    std::vector<ParamSpec> specsOf (const std::vector<RangedAudioParameter*>& params)
    {
        std::vector<ParamSpec> specs;
        for (auto* r : params)
        {
            ParamSpec s;
            s.id = r->getParameterID();
            s.key = r->getName (128);
            const auto& range = r->getNormalisableRange();
            s.min = range.start;
            s.max = range.end;
            s.def = r->convertFrom0to1 (r->getDefaultValue());
            if (auto* c = dynamic_cast<AudioParameterChoice*> (r))
            {
                s.kind = Kind::choice;
                s.choices = c->choices;
            }
            else if (dynamic_cast<AudioParameterBool*> (r) != nullptr)
                s.kind = Kind::toggle;
            else
                s.kind = Kind::real;
            s.unit = r->getLabel();
            specs.push_back (std::move (s));
        }
        return specs;
    }

    EmbeddedModule::EmbeddedModule (const String& moduleId) : id (moduleId)
    {
        onMessageThreadLock ([&] { proc = createEmbedded (moduleId); });
        jassert (proc != nullptr);
        params = pluginParameters (*proc);
        lastValues.assign (params.size(), std::numeric_limits<float>::quiet_NaN());
    }

    EmbeddedModule::~EmbeddedModule()
    {
        onMessageThreadLock ([&] { proc.reset(); });
    }

    void EmbeddedModule::prepare (double sampleRate, int maxBlockSize, int numChannels)
    {
        channels = jlimit (1, 2, numChannels);
        proc->setPlayConfigDetails (channels, channels, sampleRate, maxBlockSize);
        proc->prepareToPlay (sampleRate, maxBlockSize);
    }

    void EmbeddedModule::reset() { proc->reset(); }

    void EmbeddedModule::process (AudioBuffer<float>& buffer, const float* values)
    {
        if (! linked && values != nullptr)
        {
            // Probelauf: Werte übernehmen, die sich geändert haben (setValueNotifyingHost: der Parameterbaum des
            // Plugins liest seine Rohwerte über die Listener)
            for (size_t i = 0; i < params.size(); ++i)
                if (values[i] != lastValues[i])
                {
                    lastValues[i] = values[i];
                    auto* p = params[i];
                    const auto& r = p->getNormalisableRange();
                    p->setValueNotifyingHost (p->convertTo0to1 (jlimit (r.start, r.end, values[i])));
                }
        }
        proc->processDsp (buffer);
    }

    int EmbeddedModule::latency() const { return proc->getLatencySamples(); }
}
