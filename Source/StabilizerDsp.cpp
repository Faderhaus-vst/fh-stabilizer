#include "StabilizerDsp.h"

using namespace juce;

namespace
{
    constexpr float silenceDb = -150.0f;
    constexpr float gateDb = -70.0f;            // leiser (Summe aller Bänder) misst nichts
    constexpr float lookaheadSeconds = 0.005f;  // Transienten: so viel früher wird die Korrektur zurückgenommen

    inline float smoothStep (float x) { x = jlimit (0.0f, 1.0f, x); return x * x * (3.0f - 2.0f * x); }
    inline float coeff (double sr, float seconds) { return (float) std::exp (-1.0 / (jmax (1.0e-5, (double) seconds) * sr)); }

    // Zielkurven relativ zu rosa Rauschen (dB) an 10 Stützstellen; dazwischen auf log-Frequenz interpoliert.
    // Eigene Kurven aus der typischen Langzeit-Balance gemasterter Musik (Bass vorn, Höhen fallen ab).
    constexpr int numNodes = 10;
    constexpr float nodeHz[numNodes] = { 30, 60, 120, 250, 500, 1000, 2000, 4000, 8000, 16000 };
    constexpr float curves[StabilizerDsp::numTargets - 1][numNodes] = {
        {  0.0f, 3.0f, 3.0f, 1.0f, -1.5f, -4.0f, -6.5f,  -9.0f, -12.0f, -18.0f },   // Ausgewogen
        { -2.0f, 3.5f, 2.5f, 0.0f, -2.0f, -3.5f, -5.0f,  -7.0f, -10.0f, -16.0f },   // Pop
        { -4.0f, 1.0f, 2.5f, 1.5f,  0.0f, -2.5f, -5.0f,  -7.5f, -11.0f, -18.0f },   // Rock
        {  3.0f, 6.5f, 4.5f, 1.0f, -2.5f, -5.0f, -7.5f, -10.0f, -13.0f, -19.0f },   // Hip-Hop
        {  2.0f, 6.0f, 4.0f, 0.5f, -2.5f, -5.0f, -7.0f,  -9.0f, -11.5f, -16.0f },   // Elektronisch
        { -8.0f,-3.0f, 0.5f, 1.0f,  0.0f, -2.5f, -5.0f,  -8.0f, -11.5f, -18.0f },   // Akustisch
        { -6.0f,-2.0f, 1.0f, 2.0f,  1.0f, -2.0f, -5.5f,  -9.5f, -14.0f, -22.0f },   // Orchester
        {  4.0f, 6.0f, 5.0f, 2.0f, -1.0f, -4.5f, -8.0f, -11.5f, -15.0f, -22.0f },   // Warm
        { -4.0f, 0.0f, 1.0f, 0.0f, -2.0f, -3.5f, -5.0f,  -6.5f,  -9.0f, -14.0f },   // Hell
        {  0.0f, 0.0f, 0.0f, 0.0f,  0.0f,  0.0f,  0.0f,   0.0f,   0.0f,   0.0f },   // Flach (rosa)
    };
}

StabilizerDsp::Meter::Meter()
{
    for (auto* arr : { &measured, &target, &correction, &live, &learned })
        for (auto& v : *arr)
            v.store (0.0f);
}

StabilizerDsp::StabilizerDsp()
{
    for (auto& v : custom)
        v.store (0.0f);
}

//==============================================================================
float StabilizerDsp::bandCentreHz (int band)
{
    return lowestHz * std::pow (highestHz / lowestHz, (float) band / (float) (numBands - 1));
}

float StabilizerDsp::targetDb (int target, float hz)
{
    target = jlimit (0, numTargets - 2, target);
    const auto& c = curves[target];
    if (hz <= nodeHz[0])
        return c[0];
    if (hz >= nodeHz[numNodes - 1])
        return c[numNodes - 1] - 6.0f * std::log2 (hz / nodeHz[numNodes - 1]);   // oberhalb 16 kHz weiter fallend
    int i = 0;
    while (i < numNodes - 2 && hz >= nodeHz[i + 1])
        ++i;
    const float t = std::log2 (hz / nodeHz[i]) / std::log2 (nodeHz[i + 1] / nodeHz[i]);
    const float s = 0.5f - 0.5f * std::cos (MathConstants<float>::pi * jlimit (0.0f, 1.0f, t));
    return c[i] + (c[i + 1] - c[i]) * s;
}

