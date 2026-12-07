#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <functional>
#include <vector>

/** STFT-Grundlage (Technik aus PB Spectral übernommen, hier eigenständig; gleiche Datei in PB Stabilizer und PB Clarity).

    Hann-Analyse und -Synthese mit wählbarer Überlappung. Je Rahmen ruft process() eine Funktion auf, die aus dem
    Spektrum (linkedPower) die reelle Verstärkung je Bin (gain) bestimmt. Zurück in den Zeitbereich geht nur die
    Änderung X·(G − 1): Ausgang = um fftSize verzögerter Eingang + Overlap-Add der Änderung. Sind alle
    Verstärkungen 1, wird nichts addiert - der Ausgang ist bitgenau der verzögerte Eingang. Die Phase jedes Bins
    bleibt unverändert, es gibt keine Crossover-Filter. Latenz = fftSize. */
class StftEngine
{
public:
    void prepare (double newSampleRate, int newFftSize, int newOverlap, int newNumChannels)
    {
        using namespace juce;
        sampleRate = newSampleRate;
        numChannels = jlimit (1, 2, newNumChannels);
        fftSize = newFftSize;
        overlap = newOverlap;
        hop = fftSize / overlap;
        numBins = fftSize / 2 + 1;
        fft = std::make_unique<dsp::FFT> (roundToInt (std::log2 ((double) fftSize)));

        // periodisches Hann-Fenster; Summe der w² über alle Rahmen ist konstant
        window.resize ((size_t) fftSize);
        double sumSquares = 0.0;
        for (int n = 0; n < fftSize; ++n)
        {
            window[(size_t) n] = (float) (0.5 - 0.5 * std::cos (MathConstants<double>::twoPi * n / fftSize));
            sumSquares += (double) window[(size_t) n] * window[(size_t) n];
        }

        std::vector<float> work ((size_t) fftSize * 2, 0.0f);

        // Skalierung des Rückwegs messen (statt annehmen) -> Overlap-Add-Faktor
        work[5] = 1.0f;
        fft->performRealOnlyForwardTransform (work.data(), true);
        fft->performRealOnlyInverseTransform (work.data());
        olaScale = (float) (1.0 / ((double) work[5] * sumSquares / hop));

        // Leistung so normieren, dass ein Sinus mit Amplitude 1 als 0 dB gemessen wird
        std::fill (work.begin(), work.end(), 0.0f);
        for (int n = 0; n < fftSize; ++n)
            work[(size_t) n] = window[(size_t) n] * (float) std::sin (MathConstants<double>::twoPi * (fftSize / 8) * n / fftSize);
        fft->performRealOnlyForwardTransform (work.data(), true);
        double total = 0.0;
        for (int k = 0; k < numBins; ++k)
            total += (double) work[(size_t) (2 * k)] * work[(size_t) (2 * k)] + (double) work[(size_t) (2 * k + 1)] * work[(size_t) (2 * k + 1)];
        powerNorm = (float) (1.0 / total);

        for (auto& c : channels)
        {
            c.frame.assign ((size_t) fftSize, 0.0f);
            c.accum.assign ((size_t) fftSize, 0.0f);
            c.ready.assign ((size_t) hop, 0.0f);
            c.dry.assign ((size_t) fftSize, 0.0f);
            c.work.assign ((size_t) fftSize * 2, 0.0f);
        }
        linkedPower.assign ((size_t) numBins, 0.0f);
        gain.assign ((size_t) numBins, 1.0f);
        binHz.resize ((size_t) numBins);
        for (int k = 0; k < numBins; ++k)
            binHz[(size_t) k] = (float) (k * sampleRate / fftSize);
        reset();
    }

    void reset()
    {
        for (auto& c : channels)
        {
            std::fill (c.frame.begin(), c.frame.end(), 0.0f);
            std::fill (c.accum.begin(), c.accum.end(), 0.0f);
            std::fill (c.ready.begin(), c.ready.end(), 0.0f);
            std::fill (c.dry.begin(), c.dry.end(), 0.0f);
            c.dryPos = 0;
        }
        std::fill (gain.begin(), gain.end(), 1.0f);
        inCount = fftSize - hop;
        outCount = 0;
    }

