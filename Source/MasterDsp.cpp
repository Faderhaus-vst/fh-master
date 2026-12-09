#include "MasterDsp.h"

using namespace juce;

MasterDsp::MasterDsp() = default;

void MasterDsp::prepare (double sr, int maxBlock, int numChannels)
{
    sampleRate = sr;
    channels = jlimit (1, 2, numChannels);
    chain.prepare (sr, maxBlock, channels);
    inMeter.prepare (sr);
    outMeter.prepare (sr);
    preMatchMeter.prepare (sr);
    dither.prepare (sr);
    for (auto& t : truePeak)
        t.prepare (4, 8, false);
    for (auto* g : { &inGain, &outGain, &matchGain, &refGain })
        g->reset (sr, 0.05);
    captureBuffer.setSize (2, (int) (maxCaptureSeconds * sr) + 1);
    reset();
}

void MasterDsp::reset()
{
    chain.reset();
    inMeter.reset();
    outMeter.reset();
    preMatchMeter.reset();
    dither.reset();
    for (auto& t : truePeak)
        t.reset();
}

//==============================================================================
void MasterDsp::Scope::push (const AudioBuffer<float>& b, int n) noexcept
{
    int w = write.load (std::memory_order_relaxed);
    const int numCh = b.getNumChannels();
    for (int i = 0; i < n; ++i)
    {
        float s = b.getSample (0, i);
        if (numCh > 1)
            s = 0.5f * (s + b.getSample (1, i));
        ring[(size_t) w] = s;
        w = (w + 1) & (scopeSize - 1);
    }
    write.store (w, std::memory_order_release);
}

void MasterDsp::Scope::read (float* dest, int count) const noexcept
{
    count = jmin (count, scopeSize);
    const int w = write.load (std::memory_order_acquire);
    for (int i = 0; i < count; ++i)
        dest[i] = ring[(size_t) ((w - count + i + scopeSize) & (scopeSize - 1))];
}

//==============================================================================
void MasterDsp::startCapture (double seconds)
{
    capturing.store (false);
    captured.store (0);
    captureTarget.store (jlimit (1, captureBuffer.getNumSamples() - 1, (int) (jlimit (1.0, maxCaptureSeconds, seconds) * sampleRate)));
    capturing.store (true);
}

float MasterDsp::captureProgress() const noexcept
{
    const int t = captureTarget.load();
    return t > 0 ? jlimit (0.0f, 1.0f, (float) captured.load() / (float) t) : 0.0f;
}

AudioBuffer<float> MasterDsp::takeCapture()
{
    if (capturing.load() || captured.load() <= 0)
        return {};
    const int n = captured.load();
    AudioBuffer<float> out (2, n);
    for (int ch = 0; ch < 2; ++ch)
        out.copyFrom (ch, 0, captureBuffer, ch, 0, n);
    captured.store (0);
    return out;
}

//==============================================================================
void MasterDsp::setReference (std::shared_ptr<AudioBuffer<float>> audio, float lufs)
{
    std::shared_ptr<AudioBuffer<float>> old;
    {
        const SpinLock::ScopedLockType sl (refLock);
        old = std::move (refAudio);
        refAudio = std::move (audio);
        refLufs = lufs;
        refLoopStart = 0;
        refLoopEnd = refAudio != nullptr ? refAudio->getNumSamples() : 0;
        refPosition.store (0.0);
    }
    // old wird hier (Message-Thread) freigegeben, nicht im Audio-Thread
}

void MasterDsp::setReferenceLoop (double startSeconds, double endSeconds)
{
    const SpinLock::ScopedLockType sl (refLock);
    if (refAudio == nullptr)
        return;
    const int n = refAudio->getNumSamples();
    refLoopStart = jlimit (0, n - 1, (int) (startSeconds * sampleRate));
    refLoopEnd = jlimit (refLoopStart + 1, n, (int) (endSeconds * sampleRate));
    if (refLoopEnd - refLoopStart < (int) (0.5 * sampleRate))
    {
        refLoopStart = 0;
        refLoopEnd = n;
    }
}

