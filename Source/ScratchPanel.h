#pragma once
#include "Common.h"

// The turntable for Scratch pads (shown on the Pads tab in place of the envelope).
// Drag the record round to scratch, hold Cut to chop the sound, and teach a knob, strip, jog wheel,
// fader or pad to do the same from a controller.
class ScratchPanel : public juce::Component, private juce::Timer
{
public:
    explicit ScratchPanel (EditorContext&);
    ~ScratchPanel() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void visibilityChanged() override;
    void refresh();                                  // controls changed (taught / forgotten)
    static juce::String describePlatter (int code);
    // A record on its platter, turned to `angle`, with an arc round the edge showing `progress` (0..1).
    static void drawRecord (juce::Graphics&, juce::Rectangle<float> area, float angle, juce::Colour label, float progress);
    static juce::String describeCut (int code);
    static juce::String describeSearch (int code);
    // The controller menu (record, Cut, search knob): from the Scratch panel and the Decks tab. `after` runs once it's done.
    static void showControllerMenu (EditorContext&, juce::Component& target, std::function<void()> after);

    // Cut: held = muted. A component rather than a TextButton so it acts on press and release.
    struct CutButton : public juce::Component, public juce::SettableTooltipClient
    {
        explicit CutButton (PadRomplerProcessor& p) : proc (p) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override { proc.scratchCutButton = true; repaint(); }
        void mouseUp (const juce::MouseEvent&) override { proc.scratchCutButton = false; repaint(); }
        PadRomplerProcessor& proc;
    };

private:
    void timerCallback() override;
    void showControlsMenu();
    juce::Rectangle<float> platterArea() const;

    EditorContext& ctx;
    PadRomplerProcessor& proc;
    CutButton cutButton { proc };
    juce::TextButton controlsButton { "Controller..." };
    juce::Label help, mapped;
    double lastAngle = 0.0;
    bool dragging = false;
    float shownAngle = 0.0f, shownProgress = 0.0f, shownCut = 1.0f;
    bool shownLive = false;
};