    /** Verarbeitet an Ort und Stelle. onFrame() füllt gain (numBins Werte) aus linkedPower.
        changeScale (optional, je Ausgangs-Sample 0..1) wichtet die Änderung - z.B. Transienten unbearbeitet lassen.
        delta: nur die Änderung hören. */
    template <typename OnFrame>
    void process (juce::AudioBuffer<float>& buffer, bool delta, const float* changeScale, OnFrame&& onFrame)
    {
        const int chans = juce::jmin (numChannels, buffer.getNumChannels());
        const int n = buffer.getNumSamples();
        for (int i = 0; i < n; ++i)
        {
            const float scale = changeScale != nullptr ? changeScale[i] : 1.0f;
            for (int ch = 0; ch < chans; ++ch)
            {
                auto& c = channels[(size_t) ch];
                float* data = buffer.getWritePointer (ch);
                const float x = data[i];
                const float dry = c.dry[(size_t) c.dryPos];
                c.dry[(size_t) c.dryPos] = x;
                c.dryPos = c.dryPos + 1 == fftSize ? 0 : c.dryPos + 1;
                const float change = c.ready[(size_t) outCount] * scale;
                data[i] = delta ? change : dry + change;

                c.frame[(size_t) inCount] = x;
                if (chans == 1 && numChannels == 2)
                    channels[1].frame[(size_t) inCount] = x;   // Mono-Block: zweiter Kanal misst dasselbe
            }

            ++outCount;
            if (++inCount == fftSize)
            {
                processFrame (onFrame);
                inCount = fftSize - hop;
                outCount = 0;
            }
        }
    }

    double sampleRate = 48000.0;
    int numChannels = 2, fftSize = 2048, overlap = 8, hop = 256, numBins = 1025;
    std::vector<float> linkedPower;   // je Bin, Mittel der Kanäle, Sinus = 1
    std::vector<float> gain;          // je Bin, reell (von onFrame gefüllt)
    std::vector<float> binHz;
    float frameSeconds() const noexcept { return (float) hop / (float) sampleRate; }

private:
    template <typename OnFrame>
    void processFrame (OnFrame& onFrame)
    {
        const int chans = numChannels;
        for (int ch = 0; ch < chans; ++ch)
        {
            auto& c = channels[(size_t) ch];
            for (int i = 0; i < fftSize; ++i)
                c.work[(size_t) i] = c.frame[(size_t) i] * window[(size_t) i];
            std::fill (c.work.begin() + fftSize, c.work.end(), 0.0f);
            fft->performRealOnlyForwardTransform (c.work.data(), true);
        }

        std::fill (linkedPower.begin(), linkedPower.end(), 0.0f);
        for (int ch = 0; ch < chans; ++ch)
        {
            const auto& w = channels[(size_t) ch].work;
            for (int k = 0; k < numBins; ++k)
            {
                const float re = w[(size_t) (2 * k)], im = w[(size_t) (2 * k + 1)];
                linkedPower[(size_t) k] += (re * re + im * im) * powerNorm / (float) chans;
            }
        }

        onFrame();

        float maxDiff = 0.0f;
        for (int k = 0; k < numBins; ++k)
            maxDiff = juce::jmax (maxDiff, std::abs (gain[(size_t) k] - 1.0f));

        if (maxDiff > 1.0e-7f)
        {
            for (int ch = 0; ch < chans; ++ch)
            {
                auto& c = channels[(size_t) ch];
                for (int k = 0; k < numBins; ++k)
                {
                    const float d = gain[(size_t) k] - 1.0f;
                    c.work[(size_t) (2 * k)] *= d;
                    c.work[(size_t) (2 * k + 1)] *= d;
                }
                for (int i = 2 * numBins; i < 2 * fftSize; ++i)
                    c.work[(size_t) i] = 0.0f;
                fft->performRealOnlyInverseTransform (c.work.data());
                for (int i = 0; i < fftSize; ++i)
                    c.accum[(size_t) i] += c.work[(size_t) i] * window[(size_t) i] * olaScale;
            }
        }

        for (int ch = 0; ch < chans; ++ch)
        {
            auto& c = channels[(size_t) ch];
            std::copy (c.accum.begin(), c.accum.begin() + hop, c.ready.begin());
            std::copy (c.accum.begin() + hop, c.accum.end(), c.accum.begin());
            std::fill (c.accum.end() - hop, c.accum.end(), 0.0f);
            std::copy (c.frame.begin() + hop, c.frame.end(), c.frame.begin());
        }
    }

    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window;
    float powerNorm = 1.0f, olaScale = 1.0f;

