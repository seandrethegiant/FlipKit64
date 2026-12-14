#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// A tab of FlipKit64 in its own window (another monitor, say). The page itself moves into the window
// and back, so everything on it stays live; the editor owns both.
class PopOutWindow : public juce::DocumentWindow,
                     public juce::DragAndDropContainer          // drags that start on the page (slices onto pads...)
{
public:
    struct Host
    {
        virtual ~Host() = default;
        virtual void popOutClosed (int tab) = 0;                // the close button: dock it again
        virtual void popOutActivated (int tab) = 0;             // used last: the TempoPAD follows it
        virtual bool popOutKey (const juce::KeyPress&) = 0;     // shortcuts the main window handles (Space...)
    };

    PopOutWindow (Host& h, int tabIndex, const juce::String& name, juce::Colour background)
        : DocumentWindow ("FlipKit64 - " + name, background, DocumentWindow::allButtons, true),
          host (h), tab (tabIndex)
    {
        setUsingNativeTitleBar (true);
        setResizable (true, false);
        setResizeLimits (760, 520, 16384, 16384);
        setWantsKeyboardFocus (true);
    }

    const int tab;

    void closeButtonPressed() override { host.popOutClosed (tab); }
    void activeWindowStatusChanged() override
    {
        DocumentWindow::activeWindowStatusChanged();
        if (isActiveWindow()) host.popOutActivated (tab);
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress (juce::KeyPress::F11Key)) { setFullScreen (! isFullScreen()); return true; }
        if (k == juce::KeyPress::escapeKey && isFullScreen()) { setFullScreen (false); return true; }
        return host.popOutKey (k) || DocumentWindow::keyPressed (k);
    }

    // Somewhere sensible to open: the saved place if it's still on a screen, else a monitor nothing of
    // FlipKit64's is on yet (else next to the main window).
    static juce::Rectangle<int> placeFor (juce::Rectangle<int> wanted, const juce::Array<juce::Rectangle<int>>& taken,
                                          juce::Rectangle<int> mainWindow)
    {
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        if (! wanted.isEmpty())
            for (auto& d : displays.displays)
                if (d.userArea.intersects (wanted) && d.userArea.getIntersection (wanted).getWidth() >= 120
                    && d.userArea.getIntersection (wanted).getHeight() >= 80)
                    return wanted;                              // still visible on a monitor: keep it
        const juce::Point<int> mainCentre = mainWindow.getCentre();
        for (auto& d : displays.displays)
        {
            bool used = d.userArea.contains (mainCentre);
            for (auto& t : taken) used = used || d.userArea.contains (t.getCentre());
            if (! used)
            {
                const auto a = d.userArea;
                return a.withSizeKeepingCentre (juce::jmin (a.getWidth() - 40, 1400), juce::jmin (a.getHeight() - 40, 900));
            }
        }
        auto main = displays.getDisplayForRect (mainWindow);
        const auto a = main != nullptr ? main->userArea : mainWindow;
        return juce::Rectangle<int> (juce::jmin (a.getWidth() - 40, 1280), juce::jmin (a.getHeight() - 40, 800))
                   .withCentre (a.getCentre()).translated (40 * (taken.size() + 1), 40 * (taken.size() + 1))
                   .constrainedWithin (a);
    }

private:
    Host& host;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PopOutWindow)
};

// What the main window shows in place of a tab that's in its own window.
class PoppedOutNote : public juce::Component
{
public:
    PoppedOutNote()
    {
        addAndMakeVisible (showButton);
        addAndMakeVisible (backButton);
    }
    void setTabName (const juce::String& n) { name = n; repaint(); }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (findColour (juce::ComboBox::backgroundColourId).withAlpha (0.6f));
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (findColour (juce::ComboBox::textColourId));
        g.setFont (juce::Font (18.0f, juce::Font::bold));
        g.drawText (name + " is open in its own window", getLocalBounds().withSizeKeepingCentre (getWidth(), 30).translated (0, -40),
                    juce::Justification::centred);
        g.setFont (juce::Font (13.0f));
        g.setColour (findColour (juce::ComboBox::textColourId).withAlpha (0.7f));
        g.drawText ("Close that window, or press Bring it back, to have it here again.",
                    getLocalBounds().withSizeKeepingCentre (getWidth(), 20).translated (0, -10), juce::Justification::centred);
    }
    void resized() override
    {
        auto row = getLocalBounds().withSizeKeepingCentre (300, 30).translated (0, 30);
        showButton.setBounds (row.removeFromLeft (140));
        row.removeFromLeft (20);
        backButton.setBounds (row);
    }
    juce::TextButton showButton { "Show it" }, backButton { "Bring it back" };
private:
    juce::String name;
};
