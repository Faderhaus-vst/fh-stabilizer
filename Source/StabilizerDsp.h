#pragma once

#include "StftEngine.h"
#include <atomic>

/** DSP von FH Stabilizer - ohne JUCE-Processor, damit der Test ihn direkt messen kann.

    Adaptiver EQ: misst laufend die Klangbalance (Langzeit-Spektrum in 40 Bändern, 25 Hz bis 18 kHz, je ~1/4 Oktave)
    und zieht sie Richtung einer Zielkurve.
      - Bänder: dreieckige Gewichte auf der log2-Skala (keine Crossover), je Band so kalibriert, dass rosa Rauschen
        überall gleich misst. Zielkurven sind daher "relativ zu rosa" angegeben (0 dB überall = rosa).
      - Ziel: Genre-Kurven, flach (rosa) oder eigene Kurve (aus dem laufenden Signal gelernt oder aus einer
        Referenzdatei). Die Zielkurve wird per gewichtetem Mittel auf den gemessenen Pegel geschoben - es zählt nur die Form.
      - Shape: hebt und senkt; Cut: senkt nur, was über dem Ziel liegt, und misst schneller.
      - Speed: Zeitkonstante der Messung (8 s bis 0,2 s). Smoothing: Glättung der Korrektur über die Frequenz.
        Sensitivity: wie weit unter dem lautesten Band noch korrigiert wird (leise Bereiche = Rauschen bleiben in Ruhe).
      - Tame Transients: Transienten (im Zeitbereich erkannt, mit 5 ms Vorlauf) laufen unbearbeitet durch, und sie
        zählen weniger für die Messung.
      - Low/Mid/High Amount mit zwei ziehbaren Trennfrequenzen (weiche Übergänge, nur für die Stärke der Korrektur).
    Die Korrektur ist eine reelle Verstärkung je Bin (linearphasig), höchstens ±12 dB. Amount 0 = bitgenau neutral
    (verzögert). Latenz = FFT-Größe: 4096 bis 50 kHz, 8192 bis 100 kHz, 16384 darüber. */
class StabilizerDsp
{
public:
    static constexpr int numBands = 40;
    static constexpr float lowestHz = 25.0f, highestHz = 18000.0f;
    static constexpr float maxCorrectionDb = 12.0f;
    static constexpr int overlap = 4;
    static constexpr int numTargets = 11;
    static constexpr int customTarget = 10;

    enum Mode { modeShape = 0, modeCut = 1 };

    struct Settings
    {
        int target = 0;                 // Index in die Zielkurven, 10 = eigene
        int mode = modeShape;
        float amount = 0.5f;            // 0..1
        float speed = 0.5f;             // 0..1 (schneller)
        float smoothing = 0.5f;         // 0..1
        float sensitivity = 0.5f;       // 0..1
        float transients = 0.0f;        // 0..1
        float lowAmount = 1.0f, midAmount = 1.0f, highAmount = 1.0f;
        float lowSplitHz = 200.0f, highSplitHz = 4000.0f;
        bool delta = false;
        float outputDb = 0.0f;
    };

    /** Für die Anzeige (Audio-Thread schreibt, Editor liest). Alle Kurven in dB, auf das Ziel ausgerichtet. */
    struct Meter
    {
        Meter();
        std::array<std::atomic<float>, numBands> measured, target, correction, live;
        std::atomic<bool> valid { false };      // es gibt schon eine Messung
        std::atomic<float> transient { 0.0f };  // 0..1, gerade erkannte Transiente
        std::atomic<unsigned> frames { 0 };

        // Lernen aus dem laufenden Signal: 0 aus, 1 angefordert, 2 läuft. Mittel je Band in learned.
        std::atomic<int> learn { 0 };
        std::atomic<int> learnFrames { 0 };
        std::array<std::atomic<float>, numBands> learned;
    };

    StabilizerDsp();

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();
    void process (juce::AudioBuffer<float>&, const Settings&);

    int getLatency() const noexcept { return engine.fftSize; }
    static int fftSizeFor (double sampleRate);
    float learnSecondsPerFrame() const noexcept { return engine.frameSeconds(); }

    //--- Geometrie und Zielkurven, gemeinsam mit Anzeige und Prozessor ------------------
    static float bandCentreHz (int band);
    static float targetDb (int target, float hz);           // eingebaute Kurve (nicht 10)
    float currentTargetDb (int target, int band) const;     // inkl. eigener Kurve
    static void splitWeights (float hz, float lowSplitHz, float highSplitHz, float& low, float& mid, float& high);

    /** Mittleres Spektrum einer Referenz (je Band, kalibriert, Mittel 0). false = zu kurz/zu leise. */
    static bool analyseReference (const juce::AudioBuffer<float>& audio, double sampleRate, std::array<float, numBands>& out);

    /** Eigene Zielkurve (Mittel 0). Wird vom Prozessor gesetzt (gelernt, Referenz, gespeicherter Zustand). */
    void setCustomTarget (const std::array<float, numBands>& curve);
    void clearCustomTarget() noexcept { customValid.store (false); }
    bool hasCustomTarget() const noexcept { return customValid.load(); }
    std::array<float, numBands> getCustomTarget() const;

    /** Ergebnis des Lernens (Mittel 0); false, wenn noch zu wenig gemessen wurde (< 2 s). */
    bool getLearnedCurve (std::array<float, numBands>& out) const;

    Meter meter;

private:
    void processFrame (const Settings&);
    static void calibrate (const BandLayout&, const std::vector<float>& binHz, std::array<float, numBands>& calibDb);
    static void makeLayout (BandLayout&, const std::vector<float>& binHz);
    static void removeMean (std::array<float, numBands>&);

    StftEngine engine;
    BandLayout layout;
    std::array<float, numBands> calibDb {}, bandPower {}, level {}, smoothed {}, correction {}, raw {}, work {};
    bool initialised = false;
    float frameTransient = 0.0f;

    // Transienten im Zeitbereich (Vorlauf 5 ms): schnelle/langsame Hüllkurve, Verzögerung bis zum Ausgang
    float fastEnv = 0.0f, slowEnv = 0.0f, transEnv = 0.0f;
    std::vector<float> transDelay, scale;
    int transPos = 0;
    float aFastUp = 0, aFastDown = 0, aSlowUp = 0, aSlowDown = 0, aHoldUp = 0, aHoldDown = 0;
    juce::SmoothedValue<float> tameSmooth { 0.0f }, outGain { 1.0f };

    // Lernen
    std::array<double, numBands> learnSum {};
    int learnCount = 0;

    std::array<std::atomic<float>, numBands> custom;
    std::atomic<bool> customValid { false };
};
