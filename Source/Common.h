#pragma once
#include "PluginProcessor.h"
#include "Theme.h"

namespace UI
{
    // The palette (bg, panel, accent, zone colours...) lives in Theme.h and follows the chosen theme.

    inline juce::Colour padHue (int pad)
    {
        const bool leftHalf = (pad % PadLayout::cols) < 4;
        const bool topHalf  = (pad / PadLayout::cols) < 4;
        return leftHalf ? (topHalf ? zonePurple : zoneCyan) : (topHalf ? zoneBlue : zoneYellow);
    }

    inline void styleButton (juce::TextButton& b)
    {
        b.setColour (juce::TextButton::buttonColourId, panel.brighter (0.08f));
        b.setColour (juce::TextButton::buttonOnColourId, accent.darker (0.2f));
        b.setColour (juce::TextButton::textColourOffId, text);
        b.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    }

    inline void styleLabel (juce::Label& l, float size = 12.0f, juce::Colour c = muted)
    {
        l.setFont (juce::Font (size));
        l.setColour (juce::Label::textColourId, c);
    }

    // Pads in "MPC order": ascending note number (bottom-left pad first, as the TempoPAD sends them).
    inline std::vector<int> padsByNote()
    {
        std::vector<int> v;
        for (int i = 0; i < PadLayout::numPads; ++i) v.push_back (i);
        std::sort (v.begin(), v.end(), [] (int a, int b) { return PadLayout::noteForPad (a) < PadLayout::noteForPad (b); });
        return v;
    }
}

// What the pages need from the main editor.
struct EditorContext
{
    virtual ~EditorContext() = default;
    virtual PadRomplerProcessor& getProc() = 0;
    virtual int getSelectedPad() const = 0;
    virtual void selectPad (int index) = 0;
    virtual juce::Array<juce::File> browserSelection() const = 0;
    virtual juce::Array<juce::File> browserItems() const { return browserSelection(); }   // files and folders
    virtual void dropFiles (int padIndex, const juce::Array<juce::File>& files) = 0;
    virtual void openInSampler (const juce::File& file) = 0;
    virtual void tempoPadModesChanged (bool) {}
    virtual void clearAllRequested() {}
    virtual void padLightsChanged (bool) {}
    virtual void stopAllRequested() { getProc().stopAllSounds(); }
    virtual void splitStemsRequested (const SamplePtr&) {}      // "Split stems..." on a loaded sample (needs FLIPKIT_STEMS)
    // Split a sample into stems, then hand over the six files (drums, bass, other, vocals, guitar, piano).
    // Returns false when this build can't split stems.
    virtual bool splitStemsThen (const SamplePtr&, std::function<void (const juce::Array<juce::File>&)>) { return false; }
    virtual void songToKitRequested (const SamplePtr&) {}      // "Song to kit...": a whole song -> a kit of stem bars and drum hits
    virtual void easyLayoutChanged (int) {}
    virtual void transportButtonsChanged() {}
    virtual void velocityModeChanged (int) {}
    virtual void learnPadNotes (int /*firstPad*/, bool /*inOrder*/) {}   // MIDI learn: teach pad notes from any controller
    virtual void padNotesChanged() {}                 // pad notes changed (reset or taught): save them
    virtual void learnScratchControl (int /*PadRomplerProcessor::ScratchLearn*/, int /*set: 0 = the deck you click, 1 = A, 2 = B*/ = 0) {}   // teach the platter or Cut
    virtual void scratchControlsChanged() {}          // platter / Cut / sensitivity changed: save them
    virtual void midiLogChanged (bool) {}             // troubleshooting log on/off
    virtual juce::File midiLogFile() const { return {}; }       // a TempoPAD button was taught: save it
    // With tabs in their own windows, several pages are on screen at once: the TempoPAD's pads belong to
    // the one used last (0 pads, 1 sampler, 2 sequencer, 3 decks).
    virtual bool pageHasPads (int /*tab*/) const { return true; }
    static constexpr const char* dragId = "PadRomplerFiles";
};

// Small labelled rotary knob.
class Knob : public juce::Component
{
public:
    Knob (const juce::String& name)
    {
        label.setText (name, juce::dontSendNotification);
        UI::styleLabel (label, 11.0f, UI::text.withAlpha (0.75f));
        label.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (label);
        slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 16);
        slider.setColour (juce::Slider::rotarySliderFillColourId, UI::accent);
        slider.setColour (juce::Slider::rotarySliderOutlineColourId, UI::line);
        slider.setColour (juce::Slider::thumbColourId, UI::text);
        slider.setColour (juce::Slider::textBoxTextColourId, UI::text);
        slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible (slider);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        label.setBounds (r.removeFromTop (15));
        slider.setBounds (r);
    }
    juce::Label label;
    juce::Slider slider;
};