float StabilizerDsp::currentTargetDb (int target, int band) const
{
    if (target == customTarget && customValid.load (std::memory_order_relaxed))
        return custom[(size_t) band].load (std::memory_order_relaxed);
    return targetDb (target == customTarget ? 0 : target, bandCentreHz (band));
}

void StabilizerDsp::splitWeights (float hz, float lowSplitHz, float highSplitHz, float& low, float& mid, float& high)
{
    // weiche Übergänge über eine Oktave um die Trennfrequenz
    lowSplitHz = jlimit (20.0f, 20000.0f, lowSplitHz);
    highSplitHz = jmax (lowSplitHz, highSplitHz);
    low = 1.0f - smoothStep (std::log2 (jmax (1.0f, hz) / lowSplitHz) + 0.5f);
    high = smoothStep (std::log2 (jmax (1.0f, hz) / highSplitHz) + 0.5f);
    mid = jmax (0.0f, 1.0f - low - high);
    const float sum = low + mid + high;
    low /= sum; mid /= sum; high /= sum;
}

int StabilizerDsp::fftSizeFor (double sr)
{
    return sr <= 50000.0 ? 4096 : (sr <= 100000.0 ? 8192 : 16384);
}

void StabilizerDsp::makeLayout (BandLayout& l, const std::vector<float>& binHz)
{
    std::vector<float> centres ((size_t) numBands);
    for (int b = 0; b < numBands; ++b)
        centres[(size_t) b] = bandCentreHz (b);
    l.prepare (binHz, centres, [] (float hz) { return std::log2 (hz); });
}

void StabilizerDsp::calibrate (const BandLayout& l, const std::vector<float>& binHz, std::array<float, numBands>& cal)
{
    // Antwort jedes Bandes auf ein ideales rosa Spektrum (Leistung je Bin ~ 1/f) -> rosa misst überall gleich
    std::vector<float> pink (binHz.size(), 0.0f);
    for (size_t k = 1; k < binHz.size(); ++k)
        pink[k] = 1000.0f / binHz[k];
    std::array<float, numBands> p {};
    l.toBands (pink, p.data());
    for (int b = 0; b < numBands; ++b)
        cal[(size_t) b] = p[(size_t) b] > 1.0e-20f ? 10.0f * std::log10 (p[(size_t) b]) : 0.0f;
}

void StabilizerDsp::removeMean (std::array<float, numBands>& c)
{
    float sum = 0.0f;
    for (auto v : c) sum += v;
    for (auto& v : c) v -= sum / (float) numBands;
}

//==============================================================================
void StabilizerDsp::prepare (double sr, int maxBlockSize, int numChannels)
{
    engine.prepare (sr, fftSizeFor (sr), overlap, numChannels);
    makeLayout (layout, engine.binHz);
    calibrate (layout, engine.binHz, calibDb);

    const int look = roundToInt (lookaheadSeconds * sr);
    transDelay.assign ((size_t) jmax (1, engine.fftSize - look), 0.0f);
    scale.assign ((size_t) jmax (1, maxBlockSize), 1.0f);
    aFastUp = coeff (sr, 0.0005f); aFastDown = coeff (sr, 0.030f);
    aSlowUp = coeff (sr, 0.030f);  aSlowDown = coeff (sr, 0.200f);
    aHoldUp = coeff (sr, 0.001f);  aHoldDown = coeff (sr, 0.080f);
    tameSmooth.reset (sr, 0.05);
    outGain.reset (sr, 0.03);
    reset();
}

void StabilizerDsp::reset()
{
    engine.reset();
    initialised = false;
    smoothed.fill (0.0f);
    correction.fill (0.0f);
    level.fill (silenceDb);
    fastEnv = slowEnv = transEnv = 0.0f;
    std::fill (transDelay.begin(), transDelay.end(), 0.0f);
    transPos = 0;
    frameTransient = 0.0f;
    tameSmooth.setCurrentAndTargetValue (tameSmooth.getTargetValue());
    outGain.setCurrentAndTargetValue (outGain.getTargetValue());
    meter.valid.store (false);
}

