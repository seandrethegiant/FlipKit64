#pragma once
#include "Common.h"
#include "SampleSearch.h"
#include "EnvelopeEditor.h"
#include "SamplerPage.h"
#include "SequencerPage.h"
#include "NetBrowser.h"
#include "PreviewStrip.h"
#include "ScratchPanel.h"
#include "DecksPage.h"

class PadsPage;

// One pad in the 8x8 grid.
class PadButton : public juce::Component,
                  public juce::FileDragAndDropTarget,
                  public juce::DragAndDropTarget
{
public:
    PadButton (EditorContext& ctx, int index, int row, int col);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragEnter (const SourceDetails&) override { dragOver = true; repaint(); }
    void itemDragExit (const SourceDetails&) override { dragOver = false; repaint(); }
    void itemDropped (const SourceDetails&) override;

    void flash() { flashLevel = 1.0f; repaint(); }
    void decay();

    const int index, row, col, note;
    bool selected = false;

private:
    EditorContext& ctx;
    bool dragOver = false;
    float flashLevel = 0.0f;
};

// Layer list for the selected pad.
class LayerList : public juce::ListBoxModel
{
public:
    explicit LayerList (EditorContext& e) : ctx (e) {}
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
private:
    EditorContext& ctx;
};

// "Pads" tab: the 8x8 grid plus the selected pad's settings.
class PadsPage : public juce::Component
{
public:
    explicit PadsPage (EditorContext&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshPanel();
    void tick();                      // pad flashes
    void showStatus (const juce::String& message);
    juce::OwnedArray<PadButton> padButtons;

private:
    EditorContext& ctx;
    PadRomplerProcessor& proc;
    uint32_t lastHits[PadLayout::numPads] {};

    juce::Label padTitle, nameLabel, hint, modeLabel, chokeLabel, playLabel;
    juce::ComboBox modeBox, chokeBox, playBox;
    juce::TextButton stopAllButton { "Stop sounds" }, clearAllButton { "Clear all..." };
    Knob level { "Level" }, pan { "Pan" }, tune { "Tune" }, fine { "Fine" },
         start { "Start" }, end { "End" }, cutoff { "Filter" }, reso { "Reso" };
public:
    EnvelopePanel envelope { ctx };
    ScratchPanel scratchPanel { ctx };     // replaces the envelope on Scratch pads
private:
    juce::ToggleButton reverseToggle { "Reverse" }, monoToggle { "Mono" },
                       stretchToggle { "Stretch" }, syncToggle { "Sync" };
    juce::Slider stretchAmt, srcBpm;                 // compact bars: length multiplier, the sample's own tempo
    LayerList layerModel { ctx };
    juce::ListBox layerList { "Layers", &layerModel };
    juce::TextButton upButton { "Up" }, downButton { "Down" }, removeButton { "Remove" }, clearButton { "Clear pad" };
    juce::Rectangle<int> gridArea, panelArea;
    bool refreshing = false;
    juce::String defaultHint;
    juce::uint32 statusAt = 0;

    Knob* knobs() { return &level; }
    void setupKnob (Knob&, double min, double max, double interval, double skewMid,
                    std::function<juce::String (double)> fmt, std::function<void (PadState&, double)> apply);
};

class PadRomplerEditor : public juce::AudioProcessorEditor,
                         public juce::DragAndDropContainer,
                         public EditorContext,
                         private juce::FileBrowserListener,
                         private juce::Timer
{
public:
    explicit PadRomplerEditor (PadRomplerProcessor&);
    ~PadRomplerEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;

    // EditorContext
    PadRomplerProcessor& getProc() override { return proc; }
    int getSelectedPad() const override { return selectedPad; }
    void selectPad (int index) override;
    juce::Array<juce::File> browserSelection() const override;
    juce::Array<juce::File> browserItems() const override;
    int fillPads (int startPad, const juce::Array<juce::File>& filesOrFolders, bool wholeKit);   // returns pads filled
    bool undoFill();
    void showFolderMenu (const juce::File& folder);
    void dropFiles (int padIndex, const juce::Array<juce::File>& files) override;
    void openInSampler (const juce::File& file) override;
    void tempoPadModesChanged (bool on) override;
    void clearAllRequested() override;
    void padLightsChanged (bool on) override;
    void stopAllRequested() override;
   #if FLIPKIT_STEMS
    void splitStemsRequested (const SamplePtr&) override;
    bool splitStemsThen (const SamplePtr&, std::function<void (const juce::Array<juce::File>&)>) override;
    void runStemSplit (const SamplePtr&, std::function<void (const juce::File& folder, const juce::Array<juce::File>&)>);
   #endif
    void easyLayoutChanged (int layout) override;
    void transportButtonsChanged() override;
    void velocityModeChanged (int mode) override;
    void midiLogChanged (bool on) override;
    void learnPadNotes (int firstPad, bool inOrder) override;
    void padNotesChanged() override;
    void learnScratchControl (int which, int set = 0) override;
    void scratchControlsChanged() override;
    std::unique_ptr<juce::AlertWindow> scratchLearnWindow;
    static juce::String turnMessage (int counted);       // the "turn it once" window's text
    int turnShown = 0;
    int scratchLearnSeen = 0;
    void scratchLearnTick();
    juce::File midiLogFile() const override { return logFile; }
    void drainMidiLog();
    juce::File logFile;
    std::unique_ptr<juce::AlertWindow> padLearnWindow;   // MIDI learn for pads
    int learnPad = -1, learnSeen = 0;
    bool learnInOrder = false;
    void padLearnTick();
    void padLearnMessage();
    std::unique_ptr<juce::FileOutputStream> logStream;

    void showTab (int tab);
    bool keyPressed (const juce::KeyPress&) override;

private:
    void timerCallback() override;
    void selectionChanged() override;
    void fileClicked (const juce::File&, const juce::MouseEvent&) override;
    juce::File lastPreviewed;
    juce::uint32 lastPreviewMs = 0;
    void previewNow (const juce::File&);
    void fileDoubleClicked (const juce::File&) override;
    void browserRootChanged (const juce::File&) override {}
    void setBrowserRoot (const juce::File&);

    PadRomplerProcessor& proc;
    int selectedPad = 0;
    std::vector<PadPtr> fillUndo;                // the pads before the last fill (Ctrl+Z on the Pads tab)
    bool smartSort = true;
    int currentTab = 0;

    // browser
    juce::TimeSliceThread scanThread { "FlipKit64 file scanner" };
    juce::WildcardFileFilter audioFilter { "*.wav;*.wave;*.aif;*.aiff;*.flac;*.ogg;*.mp3", "*", "Audio files" };
    juce::DirectoryContentsList dirList { &audioFilter, scanThread };
    juce::FileTreeComponent fileTree { dirList };
    juce::ComboBox placesBox;
    struct Place
    {
        juce::String name;
        juce::File dir;          // a local folder...
        juce::String netKey;     // ...or a network location ("server/share")
        bool isNet() const { return netKey.isNotEmpty(); }
    };
    std::vector<Place> places;                                 // browser locations (saved in settings)
    NetBrowser netBrowser;
    PreviewStrip previewStrip { *this };
    Net::SharedLibrary netLib;
    bool netActive = false;
    juce::String currentNetKey;
    void showNetPlace (const juce::String& key);
    void openNetworkDialog (const Net::Location& prefill, bool editing);
    std::unique_ptr<juce::PropertiesFile> settings;
    void loadPlaces();
    void savePlaces();
    void rebuildPlacesBox();
    juce::ToggleButton previewToggle { "Preview on click" };
    struct SearchBox : public juce::TextEditor
    {
        std::function<bool (const juce::KeyPress&)> onKey;
        bool keyPressed (const juce::KeyPress& k) override { return (onKey && onKey (k)) || juce::TextEditor::keyPressed (k); }
    };
    SearchBox searchBox;
    SampleSearch search;
    void updateSearchView();
    juce::Label browserPath;
    std::unique_ptr<juce::FileChooser> chooser;

    // pages
    PadsPage padsPage { *this };
    SamplerPage samplerPage { *this };
    SequencerPage sequencerPage { *this };
    DecksPage decksPage { *this };
    static constexpr int numTabs = 4;
    juce::TextButton tabButtons[numTabs] { juce::TextButton ("PADS"), juce::TextButton ("SAMPLER"), juce::TextButton ("SEQUENCER"),
                                           juce::TextButton ("DECKS") };

    // top bar
    juce::TextButton saveKitButton { "Save kit..." }, loadKitButton { "Load kit..." };
    juce::TextButton themeButton { "Theme" };
    void showThemeMenu();
    void openCustomTheme();

public:
    // Switch the colour theme (live) and remember it for next time. Public for the tests.
    void setTheme (const UI::Theme&, bool save = true);
private:
    void applyLookAndFeelColours();        // the shared LookAndFeel's colours, from the palette

    juce::HyperlinkButton supportLink { "Support FlipKit64", juce::URL ("https://ko-fi.com/seandrethegiant") };
    juce::Slider masterSlider;
    juce::Label masterLabel;
    juce::Label ctrlLabel;                 // which TempoPAD mode FlipKit64 is following
    int lastCtrlMode = -1, tabBeforeCtrl = -1;
    void updateCtrlLabel();
    void saveKitAs (std::function<void (bool saved)> then);
    void doClear (int what);               // 1 = all pads, 2 = new kit

    juce::Rectangle<int> browserArea, contentArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PadRomplerEditor)
};
