#pragma once

// FH Stabilizer im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH Stabilizer",
// mockups/quelle/Stabilizer.dc.html (Maße in Design-Pixeln des Inhalts 960 x 520).
//
//   Kopf        Target (Dropdown), Mode Shape/Cut als Pillen, LEARN, LOAD REFERENCE …, Legende
//   oben        gemessene Balance (Linie), Ziel (gestrichelt), Jetzt (dünn), Abweichung als Fläche, ±12 dB
//   darunter    wirkende Korrektur ±6 dB mit drei Zonen (Low, Mid, High): Stärke als Chips (senkrecht ziehen),
//               zwei Trennfrequenzen als ziehbare Linien mit Chips
//   Konsole     Amount als Ring, Speed, Sensitivity, Transients, Low, Mid, High, Output, Smoothing als Bogen, DELTA
//   Fuß         Abweichung vom Ziel, Ziel, Lern-/Referenzstatus

#include "FhPro.h"
#include "StabilizerDsp.h"
#include <functional>

namespace stabilizer
{
    /** Was der Editor vom Processor braucht (Lernen, Referenz, Status). */
    struct Host
    {
        virtual ~Host() = default;
        virtual void finishLearning() = 0;                 // gelernte Kurve übernehmen (oder Status "zu kurz")
        virtual void chooseReference() = 0;                // Dateiauswahl, Analyse im Hintergrund
        virtual juce::String statusText() const = 0;       // Referenzname / Fortschritt / Fehler
    };
}

namespace stui
{
    namespace pro = pb::pro;
    constexpr int bands = StabilizerDsp::numBands;