void StabilizerDsp::setCustomTarget (const std::array<float, numBands>& curve)
{
    for (int b = 0; b < numBands; ++b)
        custom[(size_t) b].store (std::isfinite (curve[(size_t) b]) ? jlimit (-40.0f, 40.0f, curve[(size_t) b]) : 0.0f);
    customValid.store (true);
}

std::array<float, StabilizerDsp::numBands> StabilizerDsp::getCustomTarget() const
{
    std::array<float, numBands> c {};
    for (int b = 0; b < numBands; ++b)
        c[(size_t) b] = custom[(size_t) b].load();
    return c;
}

bool StabilizerDsp::getLearnedCurve (std::array<float, numBands>& out) const
{
    if ((float) meter.learnFrames.load() * engine.frameSeconds() < 2.0f)
        return false;
    for (int b = 0; b < numBands; ++b)
        out[(size_t) b] = meter.learned[(size_t) b].load();
    removeMean (out);
    return true;
}

bool StabilizerDsp::analyseReference (const AudioBuffer<float>& audio, double sr, std::array<float, numBands>& out)
{
    if (sr <= 0.0 || audio.getNumSamples() < (int) (sr * 2.0))
        return false;

    const int size = fftSizeFor (sr), hop = size / 2, bins = size / 2 + 1;
    dsp::FFT fft (roundToInt (std::log2 ((double) size)));
    std::vector<float> window ((size_t) size), work ((size_t) size * 2), power ((size_t) bins), binHz ((size_t) bins);
    for (int n = 0; n < size; ++n)
        window[(size_t) n] = (float) (0.5 - 0.5 * std::cos (MathConstants<double>::twoPi * n / size));
    for (int k = 0; k < bins; ++k)
        binHz[(size_t) k] = (float) (k * sr / size);

    BandLayout l;
    makeLayout (l, binHz);
    std::array<float, numBands> cal {};
    calibrate (l, binHz, cal);

    // erst alle Rahmen messen, dann nur die lauten mitteln (Pausen und Ausklang zählen nicht)
    std::vector<std::array<float, numBands>> frames;
    std::vector<float> energy;
    const int chans = jmin (2, audio.getNumChannels());
    for (int start = 0; start + size <= audio.getNumSamples(); start += hop)
    {
        std::fill (power.begin(), power.end(), 0.0f);
        for (int ch = 0; ch < chans; ++ch)
        {
            const float* x = audio.getReadPointer (ch, start);
            for (int n = 0; n < size; ++n)
                work[(size_t) n] = x[n] * window[(size_t) n];
            std::fill (work.begin() + size, work.end(), 0.0f);
            fft.performRealOnlyForwardTransform (work.data(), true);
            for (int k = 0; k < bins; ++k)
                power[(size_t) k] += work[(size_t) (2 * k)] * work[(size_t) (2 * k)] + work[(size_t) (2 * k + 1)] * work[(size_t) (2 * k + 1)];
        }
        std::array<float, numBands> bp {}, lv {};
        l.toBands (power, bp.data());
        float e = 0.0f;
        for (int b = 0; b < numBands; ++b)
        {
            e += bp[(size_t) b];
            lv[(size_t) b] = 10.0f * std::log10 (bp[(size_t) b] + 1.0e-20f) - cal[(size_t) b];
        }
        frames.push_back (lv);
        energy.push_back (10.0f * std::log10 (e + 1.0e-20f));
    }
    if (frames.size() < 8)
        return false;

    const float loudest = *std::max_element (energy.begin(), energy.end());
    std::array<double, numBands> sum {};
    int used = 0;
    for (size_t f = 0; f < frames.size(); ++f)
        if (energy[f] > loudest - 20.0f)
        {
            for (int b = 0; b < numBands; ++b)
                sum[(size_t) b] += frames[f][(size_t) b];
            ++used;
        }
    if (used < 4 || loudest < -60.0f)   // unnormierte FFT-Leistung: Sinus mit Amplitude 1 misst ~+60 dB
        return false;
    for (int b = 0; b < numBands; ++b)
        out[(size_t) b] = (float) (sum[(size_t) b] / used);
    removeMean (out);
    return true;
}

