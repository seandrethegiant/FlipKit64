#pragma once
#include "Common.h"
#include "Decks.h"
#include "SectionFinder.h"

// ---- Track library: a folder of songs with their tempo and key, worked out in the background and remembered.
class TrackLibrary : private juce::Thread
{
public:
    struct Entry
    {
        juce::File file;
        juce::String name;
        double bpm = 0.0, beatOffset = 0.0, seconds = 0.0;
        int key = -1;
        bool analysed = false, failed = false;
    };

    explicit TrackLibrary (PadRomplerProcessor& p);
    ~TrackLibrary() override;

    void setFolder (const juce::File& folder);         // scans it (and its subfolders), then analyses what's new
    juce::File getFolder() const { return folder; }
    std::vector<Entry> snapshot() const;               // the list as it is now
    int progressDone() const { return done.load(); }
    int progressTotal() const { return total.load(); }
    bool busy() const { return isThreadRunning(); }
    std::atomic<int> changes { 0 };                    // bumped when the list or a result changes

    // The remembered analysis for a file, if it's still the same file.
    bool cached (const juce::File& f, Decks::Analysis& out, double& seconds, bool* gridLocked = nullptr) const;
    void remember (const juce::File& f, const Decks::Analysis& a, double seconds, bool gridLocked = false);
    // A track's stems (drums, bass, other, vocals, guitar, piano), once split. Empty if none, or one is missing.
    void rememberStems (const juce::File& track, const juce::Array<juce::File>& stems);
    void rememberCues (const juce::File& track, const std::array<double, 8>& cues);
    std::array<double, 8> cuesFor (const juce::File& track) const;      // -1 = not set
    juce::Array<juce::File> stemsFor (const juce::File& track) const;
    // A track's sections, once found (from its stems). False if none yet.
    void rememberSections (const juce::File& track, const std::vector<SectionFinder::Part>& parts);
    bool sectionsFor (const juce::File& track, std::vector<SectionFinder::Part>& parts) const;
    void flush() const { saveCache(); }               // write what's remembered to disk now

    static Decks::Analysis analyseFile (PadRomplerProcessor& p, const juce::File& f, double& seconds, SamplePtr* keep = nullptr);
    static juce::File cacheFile();

private:
    void run() override;
    void loadCache();
    void saveCache() const;
    static juce::String stamp (const juce::File& f);   // size + modification time

    PadRomplerProcessor& proc;
    juce::File folder;
    mutable juce::CriticalSection lock;
    std::vector<Entry> entries;
    juce::var cache;                                    // path -> { stamp, bpm, offset, key, seconds }
    std::atomic<int> done { 0 }, total { 0 };
};

class DecksPage;

// ---- One deck: track info, waveform overview and close-up, the platter, transport and tempo.
class DeckView : public juce::Component,
                 public juce::FileDragAndDropTarget,
                 public juce::DragAndDropTarget
{
public:
    DeckView (DecksPage& page, EditorContext& ctx, int index);
    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();                                       // ~30 Hz from the page
    void trackChanged();                               // a new track is on: rebuild the waveform
    void mouseDown (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray& files, int, int) override;
    bool isInterestedInDragSource (const SourceDetails& d) override { return d.description.toString() == EditorContext::dragId; }
    void itemDropped (const SourceDetails&) override;

    struct Wave : public juce::Component
    {
        Wave (DeckView& v, bool zoom) : view (v), zoomed (zoom) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;   // a beat per notch, a bar with Shift
        DeckView& view;
        bool zoomed;
        double dragLast = 0.0;
        float wheelSum = 0.0f;                          // a trackpad's small scrolls, adding up to a step
    };
    struct Platter : public juce::Component
    {
        explicit Platter (DeckView& v) : view (v) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        DeckView& view;
        double lastAngle = 0.0;
        bool dragging = false;
    };

    juce::TextButton cueButton { "CUE" }, playButton { "PLAY" }, syncButton { "SYNC" }, keylockButton { "KEYLOCK" },
                     tapButton { "TAP" }, doubleButton { "x2" }, halfButton { "/2" }, keyDown { "-" }, keyUp { "+" },
                     loadButton { "Load..." },
                     beatOneButton { "Beat 1" }, slideEarlier { "<" }, slideLater { ">" }, squeeze { "-" }, widen { "+" },
                     lockButton { "Lock" }, autoButton { "Auto" }, jumpBack { "<<" }, jumpForward { ">>" }, jumpSizeButton { "4" },
                     splitButton { "Split stems" };
    juce::TextButton stemButtons[Decks::numStems];     // in the stem splitter's order
    // hot cues: click to set / jump, right-click to clear
    struct CueButton : public juce::TextButton
    {
        std::function<void()> onClear;
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu()) { if (onClear) onClear(); return; }
            juce::TextButton::mouseUp (e);
        }
    };
    CueButton cueButtons[Decks::Deck::numHotCues];
    juce::TextButton loopButtons[4];                   // 1 2 4 8 beats
    void cuesChanged();                                // hot cues / loop changed (from here or the pads): recolour
    void stemsChanged();                               // stems arrived / went: refresh the row
    juce::Slider pitch;
    int jumpBeats = 4;

    // grid edits (the buttons call these); false if the grid is locked or the track has no tempo
    bool setBeatOne (bool snap);
    bool slideGrid (double seconds);
    bool stretchGrid (double bpmChange);
    void redetectGrid();                                // throw the grid away and work it out from the audio again
    void beatJump (int beats);
    void setCue();                                     // stopped: the cue goes here (on the beat with Quantize)
    double snapped (double seconds) const;             // on the nearest beat with Quantize

