#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>

namespace pbm
{
    /** Dither am Ende der Kette: TPDF-Rauschen (±1 LSB), Quantisierung auf die Wortbreite, Rauschformung per
        Fehlerrückführung. Auto-Blanking: nach 0,7 s digitaler Stille kein Rauschen (Stille bleibt Stille). */
    class Dither
    {
    public:
        static constexpr int bitDepths[6] = { 0, 24, 20, 16, 12, 8 };

        void prepare (double sampleRate)
        {
            blankSamples = (int) (0.7 * sampleRate);
            reset();
        }

        void reset()
        {
            for (auto& e : error)
                e.fill (0.0f);
            silentFor = 0;
        }

        /** bitsIndex 0 = aus. shaping 0..3. */
        void process (juce::AudioBuffer<float>& b, int numSamples, int bitsIndex, int shaping, bool autoBlank) noexcept
        {
            const int bits = bitDepths[juce::jlimit (0, 5, bitsIndex)];
            if (bits == 0)
                return;
            const float scale = (float) (1 << (bits - 1)), lsb = 1.0f / scale;
            const auto& c = coefficients (shaping);
            const int numCh = juce::jmin (2, b.getNumChannels());

            for (int i = 0; i < numSamples; ++i)
            {
                bool silent = true;
                for (int ch = 0; ch < numCh; ++ch)
                    silent = silent && b.getSample (ch, i) == 0.0f;
                silentFor = silent ? silentFor + 1 : 0;
                const bool blank = autoBlank && silentFor > blankSamples;

                for (int ch = 0; ch < numCh; ++ch)
                {
                    float* d = b.getWritePointer (ch);
                    auto& e = error[(size_t) ch];
                    if (blank)
                    {
                        d[i] = 0.0f;
                        e.fill (0.0f);
                        continue;
                    }
                    float shaped = d[i];
                    for (int k = 0; k < c.count; ++k)
                        shaped -= c.h[k] * e[(size_t) k];
                    const float tpdf = (rng.nextFloat() - rng.nextFloat()) * lsb;
                    const float q = std::round ((shaped + tpdf) * scale) / scale;
                    for (int k = order - 1; k > 0; --k)
                        e[(size_t) k] = e[(size_t) k - 1];
                    e[0] = juce::jlimit (-4.0f * lsb, 4.0f * lsb, q - shaped);
                    d[i] = juce::jlimit (-1.0f, 1.0f - lsb, q);
                }
            }
        }

    private:
        static constexpr int order = 8;
        struct Coeffs { int count; float h[order]; };

        static const Coeffs& coefficients (int shaping) noexcept
        {
            // aus / leicht (1. Ordnung) / mittel (3 Taps) / stark (5 Taps, Höhen bleiben unauffällig)
            static const Coeffs table[4] = {
                { 0, {} },
                { 1, { 1.0f } },
                { 3, { 1.623f, -0.982f, 0.109f } },
                { 5, { 2.033f, -2.165f, 1.959f, -1.590f, 0.6149f } },
            };
            return table[juce::jlimit (0, 3, shaping)];
        }

        std::array<std::array<float, order>, 2> error {};
        juce::Random rng { 0x5eed };
        int silentFor = 0, blankSamples = 33600;
    };
}