//==============================================================================
void StabilizerDsp::process (AudioBuffer<float>& buffer, const Settings& s)
{
    ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int chans = jmin (engine.numChannels, buffer.getNumChannels());
    if ((int) scale.size() < n)
        scale.resize ((size_t) n, 1.0f);   // nur, wenn der Host größere Blöcke schickt als angekündigt

    // Transienten: auf dem unverzögerten Eingang erkennen, um (Latenz - Vorlauf) verzögert auf die Änderung anwenden
    tameSmooth.setTargetValue (jlimit (0.0f, 1.0f, s.transients));
    bool useScale = tameSmooth.isSmoothing() || tameSmooth.getTargetValue() > 0.0f;
    float framePeak = frameTransient;
    for (int i = 0; i < n; ++i)
    {
        float x = 0.0f;
        for (int ch = 0; ch < chans; ++ch)
            x = jmax (x, std::abs (buffer.getSample (ch, i)));
        fastEnv = x > fastEnv ? x + (fastEnv - x) * aFastUp : x + (fastEnv - x) * aFastDown;
        slowEnv = x > slowEnv ? x + (slowEnv - x) * aSlowUp : x + (slowEnv - x) * aSlowDown;
        const float ratioDb = 20.0f * std::log10 ((fastEnv + 1.0e-6f) / (slowEnv + 1.0e-6f));
        const float t = fastEnv > 1.0e-4f ? jlimit (0.0f, 1.0f, (ratioDb - 1.5f) / 6.0f) : 0.0f;
        transEnv = t > transEnv ? t + (transEnv - t) * aHoldUp : t + (transEnv - t) * aHoldDown;
        framePeak = jmax (framePeak, transEnv);

        const float delayed = transDelay[(size_t) transPos];
        transDelay[(size_t) transPos] = transEnv;
        transPos = transPos + 1 == (int) transDelay.size() ? 0 : transPos + 1;
        scale[(size_t) i] = 1.0f - tameSmooth.getNextValue() * delayed;
    }
    frameTransient = framePeak;

    engine.process (buffer, s.delta, useScale ? scale.data() : nullptr, [this, &s] { processFrame (s); });

    outGain.setTargetValue (Decibels::decibelsToGain (s.outputDb));
    if (outGain.isSmoothing() || std::abs (outGain.getTargetValue() - 1.0f) > 1.0e-7f)
        for (int i = 0; i < n; ++i)
        {
            const float g = outGain.getNextValue();
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.getWritePointer (ch)[i] *= g;
        }
}

