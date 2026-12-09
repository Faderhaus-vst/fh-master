#include "Chain.h"

using namespace juce;

namespace pbm
{
    Chain::Chain() = default;
    Chain::~Chain() = default;

    void Chain::prepareSlot (Slot& s)
    {
        s.dsp->prepare (sampleRate, blockSize, channels);
        s.dry.setSize (channels, blockSize, false, true, true);
        s.ring.setSize (channels, ringSize, false, true, true);
        s.ring.clear();
        s.ringWrite = 0;
        s.wet.reset (sampleRate, 0.02);
        s.fresh = true;
    }

    void Chain::prepare (double sr, int maxBlock, int numChannels)
    {
        const ScopedLock sl (createLock);
        sampleRate = sr;
        blockSize = jmax (1, maxBlock);
        channels = jlimit (1, 2, numChannels);
        for (auto& s : slots)
            if (s.dsp != nullptr)
                prepareSlot (s);
    }

    void Chain::reset()
    {
        for (auto& s : slots)
            if (s.dsp != nullptr)
            {
                s.dsp->reset();
                s.ring.clear();
                s.fresh = true;
            }
    }

    ModuleDsp* Chain::ensure (int type)
    {
        if (! isPositiveAndBelow (type, numModules()))
            return nullptr;
        const ScopedLock sl (createLock);
        auto& s = slots[(size_t) type];
        if (s.dsp == nullptr)
        {
            s.owned = modules()[(size_t) type].create();
            s.dsp = s.owned.get();
            s.dsp->setOffline (offline);
            if (sampleRate > 0.0)
                prepareSlot (s);
            s.live.store (s.dsp, std::memory_order_release);
        }
        return s.dsp;
    }

    void Chain::install (int type, ModuleDsp* external)
    {
        if (! isPositiveAndBelow (type, numModules()) || external == nullptr)
            return;
        const ScopedLock sl (createLock);
        auto& s = slots[(size_t) type];
        s.live.store (nullptr, std::memory_order_release);
        s.owned.reset();
        s.dsp = external;
        if (sampleRate > 0.0)
            prepareSlot (s);
        s.live.store (s.dsp, std::memory_order_release);
    }

    void Chain::process (AudioBuffer<float>& buffer, const ChainState& state)
    {
        const int total = buffer.getNumSamples();
        int sum = 0;
        for (int start = 0; start < total; start += blockSize)
        {
            const int n = jmin (blockSize, total - start);
            AudioBuffer<float> part (buffer.getArrayOfWritePointers(), jmin (buffer.getNumChannels(), channels), start, n);
            sum = 0;
            for (int i = 0; i < state.count; ++i)
            {
                const int type = state.order[(size_t) i];
                auto& s = slots[(size_t) type];
                if (s.live.load (std::memory_order_acquire) == nullptr || state.values[(size_t) type] == nullptr)
                    continue;
                processSlot (s, part, n, state.values[(size_t) type], state.active[(size_t) type]);
                sum += s.dsp->latency();
            }
        }
        latency.store (sum, std::memory_order_relaxed);
    }

    void Chain::processSlot (Slot& s, AudioBuffer<float>& buffer, int n, const float* values, bool active)
    {
        const int numCh = buffer.getNumChannels();
        for (int ch = 0; ch < numCh; ++ch)
            s.dry.copyFrom (ch, 0, buffer, ch, 0, n);

        double inEnergy = 0.0, outEnergy = 0.0;
        for (int ch = 0; ch < numCh; ++ch)
            for (int i = 0; i < n; ++i)
                inEnergy += (double) s.dry.getSample (ch, i) * s.dry.getSample (ch, i);

        if (s.fresh)
        {
            s.wet.setCurrentAndTargetValue (active ? 1.0f : 0.0f);
            s.fresh = false;
        }
        s.wet.setTargetValue (active ? 1.0f : 0.0f);

        s.dsp->process (buffer, values);

        // trockenes Signal um die Latenz des Moduls verzögern (Ring läuft immer mit)
        const int lat = jlimit (0, ringSize - 1, s.dsp->latency());
        const bool fading = s.wet.isSmoothing();
        const float wetNow = s.wet.getCurrentValue();
        for (int i = 0; i < n; ++i)
        {
            const float w = fading ? s.wet.getNextValue() : wetNow;
            const int readPos = (s.ringWrite - lat + ringSize) & (ringSize - 1);
            for (int ch = 0; ch < numCh; ++ch)
            {
                s.ring.setSample (ch, s.ringWrite, s.dry.getSample (ch, i));
                if (w < 1.0f)
                {
                    const float d = s.ring.getSample (ch, readPos);
                    buffer.setSample (ch, i, w * buffer.getSample (ch, i) + (1.0f - w) * d);
                }
            }
            s.ringWrite = (s.ringWrite + 1) & (ringSize - 1);
        }

        for (int ch = 0; ch < numCh; ++ch)
            for (int i = 0; i < n; ++i)
                outEnergy += (double) buffer.getSample (ch, i) * buffer.getSample (ch, i);

        // Pegeländerung für die Kachel (nur bei hörbarem Signal, sonst langsam gegen 0)
        float diff = 0.0f;
        if (inEnergy > 1.0e-7 * n && outEnergy > 1.0e-12)
            diff = (float) (10.0 * std::log10 (outEnergy / inEnergy));
        s.activitySmoothed += 0.15f * (diff - s.activitySmoothed);
        s.activity.store (s.activitySmoothed, std::memory_order_relaxed);
    }
}