    struct Channel
    {
        std::vector<float> frame, accum, ready, dry, work;
        int dryPos = 0;
    };
    std::array<Channel, 2> channels;
    int inCount = 0, outCount = 0;
};

//==============================================================================
/** Bänder ohne Crossover: jedes Bin gehört mit dreieckigen Gewichten (Summe 1) zu den zwei nächsten Bändern.
    Die Bandmitten liegen gleichmäßig auf einer Skala (z.B. log2 oder ERB). */
class BandLayout
{
public:
    /** centresHz: aufsteigend. scale: Hz -> Skala, auf der die Dreiecke gleichmäßig sind. */
    void prepare (const std::vector<float>& binHz, const std::vector<float>& newCentresHz, std::function<float (float)> newScale)
    {
        scale = std::move (newScale);
        centresHz = newCentresHz;
        numBands = (int) centresHz.size();
        centres.resize ((size_t) numBands);
        for (int b = 0; b < numBands; ++b)
            centres[(size_t) b] = scale (centresHz[(size_t) b]);

        const int bins = (int) binHz.size();
        binBand.assign ((size_t) bins, 0);
        binWeight.assign ((size_t) bins, 0.0f);
        for (int k = 0; k < bins; ++k)
        {
            const float e = scale (juce::jmax (1.0f, binHz[(size_t) k]));
            int band = 0;
            float w = 0.0f;
            if (e >= centres.back())
                band = numBands - 1;
            else if (e > centres.front())
            {
                while (band < numBands - 2 && e >= centres[(size_t) (band + 1)])
                    ++band;
                w = (e - centres[(size_t) band]) / (centres[(size_t) (band + 1)] - centres[(size_t) band]);
            }
            binBand[(size_t) k] = band;
            binWeight[(size_t) k] = juce::jlimit (0.0f, 1.0f, w);
        }
        smoothDb.assign ((size_t) bins, 0.0f);
        rawDb.assign ((size_t) bins, 0.0f);
    }

    /** Leistung je Bin -> Leistung je Band. */
    void toBands (const std::vector<float>& power, float* bandPower) const
    {
        std::fill (bandPower, bandPower + numBands, 0.0f);
        for (size_t k = 1; k < power.size(); ++k)   // DC zählt nicht
        {
            const int b = binBand[k];
            const float w = binWeight[k];
            bandPower[b] += (1.0f - w) * power[k];
            if (w > 0.0f)
                bandPower[b + 1] += w * power[k];
        }
    }

    /** dB je Band -> lineare Verstärkung je Bin: zwischen den Bändern interpoliert und über 7 Bins geglättet
        (im Bass sind Bänder schmaler als ein Bin - ein steiler Verlauf gäbe eine lange Impulsantwort).
        Gibt false zurück, wenn alle Werte 0 dB sind (gain bleibt dann 1). */
    bool toBinGains (const float* bandDb, std::vector<float>& gainOut)
    {
        const int bins = (int) gainOut.size();
        bool active = false;
        for (int k = 0; k < bins; ++k)
        {
            const int b = binBand[(size_t) k];
            const float w = binWeight[(size_t) k];
            rawDb[(size_t) k] = w > 0.0f ? bandDb[b] * (1.0f - w) + bandDb[b + 1] * w : bandDb[b];
            active |= rawDb[(size_t) k] != 0.0f;
        }
        if (! active)
        {
            std::fill (gainOut.begin(), gainOut.end(), 1.0f);
            return false;
        }
        constexpr float kernel[] = { 1, 2, 3, 4, 3, 2, 1 };
        for (int k = 0; k < bins; ++k)
        {
            float acc = 0.0f;
            for (int j = -3; j <= 3; ++j)
            {
                int i = std::abs (k + j);                       // an DC spiegeln
                if (i >= bins) i = 2 * (bins - 1) - i;          // an Nyquist spiegeln
                acc += kernel[j + 3] * rawDb[(size_t) i];
            }
            smoothDb[(size_t) k] = acc / 16.0f;
            gainOut[(size_t) k] = std::pow (10.0f, smoothDb[(size_t) k] * 0.05f);
        }
        return true;
    }

    int numBands = 0;
    std::vector<float> centresHz, centres;
    std::vector<int> binBand;
    std::vector<float> binWeight;

private:
    std::function<float (float)> scale;
    std::vector<float> smoothDb, rawDb;
};