void StabilizerDsp::processFrame (const Settings& s)
{
    const float frameSec = engine.frameSeconds();
    const float trans = frameTransient;
    frameTransient = 0.0f;

    layout.toBands (engine.linkedPower, bandPower.data());
    float total = 0.0f;
    for (int b = 0; b < numBands; ++b)
    {
        total += bandPower[(size_t) b];
        level[(size_t) b] = bandPower[(size_t) b] > 1.0e-15f ? 10.0f * std::log10 (bandPower[(size_t) b]) - calibDb[(size_t) b] : silenceDb;
    }
    const bool audible = total > 1.0e-15f && 10.0f * std::log10 (total) > gateDb;

    // Messung: Langzeit-Mittel in dB; Transienten zählen weniger, Stille friert ein
    const float weight = 1.0f - 0.85f * jlimit (0.0f, 1.0f, s.transients) * trans;
    float tau = 8.0f * std::pow (0.025f, jlimit (0.0f, 1.0f, s.speed));
    if (s.mode == modeCut)
        tau *= 0.35f;
    if (audible)
    {
        if (! initialised)
        {
            for (int b = 0; b < numBands; ++b)
                smoothed[(size_t) b] = level[(size_t) b] > silenceDb + 1.0f ? level[(size_t) b] : -100.0f;
            initialised = true;
        }
        else
        {
            const float a = std::exp (-frameSec * weight / tau);
            for (int b = 0; b < numBands; ++b)
            {
                const float l = jmax (level[(size_t) b], -100.0f);
                smoothed[(size_t) b] = l + (smoothed[(size_t) b] - l) * a;
            }
        }

        const int learnState = meter.learn.load (std::memory_order_relaxed);
        if (learnState == 1)
        {
            learnSum.fill (0.0);
            learnCount = 0;
            meter.learnFrames.store (0);
            meter.learn.store (2);
        }
        if (learnState >= 1 && weight > 0.5f)
        {
            for (int b = 0; b < numBands; ++b)
                learnSum[(size_t) b] += jmax (level[(size_t) b], -100.0f);
            ++learnCount;
            for (int b = 0; b < numBands; ++b)
                meter.learned[(size_t) b].store ((float) (learnSum[(size_t) b] / learnCount), std::memory_order_relaxed);
            meter.learnFrames.store (learnCount);
        }
    }

    // Ziel, Empfindlichkeit, Ausrichtung
    std::array<float, numBands> target {}, sens {};
    float loudest = -200.0f;
    for (int b = 0; b < numBands; ++b)
    {
        target[(size_t) b] = currentTargetDb (s.target, b);
        loudest = jmax (loudest, smoothed[(size_t) b]);
    }
    const float floorDb = loudest - (25.0f + 45.0f * jlimit (0.0f, 1.0f, s.sensitivity));
    double offSum = 0.0, offWeight = 0.0;
    for (int b = 0; b < numBands; ++b)
    {
        sens[(size_t) b] = initialised ? smoothStep ((smoothed[(size_t) b] - floorDb) / 10.0f) : 0.0f;
        offSum += sens[(size_t) b] * (smoothed[(size_t) b] - target[(size_t) b]);
        offWeight += sens[(size_t) b];
    }
    const float offset = offWeight > 1.0e-6 ? (float) (offSum / offWeight) : 0.0f;

    // Korrektur je Band: Abweichung vom Ziel, mit Stärke je Bereich
    const float amount = jlimit (0.0f, 1.0f, s.amount);
    for (int b = 0; b < numBands; ++b)
    {
        float lo, mid, hi;
        splitWeights (bandCentreHz (b), s.lowSplitHz, s.highSplitHz, lo, mid, hi);
        const float regionAmount = lo * s.lowAmount + mid * s.midAmount + hi * s.highAmount;
        const float deviation = smoothed[(size_t) b] - target[(size_t) b] - offset;
        raw[(size_t) b] = audible || initialised ? -deviation * amount * regionAmount * sens[(size_t) b] : 0.0f;
    }

    // Glättung über die Frequenz (Gauß über die Bänder, an den Rändern neu normiert)
    const float sigma = 0.6f + 4.0f * jlimit (0.0f, 1.0f, s.smoothing);
    for (int b = 0; b < numBands; ++b)
    {
        float acc = 0.0f, wsum = 0.0f;
        const int reach = (int) std::ceil (3.0f * sigma);
        for (int j = jmax (0, b - reach); j <= jmin (numBands - 1, b + reach); ++j)
        {
            const float d = (float) (j - b) / sigma;
            const float w = std::exp (-0.5f * d * d);
            acc += w * raw[(size_t) j];
            wsum += w;
        }
        float v = acc / wsum;
        if (s.mode == modeCut)
            v = jmin (0.0f, v);
        work[(size_t) b] = jlimit (-maxCorrectionDb, maxCorrectionDb, v);
    }

    // zeitlich weich nachführen (auch Reglerbewegungen)
    const float c = std::exp (-frameSec / (s.mode == modeCut ? 0.06f : 0.15f));
    for (int b = 0; b < numBands; ++b)
    {
        auto& e = correction[(size_t) b];
        e = work[(size_t) b] + (e - work[(size_t) b]) * c;
        if (std::abs (e) < 1.0e-5f && work[(size_t) b] == 0.0f)
            e = 0.0f;
    }

    layout.toBinGains (correction.data(), engine.gain);

    //--- Anzeige ------------------------------------------------------------------------
    for (int b = 0; b < numBands; ++b)
    {
        meter.measured[(size_t) b].store (smoothed[(size_t) b] - offset, std::memory_order_relaxed);
        meter.target[(size_t) b].store (target[(size_t) b], std::memory_order_relaxed);
        meter.correction[(size_t) b].store (correction[(size_t) b], std::memory_order_relaxed);
        meter.live[(size_t) b].store (level[(size_t) b] > silenceDb + 1.0f ? level[(size_t) b] - offset : -200.0f, std::memory_order_relaxed);
    }
    meter.valid.store (initialised, std::memory_order_relaxed);
    meter.transient.store (trans, std::memory_order_relaxed);
    meter.frames.fetch_add (1, std::memory_order_relaxed);
}