    inline float X (float hz)    { return 44.0f + std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f) * 870.0f; }
    inline float F (float x)     { return 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, (x - 44.0f) / 870.0f)); }
    inline float Y (float db)    { return 124.0f - juce::jlimit (-13.0f, 13.0f, db) * 6.2f; }
    inline float CY (float db)   { return 286.0f - juce::jlimit (-6.5f, 6.5f, db) * 9.0f; }

    //==============================================================================
    /** Kopfzeile des Inhalts: Knopf "LOAD REFERENCE …" bzw. Schild "LEARN". */
    class HeadButton : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        HeadButton (const juce::String& key, bool tag) : textKey (key), isTag (tag)
        {
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        std::function<void()> onClick;
        bool on = false;

        int preferredWidth() const
        {
            return (int) std::ceil ((isTag ? 10.0f + 12.0f : 12.0f) + pro::textWidth (font(), pro::upper (pb::tr (textKey))) + (isTag ? 10.0f : 12.0f) + 2.0f);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            const float r = b.getHeight() * 0.5f;
            if (isTag)
            {
                if (on)
                {
                    g.setColour (look.A (look.dark ? 0.16f : 0.12f));
                    g.fillRoundedRectangle (b, r);
                }
                else if (isMouseOver())
                {
                    g.setColour (T.ctrl);
                    g.fillRoundedRectangle (b, r);
                }
                g.setColour (on ? acc : T.line2);
                g.drawRoundedRectangle (b, r, 1.0f);
                const auto dot = juce::Rectangle<float> (10.5f, b.getCentreY() - 3.0f, 6.0f, 6.0f);
                if (on)
                {
                    g.setColour (acc.withAlpha (0.45f));
                    g.fillEllipse (dot.expanded (2.0f));
                    g.setColour (acc);
                    g.fillEllipse (dot);
                }
                else
                {
                    g.setColour (T.faint);
                    g.drawEllipse (dot.reduced (0.75f), 1.5f);
                }
                pro::drawText (g, pro::upper (pb::tr (textKey)), b.withTrimmedLeft (22.0f).withTrimmedRight (9.0f), font(),
                               on ? (look.dark ? acc : T.text) : T.muted, juce::Justification::centredLeft);
            }
            else
            {
                g.setColour (isMouseOver() ? T.ctrlHi : T.ctrl);
                g.fillRoundedRectangle (b, r);
                g.setColour (T.line2);
                g.drawRoundedRectangle (b, r, 1.0f);
                pro::drawText (g, pro::upper (pb::tr (textKey)), b, font(), T.muted);
            }
        }

        void mouseEnter (const juce::MouseEvent&) override  { repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { repaint(); }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mouseWasClicked() && onClick)
                onClick();
        }

    private:
        juce::Font font() const   { return pro::font (10.0f, pro::Weight::bold, isTag ? 0.14f : 0.12f); }
        juce::String textKey;
        bool isTag;
    };

    //==============================================================================
    /** Anzeige 0..960 x 360: Balance, Korrektur mit Zonen und Trennfrequenzen, Legende, Beschriftung "MODE". */
    class Display : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        Display (juce::AudioProcessorValueTreeState& p, StabilizerDsp::Meter& m)
            : meter (m), lowSplit (p, "lowSplit"), highSplit (p, "highSplit"),
              low (p, "lowAmount"), mid (p, "midAmount"), high (p, "highAmount")
        {
            live.fill (-200.0f);
        }

        std::array<float, bands> measured {}, target {}, correction {}, live {};
        bool valid = false;
        float modeCaptionX = 0.0f;

        /** 30 Hz: neue Messrahmen übernehmen (immediate: sofort, ohne Glättung). */
        void pull (bool immediate)
        {
            const unsigned frames = meter.frames.load();
            if (! immediate && frames == lastFrames)
                return;
            lastFrames = frames;
            const float k = immediate ? 1.0f : 0.5f;
            for (int b = 0; b < bands; ++b)
            {
                const auto follow = [k] (float& shown, float v) { shown += (v - shown) * k; };
                follow (target[(size_t) b], meter.target[(size_t) b].load());
                follow (measured[(size_t) b], meter.measured[(size_t) b].load());
                follow (correction[(size_t) b], meter.correction[(size_t) b].load());
                const float lv = meter.live[(size_t) b].load();
                live[(size_t) b] = lv < -150.0f || live[(size_t) b] < -150.0f ? lv : live[(size_t) b] + (lv - live[(size_t) b]) * 0.35f;
            }
            valid = meter.valid.load();
        }

        /** Mittlere Abweichung Ist gegen Ziel (dB), negativ = noch keine Messung. */
        float deviation() const
        {
            if (! valid)
                return -1.0f;
            float sum = 0.0f;
            for (int b = 0; b < bands; ++b)
                sum += std::abs (measured[(size_t) b] - target[(size_t) b]);
            return sum / (float) bands;
        }

        bool hitTest (int, int y) override   { return y >= 30 && y < 360; }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const auto lineC = look.lineColour();
            const auto sf = pro::font (10.0f, pro::Weight::semiBold, 0.0f, true);

            pro::drawText (g, pro::upper (pb::tr ("param.mode")), { modeCaptionX, 6.0f, 80.0f, 26.0f },
                           pro::font (10.5f, pro::Weight::bold, 0.13f), T.muted, juce::Justification::centredLeft);
            paintLegend (g, look);

            // Zonen im Korrekturfeld
            const float ls = lowSplit.plain(), hs = juce::jmax (highSplit.plain(), ls * 2.0f);
            const float edges[] = { 20.0f, ls, hs, 20000.0f };
            pro::ParamRef* amounts[] = { &low, &mid, &high };
            for (int i = 0; i < 3; ++i)
            {
                g.setColour (acc.withAlpha (amounts[i]->value01() * (look.dark ? 0.10f : 0.08f)));
                g.fillRect (juce::Rectangle<float> (X (edges[i]), 222.0f, X (edges[i + 1]) - X (edges[i]), 128.0f));
            }

            // Raster
            for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
            {
                g.setColour (T.grid);
                g.fillRect (juce::Rectangle<float> (X (hz) - 0.5f, 44.0f, 1.0f, 306.0f));
                const juce::String l = hz >= 1000.0f ? juce::String (juce::roundToInt (hz / 1000.0f)) + "k" : juce::String (juce::roundToInt (hz));
                pro::drawText (g, l, { X (hz) + 3.0f, 348.0f, 40.0f, pro::lineHeight (10.0f) }, sf, T.faint, juce::Justification::centredLeft);
            }
            const auto scale = [&] (float y, float d)
            {
                g.setColour (d == 0.0f ? T.grid2 : T.grid);
                g.fillRect (juce::Rectangle<float> (44.0f, y - 0.5f, 870.0f, 1.0f));
                const juce::String l = d == 0.0f ? juce::String ("0") : (d > 0.0f ? "+" : pro::fmt::realMinus ("-")) + juce::String ((int) std::abs (d));
                pro::drawText (g, l, { 0.0f, y - 7.0f, 38.0f, pro::lineHeight (10.0f) }, sf, T.faint, juce::Justification::centredRight);
            };
            for (float d : { 12.0f, 6.0f, 0.0f, -6.0f, -12.0f })  scale (Y (d), d);
            for (float d : { 6.0f, 0.0f, -6.0f })                  scale (CY (d), d);
            g.setColour (T.line2);
            g.fillRect (juce::Rectangle<float> (14.0f, 215.5f, 932.0f, 1.0f));
            pro::drawText (g, pro::upper (pb::tr ("label.correction")), { 52.0f, 226.0f, 300.0f, pro::lineHeight (9.5f) },
                           pro::font (9.5f, pro::Weight::bold, 0.14f), T.muted, juce::Justification::centredLeft);

            // Balance: Ziel und Ist um das Mittel des Ziels
            float mean = 0.0f;
            for (float v : target) mean += v;
            mean /= (float) bands;
            const auto curve = [&] (const std::array<float, bands>& v, float offset, bool correctionLane)
            {
                juce::Path p;
                for (int b = 0; b < bands; ++b)
                {
                    const float x = X (StabilizerDsp::bandCentreHz (b));
                    const float y = correctionLane ? CY (v[(size_t) b]) : Y (v[(size_t) b] - offset);
                    if (b == 0) p.startNewSubPath (44.0f, y);
                    p.lineTo (x, y);
                }
                p.lineTo (914.0f, correctionLane ? CY (v[(size_t) bands - 1]) : Y (v[(size_t) bands - 1] - offset));
                return p.createPathWithRoundedCorners (24.0f);
            };
            {
                juce::Graphics::ScopedSaveState s (g);
                g.reduceClipRegion (juce::Rectangle<int> (44, 40, 870, 172));
                const auto tgt = curve (target, mean, false);
                if (valid)
                {
                    const auto meas = curve (measured, mean, false);
                    juce::Path dev (meas);
                    {
                        for (int b = bands - 1; b >= 0; --b)
                        {
                            const float x = X (StabilizerDsp::bandCentreHz (b)), y = Y (target[(size_t) b] - mean);
                            if (b == bands - 1) dev.lineTo (914.0f, Y (target[(size_t) b] - mean));
                            dev.lineTo (x, y);
                        }
                        dev.lineTo (44.0f, Y (target[0] - mean));
                        dev.closeSubPath();
                    }
                    g.setColour (acc.withAlpha (look.dark ? 0.16f : 0.12f));
                    g.fillPath (dev);
                    bool any = false;
                    for (float v : live) any |= v > -150.0f;
                    if (any)
                    {
                        g.setColour (look.dark ? juce::Colour (220, 224, 230).withAlpha (0.35f) : juce::Colour (40, 44, 50).withAlpha (0.3f));
                        g.strokePath (curve (live, mean, false), juce::PathStrokeType (1.0f));
                    }
                    juce::Path dashed;
                    const float dash[] = { 6.0f, 5.0f };
                    juce::PathStrokeType (1.6f).createDashedStroke (dashed, tgt, dash, 2);
                    g.setColour (T.text.withAlpha (0.75f));
                    g.fillPath (dashed);
                    pro::strokeGlow (g, meas, acc, 0.0f, 7.0f, 0.16f);
                    g.setColour (lineC);
                    g.strokePath (meas, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                }
                else
                {
                    juce::Path dashed;
                    const float dash[] = { 6.0f, 5.0f };
                    juce::PathStrokeType (1.6f).createDashedStroke (dashed, tgt, dash, 2);
                    g.setColour (T.text.withAlpha (0.75f));
                    g.fillPath (dashed);
                }
            }

            // Korrektur
            {
                juce::Graphics::ScopedSaveState s (g);
                g.reduceClipRegion (juce::Rectangle<int> (44, 222, 870, 128));
                const auto line = curve (correction, 0.0f, true);
                juce::Path fill (line);
                fill.lineTo (914.0f, CY (0.0f));
                fill.lineTo (44.0f, CY (0.0f));
                fill.closeSubPath();
                g.setColour (acc.withAlpha (0.22f));
                g.fillPath (fill);
                g.setColour (lineC);
                g.strokePath (line, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

            // Trennfrequenzen
            for (int i = 0; i < 2; ++i)
            {
                const float x = X (i == 0 ? ls : hs);
                juce::Path line, dashed;
                line.startNewSubPath (x, 44.0f);
                line.lineTo (x, 350.0f);
                const float dash[] = { 4.0f, 4.0f };
                juce::PathStrokeType (hot == split0 + i || drag == split0 + i ? 1.8f : 1.2f).createDashedStroke (dashed, line, dash, 2);
                g.setColour (acc);
                g.fillPath (dashed);
                const auto r = splitChip (i);
                g.setColour (look.dark ? juce::Colour (0xff16181b) : juce::Colours::white);
                g.fillRoundedRectangle (r, 9.0f);
                g.setColour (acc);
                g.drawRoundedRectangle (r.reduced (0.5f), 8.5f, hot == split0 + i || drag == split0 + i ? 1.6f : 1.0f);
                pro::drawText (g, splitText (i), r, pro::font (10.0f, pro::Weight::bold, 0.0f, true), T.text);
            }

            // Zonen-Chips
            const char* keys[] = { "label.low", "label.mid", "label.high" };
            for (int i = 0; i < 3; ++i)
            {
                const auto r = zoneChip (i);
                if (r.isEmpty())
                    continue;
                const bool isHot = hot == zone0 + i || drag == zone0 + i;
                g.setColour (look.dark ? juce::Colour (22, 24, 27).withAlpha (0.85f) : juce::Colours::white.withAlpha (0.9f));
                g.fillRoundedRectangle (r, 12.0f);
                g.setColour (look.A (isHot ? 0.9f : 0.5f));
                g.drawRoundedRectangle (r.reduced (0.5f), 11.5f, 1.0f);
                const auto bar = juce::Rectangle<float> (r.getX() + 10.0f, r.getCentreY() - 8.0f, 5.0f, 16.0f);
                g.setColour (T.track);
                g.fillRoundedRectangle (bar, 2.5f);
                const float p = amounts[i]->value01();
                if (p > 0.01f)
                {
                    g.setColour (acc);
                    g.fillRoundedRectangle (bar.withTrimmedTop (bar.getHeight() * (1.0f - p)), 2.5f);
                }
                const auto [l, v] = zoneTexts (i, keys[i]);
                const float lw = pro::textWidth (zoneFont(), l);
                pro::drawText (g, l, { bar.getRight() + 7.0f, r.getY(), lw + 1.0f, r.getHeight() }, zoneFont(), T.muted, juce::Justification::centredLeft);
                pro::drawText (g, v, { bar.getRight() + 7.0f + lw + 6.0f, r.getY(), pro::textWidth (zoneValueFont(), v) + 1.0f, r.getHeight() },
                               zoneValueFont(), drag == zone0 + i ? look.accText() : T.text, juce::Justification::centredLeft);
            }
        }

        //--- Maus ------------------------------------------------------------------------------
        void mouseMove (const juce::MouseEvent& e) override
        {
            const int h = hitAt (e.position);
            if (h != hot)
            {
                hot = h;
                repaint();
            }
            setMouseCursor (h >= zone0 ? juce::MouseCursor::UpDownResizeCursor
                          : h >= split0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        }

        void mouseExit (const juce::MouseEvent&) override   { hot = none; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            drag = hitAt (e.position);
            if (auto* r = refFor (drag))
            {
                startValue = r->value01();
                r->begin();
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            auto* r = refFor (drag);
            if (r == nullptr)
                return;
            if (drag >= zone0)
                r->set01 (startValue + pro::interact::dragDelta ((float) -e.getDistanceFromDragStartY(), 120.0f, e.mods.isShiftDown()));
            else
                r->setPlain (F (e.position.x));   // Linie folgt der Maus (Bereich des Parameters begrenzt)
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (auto* r = refFor (drag))
                r->end();
            drag = none;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (auto* r = refFor (hitAt (e.position)))
                r->reset();
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            const int h = hitAt (e.position);
            if (h >= zone0)
                if (auto* r = refFor (h))
                    r->setOnce01 (r->value01() + pro::interact::wheelDelta (w, e.mods.isShiftDown()));
        }

        juce::String getTooltip() override   { return pb::tr ("tip.well"); }

    private:
        enum { none = -1, split0 = 0, zone0 = 2 };

        static juce::Font zoneFont()      { return pro::font (10.5f, pro::Weight::bold, 0.1f); }
        static juce::Font zoneValueFont() { return pro::font (10.5f, pro::Weight::bold, 0.0f, true); }

        juce::String splitText (int i) const   { return pro::fmt::hz (i == 0 ? lowSplit.plain() : highSplit.plain()); }

        juce::Rectangle<float> splitChip (int i) const
        {
            const float hz = i == 0 ? lowSplit.plain() : juce::jmax (highSplit.plain(), lowSplit.plain() * 2.0f);
            const float w = std::ceil (pro::textWidth (pro::font (10.0f, pro::Weight::bold, 0.0f, true), splitText (i))) + 14.0f + 2.0f;
            return { X (hz) - w * 0.5f, 326.0f, w, 18.0f };
        }

        std::pair<juce::String, juce::String> zoneTexts (int i, const char* key) const
        {
            const pro::ParamRef* a[] = { &low, &mid, &high };
            return { pro::upper (pb::tr (key)), a[i]->text() };
        }

        juce::Rectangle<float> zoneChip (int i) const
        {
            const char* keys[] = { "label.low", "label.mid", "label.high" };
            const float ls = lowSplit.plain(), hs = juce::jmax (highSplit.plain(), ls * 2.0f);
            const float edges[] = { 20.0f, ls, hs, 20000.0f };
            const float x0 = X (edges[i]), x1 = X (edges[i + 1]);
            const auto [l, v] = zoneTexts (i, keys[i]);
            const float w = std::ceil (10.0f + 5.0f + 7.0f + pro::textWidth (zoneFont(), l) + 6.0f + pro::textWidth (zoneValueFont(), v) + 10.0f + 2.0f);
            if (x1 - x0 < w + 8.0f)
                return {};
            return { juce::jlimit (x0 + 4.0f, x1 - 4.0f - w, (x0 + x1) * 0.5f - w * 0.5f), 236.0f, w, 24.0f };
        }

        int hitAt (juce::Point<float> p) const
        {
            for (int i = 0; i < 3; ++i)
                if (zoneChip (i).expanded (2.0f).contains (p))
                    return zone0 + i;
            for (int i = 0; i < 2; ++i)
            {
                const float hz = i == 0 ? lowSplit.plain() : juce::jmax (highSplit.plain(), lowSplit.plain() * 2.0f);
                if (splitChip (i).expanded (2.0f).contains (p) || (std::abs (p.x - X (hz)) < 5.0f && p.y > 44.0f && p.y < 350.0f))
                    return split0 + i;
            }
            return none;
        }

        pro::ParamRef* refFor (int h) const
        {
            pro::ParamRef* list[] = { const_cast<pro::ParamRef*> (&lowSplit), const_cast<pro::ParamRef*> (&highSplit),
                                      const_cast<pro::ParamRef*> (&low), const_cast<pro::ParamRef*> (&mid), const_cast<pro::ParamRef*> (&high) };
            return h >= 0 && h < 5 ? list[h] : nullptr;
        }

        void paintLegend (juce::Graphics& g, const pro::Look& look) const
        {
            const auto& T = look.tokens();
            const auto lf = pro::font (10.0f, pro::Weight::bold, 0.1f);
            const std::pair<const char*, int> items[] = { { "label.live", 2 }, { "label.target", 1 }, { "label.measured", 0 } };
            float right = 946.0f;
            for (auto& [key, kind] : items)
            {
                const auto t = pro::upper (pb::tr (key));
                const float w = pro::textWidth (lf, t);
                right -= w;
                pro::drawText (g, t, { right, 12.0f, w + 1.0f, 14.0f }, lf, T.muted, juce::Justification::centredLeft);
                right -= 6.0f + 14.0f;
                const float cy = 19.0f;
                if (kind == 0)
                {
                    g.setColour (look.lineColour());
                    g.fillRect (juce::Rectangle<float> (right, cy - 1.0f, 14.0f, 2.0f));
                }
                else if (kind == 1)
                {
                    g.setColour (T.text);
                    g.fillRect (juce::Rectangle<float> (right, cy - 1.0f, 5.0f, 2.0f));
                    g.fillRect (juce::Rectangle<float> (right + 8.0f, cy - 1.0f, 5.0f, 2.0f));
                }
                else
                {
                    g.setColour (T.muted);
                    g.fillRect (juce::Rectangle<float> (right, cy - 0.5f, 14.0f, 1.0f));
                }
                right -= 12.0f;
            }
        }

        StabilizerDsp::Meter& meter;
        pro::ParamRef lowSplit, highSplit, low, mid, high;
        unsigned lastFrames = 0;
        int hot = none, drag = none;
        float startValue = 0.0f;
    };

    //==============================================================================
    class Editor : public pro::Editor
    {
    public:
        Editor (pb::Processor& p, StabilizerDsp& d, stabilizer::Host& h)
            : pro::Editor (p, pro::accentFor ("Stabilizer")), dsp (d), host (h), display (p.params, d.meter), targetRef (p.params, "target"),
              target (p.params, "target", "param.target"), mode (p.params, "mode", 22, 10, 11.0f),
              learn ("label.learn", true), reference ("label.reference", false),
              amount (p.params, "amount"),
              speed (p.params, "speed", 58), sensitivity (p.params, "sensitivity", 58), transients (p.params, "transients", 58),
              low (p.params, "lowAmount", 48), mid (p.params, "midAmount", 48), high (p.params, "highAmount", 48),
              output (p.params, "output", 54), smoothing (p.params, "smoothing", 84),
              delta (p.params, "delta", "label.delta")
        {
            auto& c = content();
            c.addAndMakeVisible (display);
            c.addAndMakeVisible (shade);
            for (juce::Component* comp : std::initializer_list<juce::Component*> {
                     &target, &mode, &learn, &reference, &amount, &speed, &sensitivity, &transients, &low, &mid, &high, &output,
                     &smoothing, &delta })
                c.addAndMakeVisible (comp);

            target.setTooltipKey ("tip.target");
            target.setFontSize (12.5f);
            mode.setTooltipKey ("tip.mode");
            learn.setTooltip (pb::tr ("tip.learn"));
            reference.setTooltip (pb::tr ("tip.reference"));
            low.setCaptionKey ("label.low");
            mid.setCaptionKey ("label.mid");
            high.setCaptionKey ("label.high");

            learn.onClick = [this]
            {
                if (dsp.meter.learn.load() == 0)
                    dsp.meter.learn.store (1);
                else
                {
                    dsp.meter.learn.store (0);
                    host.finishLearning();
                }
                learn.on = dsp.meter.learn.load() != 0;
                learn.repaint();
            };
            reference.onClick = [this] { host.chooseReference(); };

            display.pull (true);
            layoutContent();
            tick();
        }

    protected:
        void layoutContent() override
        {
            // Konsole: 160 hoch am unteren Rand des Inhalts (Oberkante 360), Maße aus Stabilizer.dc.html
            constexpr int top = contentH - 160;
            display.setBounds (0, 0, designW, top);
            shade.setBounds (0, top, designW, 160);

            // Kopfzeile des Inhalts: Target | MODE Pillen | LEARN | LOAD REFERENCE …
            int x = 14;
            target.setBounds (x, 6, 186, 26);
            x += 186 + 10;
            display.modeCaptionX = (float) x;
            x += (int) std::ceil (pro::textWidth (pro::font (10.5f, pro::Weight::bold, 0.13f), pro::upper (pb::tr ("param.mode")))) + 10;
            mode.setBounds (x, 8, mode.preferredSize().x, 22);
            x += mode.preferredSize().x + 10;
            learn.setBounds (x, 8, learn.preferredWidth(), 22);
            x += learn.getWidth() + 10;
            reference.setBounds (x, 7, reference.preferredWidth(), 24);

            amount.setTopCentre (84, top + 8);
            const auto kn = [top] (pro::Knob& k, int cx, int sz) { k.setTopCentre (cx, top + 66 - (sz + 12) / 2); };
            kn (speed, 210, 58);
            kn (sensitivity, 320, 58);
            kn (transients, 430, 58);
            kn (low, 560, 48);
            kn (mid, 632, 48);
            kn (high, 704, 48);
            kn (output, 812, 54);
            smoothing.setTopCentre (902, top + 78);
            delta.setTopCentre (902, top + 22);
        }

        void tick() override
        {
            display.pull (false);
            const int state = dsp.meter.learn.load();
            learn.on = state != 0;
            learn.repaint();

            // Fuß: Lernstatus / Referenz / Abweichung und Ziel
            juce::String text;
            if (state == 2)
                text = pb::tr ("label.learning", juce::roundToInt ((float) dsp.meter.learnFrames.load() * dsp.learnSecondsPerFrame()));
            else
                text = host.statusText();
            if (text.isEmpty())
            {
                const float dev = display.deviation();
                juce::StringArray parts;
                if (dev >= 0.0f)
                    parts.add (pb::tr ("label.deviation", pro::fmt::number (dev, 1)));
                parts.add (pb::tr ("label.targetIs", targetRef.text()));
                parts.add (pb::tr ("hint.drag"));
                text = parts.joinIntoString (juce::String::fromUTF8 (" \xc2\xb7 "));
            }
            if (text != footerText)
            {
                footerText = text;
                setHintKey (text);   // Kit kennt nur Schlüssel; unbekannte Schlüssel zeigt tr() unverändert
            }
            display.repaint();
        }

    private:
        StabilizerDsp& dsp;
        stabilizer::Host& host;
        Display display;
        pro::ParamRef targetRef;
        pro::ConsoleShade shade;
        pro::Dropdown target;
        pro::Pills mode;
        HeadButton learn, reference;
        pro::RingKnob amount;
        pro::Knob speed, sensitivity, transients, low, mid, high, output;
        pro::ArcSlider smoothing;
        pro::GlowTag delta;
        juce::String footerText;
    };
}
