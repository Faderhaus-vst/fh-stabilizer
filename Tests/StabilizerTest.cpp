// Messprogramm für FH Stabilizer - läuft im Release-CI, Release nur wenn alles grün ist.
#include "StabilizerDsp.h"
#include "PbTest.h"

using namespace juce;

namespace
{
    /** Mittlere Leistung (dB) im Bereich f1..f2 über ein gemitteltes Spektrum (Hann, 8192 Punkte, halb überlappt). */
    float bandDb (const pbtest::Buffer& b, int start, int length, double sr, float f1, float f2, int channel = 0)
    {
        constexpr int order = 13, size = 1 << order;
        dsp::FFT fft (order);
        std::vector<float> work (2 * size), win (size);
        for (int n = 0; n < size; ++n)
            win[(size_t) n] = 0.5f - 0.5f * std::cos (MathConstants<float>::twoPi * n / size);
        double sum = 0.0;
        int frames = 0;
        for (int s = start; s + size <= start + length; s += size / 2, ++frames)
        {
            std::fill (work.begin(), work.end(), 0.0f);
            for (int n = 0; n < size; ++n)
                work[(size_t) n] = b.getSample (channel, s + n) * win[(size_t) n];
            fft.performRealOnlyForwardTransform (work.data(), true);
            for (int k = (int) (f1 * size / sr); k <= (int) (f2 * size / sr); ++k)
                sum += (double) work[(size_t) (2 * k)] * work[(size_t) (2 * k)] + (double) work[(size_t) (2 * k + 1)] * work[(size_t) (2 * k + 1)];
        }
        return 10.0f * std::log10 ((float) (sum / jmax (1, frames)) + 1.0e-20f);
    }

    /** Rosa Rauschen (Paul Kellet). */
    pbtest::Buffer pink (double seconds, double sr, float amp, int seed = 7)
    {
        auto b = pbtest::silence (seconds, sr);
        Random rng (seed);
        float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const float w = rng.nextFloat() * 2.0f - 1.0f;
            b0 = 0.99886f * b0 + w * 0.0555179f; b1 = 0.99332f * b1 + w * 0.0750759f; b2 = 0.96900f * b2 + w * 0.1538520f;
            b3 = 0.86650f * b3 + w * 0.3104856f; b4 = 0.55000f * b4 + w * 0.5329522f; b5 = -0.7616f * b5 - w * 0.0168980f;
            const float v = amp * 0.11f * (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362f);
            b6 = w * 0.115926f;
            b.setSample (0, i, v);
            b.setSample (1, i, v);
        }
        return b;
    }

    void run (StabilizerDsp& dsp, pbtest::Buffer& x, const StabilizerDsp::Settings& s, int block = 512)
    {
        for (int pos = 0; pos < x.getNumSamples(); pos += block)
        {
            const int n = jmin (block, x.getNumSamples() - pos);
            pbtest::Buffer view (x.getArrayOfWritePointers(), x.getNumChannels(), pos, n);
            dsp.process (view, s);
        }
    }

    float minCorrection (const StabilizerDsp& d, float f1, float f2, bool wantMax)
    {
        float v = wantMax ? -100.0f : 100.0f;
        for (int b = 0; b < StabilizerDsp::numBands; ++b)
        {
            const float hz = StabilizerDsp::bandCentreHz (b);
            if (hz >= f1 && hz <= f2)
                v = wantMax ? jmax (v, d.meter.correction[(size_t) b].load()) : jmin (v, d.meter.correction[(size_t) b].load());
        }
        return v;
    }
}