private:
    friend class DecksPage;
    void refreshButtons();

    void gridEdited();                                 // remember the fixed grid with the track
    juce::String infoText() const;
    juce::Colour deckColour() const;

    DecksPage& page;
    EditorContext& ctx;
    PadRomplerProcessor& proc;
    const int index;
    Decks::Deck& deck;
    Wave overview { *this, false }, zoom { *this, true };
    Platter platter { *this };
    juce::Label title, info, keyLabel, gridLabel, stemsLabel, loopLabel;
    std::array<double, 8> shownCues {};
    int shownLoop = -1;
    bool splitting = false;
    std::vector<float> peaks;                          // loudest value in each block of `peakBlock` samples
    static constexpr int peakBlock = 256;
    double trackSeconds = 0.0, srcRate = 44100.0;
    Decks::TapTempo taps;
    bool loading = false, dragOver = false;
    juce::uint32 infoHold = 0;                         // a message shows until then
    void say (const juce::String& message);
public:
    void doTap (double at = -1.0);                     // a tap (TAP, or the TempoPAD's TAP pad at this track time)
    // the song's sections, as shown (the deck has the same starts for the audio thread)
    std::vector<SectionFinder::Part> sections;
    void setSections (const std::vector<SectionFinder::Part>&);
    std::atomic<float> sectionProgress { -1.0f };      // finding them: 0..1 (-1 = not)
    juce::String sectionText() const;                  // "Chorus 2 - 6 bars left"
};

// ---- The Decks tab.
class DecksPage : public juce::Component, private juce::Timer, private juce::TableListBoxModel
{
public:
    explicit DecksPage (EditorContext&);
    ~DecksPage() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;

    void loadTrack (int deck, const juce::File& file);  // reads and analyses in the background
    void loadStems (int deck, const juce::Array<juce::File>& stems);   // background; only if the deck still has that track
    void splitStems (int deck);                         // run the stem splitter on the deck's track
    void findSections (int deck);                       // background: the song's sections from the deck's stems (then remembered)
    void tapMaster (double seconds);                    // a tap on the master tempo (seconds on any steady clock)
    bool findingSections() const { return analyser.getNumJobs() > 0; }
    void focusDeck (int deck);                          // the learned platter / Cut drive this deck
    void saveGrid (int deck);                           // remember deck's grid with its track
    void tempoSetByHand (int deck) { tempoMul[deck] = 1.0; }   // the deck's tempo is now the track's own (TAP, x2, /2, Auto)
    void redetectGrid (int deck);
    int focusedDeck() const { return focus; }
    TrackLibrary& getLibrary() { return library; }
    void setLibraryFolder (const juce::File& f);
    std::vector<TrackLibrary::Entry> shownTracks() const { return shown; }   // the finder's list, filtered and sorted
    void refreshList();
    enum FitsFilter { fitsOff = 0, fitsA, fitsB };
    void setFits (int which);                           // show only tracks that mix with deck A or B