//==============================================================================
void MasterDsp::process (AudioBuffer<float>& buffer, const Settings& s, const pbm::ChainState& state)
{
    const int n = buffer.getNumSamples();
    const int numCh = jmin (buffer.getNumChannels(), channels);
    if (n == 0)
        return;

    // Eingang
    inGain.setTargetValue (Decibels::decibelsToGain (s.inputDb));
    inGain.applyGain (buffer, n);
    inPeakDb.store (Decibels::gainToDecibels (buffer.getMagnitude (0, n), -100.0f));
    inMeter.process (buffer.getArrayOfReadPointers(), numCh, n);
    inScope.push (buffer, n);

    // Mitschnitt (nur Blöcke mit Signal: der Assistent soll den laufenden Track hören, nicht die Pausen)
    if (capturing.load (std::memory_order_acquire) && buffer.getMagnitude (0, n) > 3.0e-4f)
    {
        const int start = captured.load (std::memory_order_relaxed);
        const int count = jmax (0, jmin (n, captureTarget.load() - start));
        for (int ch = 0; ch < 2 && count > 0; ++ch)
            captureBuffer.copyFrom (ch, start, buffer, jmin (ch, numCh - 1), 0, count);
        captured.store (start + count, std::memory_order_release);
        if (start + count >= captureTarget.load())
            capturing.store (false, std::memory_order_release);
    }

    chain.process (buffer, state);

    // Gain Match: Ausgang der Kette auf die Kurzzeit-Lautheit des Eingangs
    preMatchMeter.process (buffer.getArrayOfReadPointers(), numCh, n);
    float match = 0.0f;
    if (s.gainMatch)
    {
        const float a = inMeter.shortTerm.load(), b = preMatchMeter.shortTerm.load();
        match = (a > -70.0f && b > -70.0f) ? jlimit (-24.0f, 12.0f, a - b) : gainMatchDb.load();
    }
    gainMatchDb.store (match);
    matchGain.setTargetValue (Decibels::decibelsToGain (match));
    matchGain.applyGain (buffer, n);

    outGain.setTargetValue (Decibels::decibelsToGain (s.outputDb));
    outGain.applyGain (buffer, n);

    dither.process (buffer, n, s.ditherBits, s.shaping, s.autoBlank);

    // Messung des eigenen Ausgangs (vor Referenz und Mono-Abhören)
    outPeakDb.store (Decibels::gainToDecibels (buffer.getMagnitude (0, n), -100.0f));
    outMeter.process (buffer.getArrayOfReadPointers(), numCh, n);
    outScope.push (buffer, n);

    // Korrelation und Breite des Ausgangs (exponentiell geglättet, Zeitkonstante ~300 ms)
    if (buffer.getNumChannels() >= 2 && n > 0)
    {
        double lr = 0.0, ll = 0.0, rr = 0.0;
        const float* l = buffer.getReadPointer (0);
        const float* r = buffer.getReadPointer (1);
        for (int i = 0; i < n; ++i)
        {
            lr += (double) l[i] * r[i];
            ll += (double) l[i] * l[i];
            rr += (double) r[i] * r[i];
        }
        const double a = std::exp (-(double) n / (0.3 * sampleRate));
        corrLR = a * corrLR + (1.0 - a) * lr / n;
        corrLL = a * corrLL + (1.0 - a) * ll / n;
        corrRR = a * corrRR + (1.0 - a) * rr / n;
        energyM = 0.25 * (corrLL + corrRR + 2.0 * corrLR);
        energyS = 0.25 * (corrLL + corrRR - 2.0 * corrLR);
        const double norm = std::sqrt (corrLL * corrRR);
        outCorrelation.store (norm > 1.0e-10 ? (float) jlimit (-1.0, 1.0, corrLR / norm) : 1.0f);
        outWidthDb.store (energyM > 1.0e-12 ? (float) (10.0 * std::log10 (jmax (1.0e-12, energyS) / energyM)) : -100.0f);
    }
    {
        float tp = 0.0f;
        for (int ch = 0; ch < numCh; ++ch)
        {
            const float* d = buffer.getReadPointer (ch);
            for (int i = 0; i < n; ++i)
                tp = jmax (tp, std::abs (truePeak[ch].push (d[i])));
        }
        tpHold = jmax (tp, tpHold * 0.995f);
        outTruePeakDb.store (Decibels::gainToDecibels (tpHold, -100.0f));
    }

    // Referenz statt Ausgang
    {
        const SpinLock::ScopedTryLockType sl (refLock);
        if (sl.isLocked() && refAudio != nullptr && refAudio->getNumSamples() > 0)
        {
            float g = 0.0f;
            if (s.refMatch && refLufs > -70.0f)
            {
                const float own = outMeter.integrated.load() > -70.0f ? outMeter.integrated.load() : outMeter.shortTerm.load();
                g = own > -70.0f ? jlimit (-24.0f, 24.0f, own - refLufs) : 0.0f;
            }
            refGainDb.store (g);
            refGain.setTargetValue (Decibels::decibelsToGain (g));

            auto& ref = *refAudio;
            int pos = (int) refPosition.load();
            if (pos < refLoopStart || pos >= refLoopEnd)
                pos = refLoopStart;
            if (s.reference)
            {
                for (int i = 0; i < n; ++i)
                {
                    const float gi = refGain.getNextValue();
                    for (int ch = 0; ch < numCh; ++ch)
                        buffer.setSample (ch, i, gi * ref.getSample (jmin (ch, ref.getNumChannels() - 1), pos));
                    if (++pos >= refLoopEnd)
                        pos = refLoopStart;
                }
                refScope.push (buffer, n);
            }
            else
            {
                pos += n;   // läuft mit, damit das Umschalten an der passenden Stelle landet
                while (pos >= refLoopEnd)
                    pos -= jmax (1, refLoopEnd - refLoopStart);
            }
            refPosition.store ((double) pos);
        }
    }

    if (s.mono && numCh == 2)
    {
        auto* l = buffer.getWritePointer (0);
        auto* r = buffer.getWritePointer (1);
        for (int i = 0; i < n; ++i)
            l[i] = r[i] = 0.5f * (l[i] + r[i]);
    }
}