int main()
{
    pbtest::Report r ("FH Stabilizer");
    constexpr double sr = 48000.0;
    StabilizerDsp dsp;

    //--- Latenz ------------------------------------------------------------------------
    {
        for (double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            dsp.prepare (rate, 512, 2);
            r.check (dsp.getLatency() == StabilizerDsp::fftSizeFor (rate), "Latenz gemeldet bei " + String (rate / 1000.0, 1) + " kHz: " + String (dsp.getLatency()));
        }
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.amount = 0.0f;
        auto x = pbtest::impulse (3 * dsp.getLatency(), 100);
        run (dsp, x, s);
        r.check (pbtest::indexOfPeak (x) == 100 + dsp.getLatency(), "Impuls kommt genau nach der gemeldeten Latenz (" + String (pbtest::indexOfPeak (x) - 100) + ")");
    }

    //--- neutral bei Amount 0 -----------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.amount = 0.0f;
        s.target = 9;   // flach: würde viel ändern
        s.transients = 1.0f;
        auto in = pbtest::noise (4.0, sr, 0.5f);
        auto x = in;
        run (dsp, x, s);
        const int lat = dsp.getLatency();
        float err = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = lat; i < x.getNumSamples(); ++i)
                err = jmax (err, std::abs (x.getSample (ch, i) - in.getSample (ch, i - lat)));
        r.check (err == 0.0f, "Amount 0: Ausgang bitgenau = verzögerter Eingang (max. Abweichung " + String (err) + ")");
    }

    //--- Stille, NaN --------------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.amount = 1.0f;
        auto x = pbtest::silence (2.0, sr);
        run (dsp, x, s);
        r.check (pbtest::peak (x) == 0.0f, "Stille bleibt still");

        s.speed = 1.0f; s.smoothing = 0.0f; s.sensitivity = 1.0f; s.transients = 1.0f; s.target = 9;
        auto n = pbtest::noise (3.0, sr, 1.0f);
        run (dsp, n, s, 37);
        r.check (pbtest::allFinite (n), "lautes Rauschen, extreme Einstellungen, Blöcke zu 37: keine NaN/Inf");
        r.check (pbtest::peak (n) < 8.0f, "lautes Rauschen: Ausgang begrenzt (Spitze " + pbtest::fmt (pbtest::peakDb (n), 1) + " dB)");

        // Einzelner Impuls nach Stille, dann Stille: keine Explosion
        auto imp = pbtest::impulse ((int) (3 * sr), 1000);
        run (dsp, imp, s);
        r.check (pbtest::allFinite (imp) && pbtest::peak (imp) < 4.0f, "Impuls nach Stille: endlich, Spitze " + pbtest::fmt (pbtest::peakDb (imp), 1) + " dB");

        // Mono
        StabilizerDsp mono;
        mono.prepare (sr, 512, 1);
        auto m = pbtest::noise (2.0, sr, 0.5f, 1);
        run (mono, m, s);
        r.check (pbtest::allFinite (m), "Mono: keine NaN/Inf");
    }

    //--- Wirkung: weißes Rauschen gegen flaches (rosa) Ziel -----------------------------
    {
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.target = 9;          // flach = rosa
        s.amount = 1.0f;
        s.speed = 0.9f;
        auto in = pbtest::noise (10.0, sr, 0.25f);
        auto x = in;
        run (dsp, x, s);
        const int lat = dsp.getLatency();
        const int from = (int) (6.0 * sr), len = (int) (3.5 * sr);
        const float inSlope  = bandDb (in, from - lat, len, sr, 4000, 8000) - bandDb (in, from - lat, len, sr, 125, 250);
        const float outSlope = bandDb (x, from, len, sr, 4000, 8000) - bandDb (x, from, len, sr, 125, 250);
        // weiß: +3 dB/Oktave gegenüber rosa -> 5 Oktaven = +15 dB; das Ziel will 0
        r.check (inSlope > 12.0f, "Eingang weiß: Höhen gegenüber 125-250 Hz +" + pbtest::fmt (inSlope, 1) + " dB");
        r.check (outSlope < inSlope - 10.0f, "Ausgang Richtung rosa gezogen: +" + pbtest::fmt (outSlope, 1) + " dB (vorher +" + pbtest::fmt (inSlope, 1) + ")");
        r.check (minCorrection (dsp, 5000, 9000, false) < -4.0f && minCorrection (dsp, 80, 200, true) > 4.0f,
                 "Korrektur: Höhen gesenkt (" + pbtest::fmt (minCorrection (dsp, 5000, 9000, false), 1) + " dB), Tiefen angehoben ("
                     + pbtest::fmt (minCorrection (dsp, 80, 200, true), 1) + " dB)");
        r.check (minCorrection (dsp, 20, 20000, true) <= StabilizerDsp::maxCorrectionDb + 0.01f && minCorrection (dsp, 20, 20000, false) >= -StabilizerDsp::maxCorrectionDb - 0.01f,
                 "Korrektur höchstens ±12 dB");

        // halbe Stärke wirkt ungefähr halb
        StabilizerDsp half;
        half.prepare (sr, 512, 2);
        auto s2 = s;
        s2.amount = 0.5f;
        auto y = in;
        run (half, y, s2);
        const float halfSlope = bandDb (y, from, len, sr, 4000, 8000) - bandDb (y, from, len, sr, 125, 250);
        r.check (halfSlope < inSlope - 4.0f && halfSlope > outSlope + 3.0f, "Amount 50 %: dazwischen (+" + pbtest::fmt (halfSlope, 1) + " dB)");
    }

    //--- Ziel schon erreicht: rosa Rauschen gegen flaches Ziel ändert fast nichts -------
    {
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.target = 9;
        s.amount = 1.0f;
        s.speed = 0.9f;
        auto x = pink (8.0, sr, 0.5f);
        run (dsp, x, s);
        const float lo = minCorrection (dsp, 50, 14000, false), hi = minCorrection (dsp, 50, 14000, true);
        r.check (lo > -2.5f && hi < 2.5f, "rosa Rauschen, flaches Ziel: Korrektur klein (" + pbtest::fmt (lo, 1) + " .. +" + pbtest::fmt (hi, 1) + " dB)");
    }

    //--- Cut senkt nur ------------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.target = 9; s.amount = 1.0f; s.speed = 0.9f; s.mode = StabilizerDsp::modeCut;
        auto x = pbtest::noise (6.0, sr, 0.25f);
        run (dsp, x, s);
        r.check (minCorrection (dsp, 20, 20000, true) <= 0.0f, "Cut: keine Anhebung (max " + pbtest::fmt (minCorrection (dsp, 20, 20000, true), 2) + " dB)");
        r.check (minCorrection (dsp, 5000, 9000, false) < -4.0f, "Cut: senkt die zu lauten Höhen (" + pbtest::fmt (minCorrection (dsp, 5000, 9000, false), 1) + " dB)");
    }

    //--- Low/Mid/High Amount --------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.target = 9; s.amount = 1.0f; s.speed = 0.9f; s.smoothing = 0.0f;
        s.lowAmount = 0.0f; s.highAmount = 1.0f; s.lowSplitHz = 200.0f;
        auto x = pbtest::noise (6.0, sr, 0.25f);
        run (dsp, x, s);
        const float low = jmax (std::abs (minCorrection (dsp, 20, 80, true)), std::abs (minCorrection (dsp, 20, 80, false)));
        r.check (low < 0.5f, "Low Amount 0: unter 80 Hz keine Korrektur (" + pbtest::fmt (low, 2) + " dB)");
        r.check (minCorrection (dsp, 5000, 9000, false) < -4.0f, "High Amount 100 %: Höhen werden weiter korrigiert");
    }

    //--- Transienten schonen -------------------------------------------------------------
    {
        // rosa Rauschen mit kurzen Schlägen; gemessen: Abweichung vom unbearbeiteten Signal rund um die Schläge
        const auto make = []
        {
            auto b = pink (8.0, 48000.0, 0.15f, 3);
            for (int hit = 0; hit < 16; ++hit)
            {
                const int at = (int) (0.5 * 48000.0 * hit) + 2400;
                for (int i = 0; i < 960; ++i)
                {
                    const float v = 0.8f * std::exp (-(float) i / 120.0f) * (float) std::sin (MathConstants<double>::twoPi * 3000.0 * i / 48000.0);
                    for (int ch = 0; ch < 2; ++ch)
                        b.setSample (ch, at + i, b.getSample (ch, at + i) + v);
                }
            }
            return b;
        };
        const auto errorAroundHits = [&] (float tame)
        {
            StabilizerDsp d;
            d.prepare (sr, 512, 2);
            StabilizerDsp::Settings s;
            s.target = 9; s.amount = 1.0f; s.speed = 0.8f; s.transients = tame;
            auto in = make();
            auto x = in;
            run (d, x, s);
            const int lat = d.getLatency();
            double err = 0.0;
            for (int hit = 8; hit < 16; ++hit)
            {
                const int at = (int) (0.5 * sr * hit) + 2400;
                for (int i = 0; i < 480; ++i)
                {
                    const float e = x.getSample (0, at + i + lat) - in.getSample (0, at + i);
                    err += (double) e * e;
                }
            }
            return 10.0f * std::log10 ((float) err + 1.0e-20f);
        };
        const float off = errorAroundHits (0.0f), on = errorAroundHits (1.0f);
        r.check (on < off - 6.0f, "Transienten 100 %: Schläge bleiben unbearbeitet (Abweichung " + pbtest::fmt (on - off, 1) + " dB gegenüber 0 %)");
    }

    //--- Delta = Ausgang - Eingang --------------------------------------------------------
    {
        StabilizerDsp a, b;
        a.prepare (sr, 512, 2);
        b.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.target = 3; s.amount = 0.8f; s.speed = 0.8f;
        auto in = pbtest::noise (4.0, sr, 0.3f);
        auto wet = in, del = in;
        run (a, wet, s);
        s.delta = true;
        run (b, del, s);
        const int lat = a.getLatency();
        float err = 0.0f, size = 0.0f;
        for (int i = lat; i < in.getNumSamples(); ++i)
        {
            err = jmax (err, std::abs (wet.getSample (0, i) - in.getSample (0, i - lat) - del.getSample (0, i)));
            size = jmax (size, std::abs (del.getSample (0, i)));
        }
        r.check (err < 1.0e-5f && size > 0.01f, "Delta: genau die Änderung (Rest " + String (err) + ", Delta-Spitze " + pbtest::fmt (pbtest::toDb (size), 1) + " dB)");
    }

    //--- Output, Sprünge --------------------------------------------------------------------
    {
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.amount = 0.0f; s.outputDb = 6.0f;
        auto x = pbtest::sine (1000.0, 2.0, sr, 0.25f);
        run (dsp, x, s);
        r.check (pbtest::near (pbtest::peakDb (x, (int) sr), -12.04f + 6.0f, 0.1f), "Output +6 dB (" + pbtest::fmt (pbtest::peakDb (x, (int) sr), 2) + " dB)");

        // Ziel und Stärke springen mitten im Sinus: keine Knackser
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings t;
        t.amount = 0.0f; t.speed = 1.0f;
        auto y = pbtest::sine (440.0, 6.0, sr, 0.3f);
        const int half = (int) (3.0 * sr);
        pbtest::Buffer first (y.getArrayOfWritePointers(), 2, 0, half), second (y.getArrayOfWritePointers(), 2, half, y.getNumSamples() - half);
        run (dsp, first, t);
        t.amount = 1.0f; t.target = 9; t.mode = StabilizerDsp::modeShape;
        run (dsp, second, t);
        const float limit = 2.0f * (float) (MathConstants<double>::twoPi * 440.0 / sr) * 0.3f * 4.0f;   // höchstens +12 dB Steigung
        r.check (pbtest::maxStep (y) < limit, "Reglersprung: kein Knackser (größter Schritt " + pbtest::fmt (pbtest::maxStep (y), 4) + ")");
    }

    //--- eigene Zielkurve: Lernen und Referenz ---------------------------------------------
    {
        // Referenz aus weißem Rauschen: +3 dB/Oktave gegenüber rosa
        std::array<float, StabilizerDsp::numBands> curve {};
        auto white = pbtest::noise (6.0, sr, 0.3f);
        const bool ok = StabilizerDsp::analyseReference (white, sr, curve);
        float at125 = 0, at8k = 0;
        for (int b = 0; b < StabilizerDsp::numBands; ++b)
        {
            if (std::abs (std::log2 (StabilizerDsp::bandCentreHz (b) / 125.0f)) < 0.13f) at125 = curve[(size_t) b];
            if (std::abs (std::log2 (StabilizerDsp::bandCentreHz (b) / 8000.0f)) < 0.13f) at8k = curve[(size_t) b];
        }
        r.check (ok && pbtest::near (at8k - at125, 18.0f, 2.5f), "Referenz (weißes Rauschen): 125 Hz -> 8 kHz +" + pbtest::fmt (at8k - at125, 1) + " dB (soll 18)");
        auto silent = pbtest::silence (5.0, sr);
        r.check (! StabilizerDsp::analyseReference (silent, sr, curve), "Referenz aus Stille wird abgelehnt");

        // Lernen aus rosa Rauschen -> flache Kurve; danach mit der eigenen Kurve auf weißes Rauschen
        dsp.prepare (sr, 512, 2);
        StabilizerDsp::Settings s;
        s.amount = 0.0f;
        dsp.meter.learn.store (1);
        auto p = pink (5.0, sr, 0.5f);
        run (dsp, p, s);
        std::array<float, StabilizerDsp::numBands> learned {};
        const bool got = dsp.getLearnedCurve (learned);
        float spread = 0.0f;
        for (int b = 0; b < StabilizerDsp::numBands; ++b)
            if (StabilizerDsp::bandCentreHz (b) > 50.0f && StabilizerDsp::bandCentreHz (b) < 14000.0f)
                spread = jmax (spread, std::abs (learned[(size_t) b]));
        r.check (got && spread < 2.5f, "Lernen aus rosa Rauschen: Kurve flach (größte Abweichung " + pbtest::fmt (spread, 1) + " dB)");

        dsp.setCustomTarget (learned);
        dsp.meter.learn.store (0);
        s.target = StabilizerDsp::customTarget; s.amount = 1.0f; s.speed = 0.9f;
        auto w = pbtest::noise (6.0, sr, 0.25f);
        run (dsp, w, s);
        r.check (minCorrection (dsp, 5000, 9000, false) < -4.0f, "eigene (gelernte) Zielkurve wirkt wie flach (Höhen " + pbtest::fmt (minCorrection (dsp, 5000, 9000, false), 1) + " dB)");
    }

    //--- Zielkurven ---------------------------------------------------------------------
    {
        bool finite = true, distinct = true;
        for (int t = 0; t < StabilizerDsp::numTargets - 1; ++t)
        {
            float diff = 0.0f;
            for (int b = 0; b < StabilizerDsp::numBands; ++b)
            {
                finite &= std::isfinite (StabilizerDsp::targetDb (t, StabilizerDsp::bandCentreHz (b)));
                if (t > 0)
                    diff = jmax (diff, std::abs (StabilizerDsp::targetDb (t, StabilizerDsp::bandCentreHz (b)) - StabilizerDsp::targetDb (0, StabilizerDsp::bandCentreHz (b))));
            }
            distinct &= t == 0 || diff > 1.5f;
        }
        r.check (finite && distinct, "10 eingebaute Zielkurven, alle endlich und verschieden");

        // Lautheit: rosa Rauschen, jede Zielkurve mit Amount 85 % - kein großer Sprung (Presets liegen darunter)
        float worst = 0.0f;
        for (int t = 0; t < StabilizerDsp::numTargets - 1; ++t)
            for (int mode : { 0, 1 })
            {
                StabilizerDsp d;
                d.prepare (sr, 512, 2);
                StabilizerDsp::Settings s;
                s.target = t; s.mode = mode; s.amount = 0.85f; s.speed = 0.7f;
                auto in = pink (5.0, sr, 0.4f, 20 + t);
                auto x = in;
                run (d, x, s);
                const float change = pbtest::rmsDb (x, (int) (3.0 * sr) + d.getLatency(), (int) sr) - pbtest::rmsDb (in, (int) (3.0 * sr), (int) sr);
                worst = std::abs (change) > std::abs (worst) ? change : worst;
            }
        r.check (std::abs (worst) < 6.0f, "rosa Rauschen, alle Zielkurven und Modi bei 85 %: Pegeländerung höchstens " + pbtest::fmt (worst, 1) + " dB");
    }

    return r.finish();
}