    // ---- Mashups: the library's best pairs (tempo and key), and "Try it" to put one on the decks.
    struct Pair { TrackLibrary::Entry a, b; Decks::MashupFit fit; };
    // The best pairs (a background thread can call it: `stop` returning true abandons it, giving nothing).
    // Only tracks that could fit are compared (sorted by tempo, keys checked first), and only the best
    // maxPairs are kept, so a library of tens of thousands of songs takes a moment, not minutes.
    static std::vector<Pair> findPairs (const std::vector<TrackLibrary::Entry>& tracks, const juce::String& search, int maxPairs = 300,
                                        const std::function<bool()>& stop = {});
    bool findingPairs() const { return pairJobs.getNumJobs() > 0; }
    void setMashupMode (bool on);
    bool inMashupMode() const { return mashupMode; }
    const std::vector<Pair>& shownPairs() const { return pairs; }
    void tryPair (int row);                             // A on deck A, B on deck B, synced at A's tempo, B's key moved, B's vocals off
    std::unique_ptr<DeckView> deckViews[Decks::numDecks];
    double tempoMul[Decks::numDecks] { 1.0, 1.0 };      // "Try it" counts a track at double / half time: saved grids undo it

private:
    void timerCallback() override;
    // the finder's table
    int getNumRows() override { return (int) shown.size(); }
    void paintRowBackground (juce::Graphics&, int row, int w, int h, bool selected) override;
    void paintCell (juce::Graphics&, int row, int col, int w, int h, bool selected) override;
    void sortOrderChanged (int col, bool forwards) override;
    void cellDoubleClicked (int row, int col, const juce::MouseEvent&) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>&) override;
    bool fitsDeck (const TrackLibrary::Entry&, int deck) const;

    EditorContext& ctx;
    PadRomplerProcessor& proc;
    TrackLibrary library { proc };
    juce::ThreadPool loader { juce::ThreadPoolOptions{}.withThreadName ("FlipKit64 deck loader").withNumberOfThreads (1) };
    juce::ThreadPool analyser { juce::ThreadPoolOptions{}.withThreadName ("FlipKit64 sections").withNumberOfThreads (1) };
    std::atomic<bool> closing { false };
    int focus = 0;

    // mixer
    juce::Slider volume[Decks::numDecks], filter[Decks::numDecks], crossfader;
    juce::TextButton curveButton { "Smooth" }, masterTap { "TAP" }, masterDown { "-" }, masterUp { "+" }, quantizeButton { "Quantize" },
                     padMixerButton { "Pad mixer" }, controllerButton { "Controller..." };
    juce::Label masterLabel, mixLabel;
    Decks::TapTempo masterTaps;

    // finder
    juce::TableListBox table { "Tracks", this };
    juce::TextButton folderButton { "Folder..." }, fitsAButton { "Fits A" }, fitsBButton { "Fits B" },
                     toA { "Load to A" }, toB { "Load to B" };
    juce::TextEditor search;
    juce::Label status;
    std::vector<TrackLibrary::Entry> shown;
    int fits = fitsOff, sortCol = 0, seenChanges = -1;
    bool sortForwards = true;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> mixerArea, finderArea;
    // mashups
    struct PairModel : public juce::TableListBoxModel
    {
        explicit PairModel (DecksPage& p) : page (p) {}
        int getNumRows() override { return (int) page.pairs.size(); }
        void paintRowBackground (juce::Graphics&, int row, int w, int h, bool selected) override;
        void paintCell (juce::Graphics&, int row, int col, int w, int h, bool selected) override;
        void cellDoubleClicked (int row, int, const juce::MouseEvent&) override { page.tryPair (row); }
        DecksPage& page;
    };
    PairModel pairModel { *this };
    juce::TableListBox pairTable { "Mashups", &pairModel };
    juce::TextButton mashupsButton { "Mashups" }, tryButton { "Try it" };
    std::vector<Pair> pairs;
    bool mashupMode = false;
    juce::String mashupStatus;                          // what the status line says in the Mashups view
    void refreshPairs (int delayMs = 0);                // ask for the pairs again (after a pause in typing / scanning)
    void startPairs();                                  // the timer: off to the background
    juce::ThreadPool pairJobs { juce::ThreadPoolOptions{}.withThreadName ("FlipKit64 mashups").withNumberOfThreads (1) };
    std::atomic<int> pairGeneration { 0 };              // a newer request makes an older search stop
    juce::uint32 pairsDueAt = 0;                        // 0 = nothing asked for
    int pairTracks = 0;                                 // how many tracks the shown pairs came from
    struct PendingTry { juce::File file; double tempoMul = 1.0; int keyShift = 0; bool muteVocals = false; };
    PendingTry pendingTry[Decks::numDecks];             // applied once "Try it"'s track is on the deck
    std::array<double, 8> savedCues[Decks::numDecks];  // last hot cues remembered with each deck's track
    juce::File savedCuesFor[Decks::numDecks];
};
