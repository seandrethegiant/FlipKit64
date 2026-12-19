#include "DecksPage.h"
#include "ScratchPanel.h"
#include "Lights.h"

using namespace juce;
using namespace UI;

static const String trackDragPrefix = "FlipKit64Track:";

static String timeText (double s)
{
    s = jmax (0.0, s);
    const int m = (int) (s / 60.0);
    return String (m) + ":" + String ((int) s % 60).paddedLeft ('0', 2);
}

// the key the deck plays in: its own key moved by the key shift
static int playedKey (const Decks::Deck& d)
{
    const int k = d.trackKey.load();
    if (k < 0) return -1;
    return (k >= 12 ? 12 : 0) + ((k % 12 + d.key.load()) % 12 + 12) % 12;
}

// ------------------------------------------------------------------------------- library

TrackLibrary::TrackLibrary (PadRomplerProcessor& p) : Thread ("FlipKit64 tracks"), proc (p)
{
    loadCache();
}

TrackLibrary::~TrackLibrary()
{
    stopThread (6000);
    saveCache();
}

File TrackLibrary::cacheFile()
{
    return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("FlipKit64").getChildFile ("tracks.json");
}

String TrackLibrary::stamp (const File& f)
{
    return String (f.getSize()) + "-" + String (f.getLastModificationTime().toMilliseconds());
}

void TrackLibrary::loadCache()
{
    const ScopedLock sl (lock);
    cache = JSON::parse (cacheFile());
    if (! cache.isObject()) cache = var (new DynamicObject());
    const File remembered (cache.getProperty ("__folder", String()).toString());
    if (remembered.isDirectory()) folder = remembered;
}

void TrackLibrary::saveCache() const
{
    var copy;
    { const ScopedLock sl (lock); copy = JSON::toString (cache); }
    cacheFile().getParentDirectory().createDirectory();
    cacheFile().replaceWithText (copy.toString());
}

bool TrackLibrary::cached (const File& f, Decks::Analysis& out, double& seconds, bool* gridLocked) const
{
    const ScopedLock sl (lock);
    auto* o = cache.getDynamicObject();
    if (o == nullptr) return false;
    const var e = o->getProperty (f.getFullPathName());
    if (! e.isObject() || e.getProperty ("stamp", String()).toString() != stamp (f)) return false;
    out.bpm = e.getProperty ("bpm", 0.0);
    out.beatOffset = e.getProperty ("offset", 0.0);
    out.key = e.getProperty ("key", -1);
    seconds = e.getProperty ("seconds", 0.0);
    if (gridLocked != nullptr) *gridLocked = e.getProperty ("locked", false);
    return true;
}

void TrackLibrary::remember (const File& f, const Decks::Analysis& a, double seconds, bool gridLocked)
{
    auto* e = new DynamicObject();
    e->setProperty ("stamp", stamp (f));
    e->setProperty ("bpm", a.bpm);
    e->setProperty ("offset", a.beatOffset);
    e->setProperty ("key", a.key);
    e->setProperty ("seconds", seconds);
    if (gridLocked) e->setProperty ("locked", true);
    const ScopedLock sl (lock);
    if (auto* o = cache.getDynamicObject())
    {
        const var old = o->getProperty (f.getFullPathName());
        if (old.hasProperty ("stems")) e->setProperty ("stems", old.getProperty ("stems", var()));
        if (old.hasProperty ("cues")) e->setProperty ("cues", old.getProperty ("cues", var()));
        if (old.hasProperty ("sections")) e->setProperty ("sections", old.getProperty ("sections", var()));
        o->setProperty (f.getFullPathName(), var (e));
    }
}

void TrackLibrary::rememberStems (const File& track, const Array<File>& stems)
{
    const ScopedLock sl (lock);
    auto* o = cache.getDynamicObject();
    if (o == nullptr) return;
    var e = o->getProperty (track.getFullPathName());
    if (! e.isObject()) { e = var (new DynamicObject()); o->setProperty (track.getFullPathName(), e); }
    Array<var> paths;
    for (auto& f : stems) paths.add (f.getFullPathName());
    e.getDynamicObject()->setProperty ("stems", paths);
    saveCache();
}

void TrackLibrary::rememberCues (const File& track, const std::array<double, 8>& cues)
{
    const ScopedLock sl (lock);
    auto* o = cache.getDynamicObject();
    if (o == nullptr) return;
    var e = o->getProperty (track.getFullPathName());
    if (! e.isObject()) { e = var (new DynamicObject()); o->setProperty (track.getFullPathName(), e); }
    Array<var> arr;
    for (double c : cues) arr.add (c);
    e.getDynamicObject()->setProperty ("cues", arr);
    saveCache();
}

std::array<double, 8> TrackLibrary::cuesFor (const File& track) const
{
    std::array<double, 8> out;
    out.fill (-1.0);
    const ScopedLock sl (lock);
    if (auto* o = cache.getDynamicObject())
        if (auto* arr = o->getProperty (track.getFullPathName()).getProperty ("cues", var()).getArray())
            for (int i = 0; i < jmin (8, arr->size()); ++i) out[(size_t) i] = (double) (*arr)[i];
    return out;
}

void TrackLibrary::rememberSections (const File& track, const std::vector<SectionFinder::Part>& parts)
{
    const ScopedLock sl (lock);
    auto* o = cache.getDynamicObject();
    if (o == nullptr) return;
    var e = o->getProperty (track.getFullPathName());
    if (! e.isObject()) { e = var (new DynamicObject()); o->setProperty (track.getFullPathName(), e); }
    Array<var> arr;
    for (auto& p : parts) { Array<var> one; one.add (p.start); one.add (p.label); arr.add (var (one)); }
    e.getDynamicObject()->setProperty ("sections", arr);
    saveCache();
}

bool TrackLibrary::sectionsFor (const File& track, std::vector<SectionFinder::Part>& parts) const
{
    parts.clear();
    const ScopedLock sl (lock);
    auto* o = cache.getDynamicObject();
    if (o == nullptr) return false;
    auto* arr = o->getProperty (track.getFullPathName()).getProperty ("sections", var()).getArray();
    if (arr == nullptr) return false;
    for (auto& one : *arr)
        if (auto* pair = one.getArray(); pair != nullptr && pair->size() == 2)
            parts.push_back ({ (double) (*pair)[0], jlimit (0, SongSections::numLabels - 1, (int) (*pair)[1]) });
    return true;
}

Array<File> TrackLibrary::stemsFor (const File& track) const
{
    const ScopedLock sl (lock);
    Array<File> out;
    auto* o = cache.getDynamicObject();
    if (o == nullptr) return out;
    const var e = o->getProperty (track.getFullPathName());
    if (auto* arr = e.getProperty ("stems", var()).getArray())
        for (auto& p : *arr) out.add (File (p.toString()));
    if (out.size() != Decks::numStems) return {};
    for (auto& f : out) if (! f.existsAsFile()) return {};
    return out;
}

Decks::Analysis TrackLibrary::analyseFile (PadRomplerProcessor& p, const File& f, double& seconds, SamplePtr* keep)
{
    auto s = p.readTrack (f);
    if (s == nullptr) { seconds = 0.0; return {}; }
    seconds = s->audio.getNumSamples() / s->sampleRate;
    const auto a = Decks::analyse (*s);
    if (keep != nullptr) *keep = s;
    return a;
}

void TrackLibrary::setFolder (const File& f)
{
    stopThread (6000);
    folder = f;
    {
        const ScopedLock sl (lock);
        if (auto* o = cache.getDynamicObject()) o->setProperty ("__folder", f.getFullPathName());
        entries.clear();
    }
    saveCache();
    done = 0; total = 0;
    changes.fetch_add (1);
    if (f.isDirectory()) startThread (Priority::low);
}

std::vector<TrackLibrary::Entry> TrackLibrary::snapshot() const
{
    const ScopedLock sl (lock);
    return entries;
}

void TrackLibrary::run()
{
    auto files = folder.findChildFiles (File::findFiles, true, proc.formats.getWildcardForAllFormats());
    files.sort();
    std::vector<Entry> list;
    int already = 0;
    for (auto& f : files)
    {
        if (threadShouldExit()) return;
        Entry e;
        e.file = f;
        e.name = f.getFileNameWithoutExtension();
        Decks::Analysis a;
        if (cached (f, a, e.seconds)) { e.bpm = a.bpm; e.beatOffset = a.beatOffset; e.key = a.key; e.analysed = true; ++already; }
        list.push_back (e);
    }
    { const ScopedLock sl (lock); entries = list; }
    total = (int) list.size();
    done = already;
    changes.fetch_add (1);

    int sinceSave = 0;
    for (size_t i = 0; i < list.size(); ++i)
    {
        if (threadShouldExit()) break;
        if (list[i].analysed) continue;
        double secs = 0.0;
        const auto a = analyseFile (proc, list[i].file, secs);
        {
            const ScopedLock sl (lock);
            if (i < entries.size() && entries[i].file == list[i].file)
            {
                auto& e = entries[i];
                e.bpm = a.bpm; e.beatOffset = a.beatOffset; e.key = a.key; e.seconds = secs;
                e.analysed = secs > 0.0; e.failed = secs <= 0.0;
            }
        }
        if (secs > 0.0) remember (list[i].file, a, secs);
        done.fetch_add (1);
        changes.fetch_add (1);
        if (++sinceSave >= 5) { saveCache(); sinceSave = 0; }
    }
    saveCache();
}

// ------------------------------------------------------------------------------- one deck

DeckView::DeckView (DecksPage& p, EditorContext& c, int i)
    : page (p), ctx (c), proc (c.getProc()), index (i), deck (c.getProc().decks.deck[i])
{
    for (auto* comp : std::initializer_list<Component*> { &overview, &zoom, &platter, &title, &info, &keyLabel, &pitch, &gridLabel })
        addAndMakeVisible (comp);
    addAndMakeVisible (stemsLabel);
    styleLabel (stemsLabel, 10.5f);
    stemsLabel.setText ("STEMS", dontSendNotification);
    stemsLabel.setFont (Font (10.5f, Font::bold));
    static const char* const stemNames[Decks::numStems] = { "Drums", "Bass", "Other", "Vocals", "Guitar", "Piano" };
    for (int s = 0; s < Decks::numStems; ++s)
    {
        auto& b = stemButtons[s];
        b.setButtonText (stemNames[s]);
        styleButton (b);
        const auto c = Lights::stemColour (s);
        b.setColour (TextButton::buttonOnColourId, Colour (uint8 (c.r * 2), uint8 (c.g * 2), uint8 (c.b * 2)).withMultipliedBrightness (0.8f));
        b.setTooltip ("Mute or bring back the " + String (stemNames[s]).toLowerCase() + " (TempoPAD: the top rows on the Decks tab)");
        b.onClick = [this, s] { page.focusDeck (index); deck.stemOn[s] = ! deck.stemOn[s].load(); stemsChanged(); };
        addAndMakeVisible (b);
    }
    for (int c = 0; c < Decks::Deck::numHotCues; ++c)
    {
        auto& b = cueButtons[c];
        b.setButtonText (String (c + 1));
        styleButton (b);
        b.setTooltip ("Hot cue " + String (c + 1) + ": click an empty one to set it here, click again to jump there. Right-click clears it");
        b.onClick = [this, c] { page.focusDeck (index); proc.decks.hotCue (index, c); cuesChanged(); };
        b.onClear = [this, c] { proc.decks.clearHotCue (index, c); cuesChanged(); };
        addAndMakeVisible (b);
    }
    static const int loopSizes[4] = { 1, 2, 4, 8 };
    for (int l = 0; l < 4; ++l)
    {
        auto& b = loopButtons[l];
        b.setButtonText (String (loopSizes[l]));
        styleButton (b);
        b.setColour (TextButton::buttonOnColourId, Colour (0xff22aa44));
        b.setTooltip ("Loop " + String (loopSizes[l]) + (loopSizes[l] == 1 ? " beat" : " beats") + " from here, on the beat. Again: carry on");
        b.onClick = [this, size = loopSizes[l]]
        {
            page.focusDeck (index);
            if (deck.bpm.load() < 20.0) { say ("Loops need a tempo: TAP along first"); return; }
            proc.decks.loop (index, size);
            cuesChanged();
        };
        addAndMakeVisible (b);
    }
    addAndMakeVisible (loopLabel);
    styleLabel (loopLabel, 10.5f);
    loopLabel.setText ("LOOP", dontSendNotification);
    loopLabel.setFont (Font (10.5f, Font::bold));
    loopLabel.setJustificationType (Justification::centredRight);
    styleButton (splitButton);
    addAndMakeVisible (splitButton);
    splitButton.setTooltip ("Split this track into drums, bass, vocals, guitar, piano and the rest, so you can mute them, and find its sections (intro, verse, chorus...). Takes a few minutes; remembered with the track");
    splitButton.onClick = [this] { page.focusDeck (index); page.splitStems (index); };
    styleLabel (gridLabel, 10.5f);
    gridLabel.setText ("GRID", dontSendNotification);
    gridLabel.setFont (Font (10.5f, Font::bold));
    title.setFont (Font (14.0f, Font::bold));
    title.setColour (Label::textColourId, text);
    title.setMinimumHorizontalScale (0.7f);
    styleLabel (info, 11.5f);
    info.setMinimumHorizontalScale (0.6f);
    styleLabel (keyLabel, 12.0f, text);
    keyLabel.setJustificationType (Justification::centred);
    keyLabel.setTooltip ("Key shift (keylock on): move this track's key to fit the other one");

    for (auto* b : { &cueButton, &playButton, &syncButton, &keylockButton, &tapButton, &doubleButton, &halfButton,
                     &keyDown, &keyUp, &loadButton, &beatOneButton, &slideEarlier, &slideLater, &squeeze, &widen,
                     &lockButton, &autoButton, &jumpBack, &jumpForward, &jumpSizeButton })
    {
        styleButton (*b);
        addAndMakeVisible (b);
    }
    beatOneButton.setTooltip ("Make the grid line nearest the playhead beat 1 of a bar (Shift: exactly where the playhead is). "
                              "Synced decks line their bars up from it");
    slideEarlier.setTooltip ("Slide the whole grid earlier by 5 ms (Shift: 1 ms), until the lines sit on the kicks");
    slideLater.setTooltip ("Slide the whole grid later by 5 ms (Shift: 1 ms)");
    squeeze.setTooltip ("Grid lines closer together: tempo -0.01 BPM (Shift: -0.1). For a grid that drifts later in the song");
    widen.setTooltip ("Grid lines further apart: tempo +0.01 BPM (Shift: +0.1)");
    lockButton.setTooltip ("Lock the grid once it's right, so it can't be changed by accident (remembered with the track)");
    autoButton.setTooltip ("Throw this track's grid away and work out its tempo and beats from the audio again "
                           "(for a grid that was tapped or nudged wrong)");
    autoButton.onClick = [this] { redetectGrid(); };
    jumpBack.setTooltip ("Jump back by this many beats, staying on the beat");
    jumpForward.setTooltip ("Jump forward by this many beats, staying on the beat");
    jumpSizeButton.setTooltip ("How many beats a jump is: 1, 2, 4, 8, 16 or 32");
    auto shift = [] { return ModifierKeys::currentModifiers.isShiftDown(); };
    beatOneButton.onClick = [this, shift] { setBeatOne (! shift()); };
    slideEarlier.onClick = [this, shift] { slideGrid (shift() ? -0.001 : -0.005); };
    slideLater.onClick = [this, shift] { slideGrid (shift() ? 0.001 : 0.005); };
    squeeze.onClick = [this, shift] { stretchGrid (shift() ? -0.1 : -0.01); };
    widen.onClick = [this, shift] { stretchGrid (shift() ? 0.1 : 0.01); };
    lockButton.onClick = [this] { deck.gridLocked = ! deck.gridLocked.load(); refreshButtons(); gridEdited(); };
    jumpBack.onClick = [this] { beatJump (-jumpBeats); };
    jumpForward.onClick = [this] { beatJump (jumpBeats); };
    jumpSizeButton.onClick = [this]
    {
        static const int sizes[] = { 1, 2, 4, 8, 16, 32 };
        int i = 0; while (i < 5 && sizes[i] != jumpBeats) ++i;
        jumpBeats = sizes[(i + 1) % 6];
        jumpSizeButton.setButtonText (String (jumpBeats));
    };
    cueButton.setTooltip ("Playing: back to the cue point and stop. Stopped: set the cue point here");
    playButton.setTooltip ("Start or stop the record (it spins up and brakes like a turntable)");
    syncButton.setTooltip ("Follow the master tempo and keep the beats in time with it");
    keylockButton.setTooltip ("Keep the key when the tempo changes (off: faster is higher, like vinyl)");
    tapButton.setTooltip ("Tap along with the beat (while it plays) to set the track's tempo and where its beats fall");
    doubleButton.setTooltip ("The tempo is half what it should be: double it");
    halfButton.setTooltip ("The tempo is double what it should be: halve it");
    loadButton.setTooltip ("Load a track (or drag one here from the samples list or the track finder)");

    cueButton.onClick = [this]
    {
        page.focusDeck (index);
        if (deck.playing.load()) { deck.playing = false; deck.seekReq = deck.cue.load(); }
        else setCue();
        repaint();
    };
    playButton.onClick = [this] { page.focusDeck (index); deck.playing = ! deck.playing.load(); refreshButtons(); };
    syncButton.onClick = [this]
    {
        if (deck.bpm.load() < 20.0 && ! deck.sync.load()) { say ("No tempo for this track yet: play it and TAP along"); return; }
        deck.sync = ! deck.sync.load(); refreshButtons();
    };
    keylockButton.onClick = [this] { deck.keylock = ! deck.keylock.load(); refreshButtons(); };
    tapButton.onClick = [this] { doTap(); };
    doubleButton.onClick = [this]
    {
        if (deck.gridLocked.load()) { say ("The grid is locked"); return; }
        if (deck.bpm.load() >= 20.0) { deck.bpm = jmin (300.0, deck.bpm.load() * 2.0); page.tempoSetByHand (index); gridEdited(); }
    };
    halfButton.onClick = [this]
    {
        if (deck.gridLocked.load()) { say ("The grid is locked"); return; }
        if (deck.bpm.load() >= 40.0) { deck.bpm = deck.bpm.load() * 0.5; page.tempoSetByHand (index); gridEdited(); }
    };
    keyDown.onClick = [this] { deck.key = jmax (-6, deck.key.load() - 1); refreshButtons(); };
    keyUp.onClick = [this] { deck.key = jmin (6, deck.key.load() + 1); refreshButtons(); };
    loadButton.onClick = [this]
    {
        page.focusDeck (index);
        auto fc = std::make_shared<FileChooser> ("Load a track to deck " + String::charToString ((juce_wchar) ('A' + index)),
                                                 page.getLibrary().getFolder(), proc.formats.getWildcardForAllFormats());
        fc->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                         [this, fc, safe = Component::SafePointer<DeckView> (this)] (const FileChooser& c)
        {
            if (safe != nullptr && c.getResult().existsAsFile()) page.loadTrack (index, c.getResult());
        });
    };

    pitch.setSliderStyle (Slider::LinearVertical);
    pitch.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    pitch.setRange (-16.0, 16.0, 0.01);
    pitch.setValue (deck.pitch.load() * 100.0, dontSendNotification);
    pitch.setDoubleClickReturnValue (true, 0.0);
    pitch.setColour (Slider::trackColourId, line);
    pitch.setColour (Slider::thumbColourId, accent);
    pitch.setTooltip ("Tempo (+/-16 %), when Sync is off. Double-click: back to 0");
    pitch.onValueChange = [this] { deck.pitch = (float) (pitch.getValue() / 100.0); };

    addMouseListener (this, true);                      // a click anywhere on the deck gives it the focus
    trackChanged();
    refreshButtons();
}

Colour DeckView::deckColour() const
{
    return index == 0 ? zoneCyan : zoneYellow;
}

void DeckView::mouseDown (const MouseEvent&)
{
    page.focusDeck (index);
}

void DeckView::cuesChanged()
{
    for (int c = 0; c < Decks::Deck::numHotCues; ++c)
    {
        const double t = deck.hotCue[c].load();
        shownCues[(size_t) c] = t;
        const auto col = Lights::cueColour (c);
        const Colour full (uint8 (col.r * 2), uint8 (col.g * 2), uint8 (col.b * 2));
        cueButtons[c].setColour (TextButton::buttonColourId, t >= 0.0 ? full.withMultipliedBrightness (0.85f) : panel.brighter (0.06f));
        cueButtons[c].setColour (TextButton::textColourOffId, t >= 0.0 ? Colours::black : muted);
    }
    static const int loopSizes[4] = { 1, 2, 4, 8 };
    shownLoop = deck.looping.load() ? deck.loopBeats.load() : 0;
    for (int l = 0; l < 4; ++l) loopButtons[l].setToggleState (shownLoop == loopSizes[l], dontSendNotification);
    overview.repaint(); zoom.repaint();
}

void DeckView::stemsChanged()
{
    const bool has = deck.stems() != nullptr;
    for (int s = 0; s < Decks::numStems; ++s)
    {
        stemButtons[s].setEnabled (has);
        stemButtons[s].setToggleState (has && deck.stemOn[s].load(), dontSendNotification);
        stemButtons[s].setVisible (has);
    }
    splitButton.setVisible (! has);
    splitButton.setEnabled (! splitting && deck.track() != nullptr);
    splitButton.setButtonText (splitting ? "Splitting..." : "Split stems");
}

void DeckView::refreshButtons()
{
    playButton.setToggleState (deck.playing.load(), dontSendNotification);
    syncButton.setToggleState (deck.sync.load(), dontSendNotification);
    keylockButton.setToggleState (deck.keylock.load(), dontSendNotification);
    pitch.setEnabled (! deck.sync.load());
    const bool locked = deck.gridLocked.load();
    lockButton.setToggleState (locked, dontSendNotification);
    for (auto* b : { &beatOneButton, &slideEarlier, &slideLater, &squeeze, &widen, &tapButton, &doubleButton, &halfButton, &autoButton })
        b->setEnabled (! locked);
    const int shift = deck.key.load();
    const int k = deck.trackKey.load();
    keyLabel.setText ((k >= 0 ? Decks::keyName (k, shift) + "  " + Decks::camelot (k, shift) : String ("Key ?"))
                      + (shift != 0 ? "  (" + String (shift > 0 ? "+" : "") + String (shift) + ")" : String()), dontSendNotification);
}

void DeckView::trackChanged()
{
    peaks.clear();
    trackSeconds = 0.0;
    taps.reset();
    {   // its sections, if they've been found before
        std::vector<SectionFinder::Part> parts;
        if (auto t = deck.track()) page.getLibrary().sectionsFor (t->file, parts);
        setSections (parts);
    }
    if (auto t = deck.track())
    {
        const auto& a = t->audio;
        srcRate = t->sampleRate;
        trackSeconds = a.getNumSamples() / srcRate;
        const int blocks = a.getNumSamples() / peakBlock;
        peaks.resize ((size_t) blocks);
        const float* l = a.getReadPointer (0);
        const float* r = a.getReadPointer (1);
        for (int b = 0; b < blocks; ++b)
        {
            float mx = 0.0f;
            for (int i = b * peakBlock; i < (b + 1) * peakBlock; ++i) mx = jmax (mx, std::abs (l[i]), std::abs (r[i]));
            peaks[(size_t) b] = mx;
        }
        title.setText (t->file.getFileNameWithoutExtension(), dontSendNotification);
    }
    else title.setText (loading ? "Loading..." : "Deck " + String::charToString ((juce_wchar) ('A' + index)) + ": drop a track here",
                        dontSendNotification);
    pitch.setValue (deck.pitch.load() * 100.0, dontSendNotification);
    refreshButtons();
    stemsChanged();
    cuesChanged();
    repaint();
}

String DeckView::infoText() const
{
    if (deck.track() == nullptr) return {};
    const double tb = deck.bpm.load(), now = deck.tempoNow.load();
    String s = tb >= 20.0 ? String (now > 0.0 ? now : tb, 1) + " BPM" + (std::abs (now - tb) > 0.05 && now > 0.0 ? "  (track " + String (tb, 2) + ")" : String())
                          : String ("Tempo ?  (play it and TAP along)");
    const String part = sectionText();
    return "Bar " + Decks::Grid::barBeat (deck.posSec.load(), tb, deck.beatOffset.load()) + (part.isEmpty() ? String() : "  " + part) + "    " + s
           + "    " + timeText (deck.posSec.load()) + " / " + timeText (trackSeconds);
}

void DeckView::setSections (const std::vector<SectionFinder::Part>& parts)
{
    sections = parts;
    std::vector<std::pair<double, int>> starts;
    for (auto& p : parts) starts.push_back ({ p.start, p.label });
    deck.setSections (starts);
    overview.repaint(); zoom.repaint();
}

String DeckView::sectionText() const
{
    if (sections.empty()) return {};
    const double pos = deck.posSec.load();
    int i = 0;
    while (i + 1 < (int) sections.size() && sections[(size_t) i + 1].start <= pos + 1e-3) ++i;
    const double end = i + 1 < (int) sections.size() ? sections[(size_t) i + 1].start : trackSeconds;
    const double tb = deck.bpm.load();
    String left;
    if (tb >= 20.0)
    {
        const double bar = Decks::Grid::beatsPerBar * Decks::Grid::beatLen (tb);
        const int bars = (int) std::ceil ((end - pos) / bar - 1e-6);
        left = String (bars) + (bars == 1 ? " bar left" : " bars left");
    }
    else left = String ((int) std::ceil (end - pos)) + " s left";
    return "[" + SectionFinder::numberedName (sections, i) + ", " + left + "]";
}

double DeckView::snapped (double t) const
{
    return proc.decks.quantize.load() ? Decks::Grid::nearestBeat (t, deck.bpm.load(), deck.beatOffset.load()) : t;
}

void DeckView::setCue()
{
    deck.cue = jlimit (0.0, trackSeconds, snapped (deck.posSec.load()));
    deck.seekReq = deck.cue.load();                    // stopped on the cue
}

bool DeckView::setBeatOne (bool snap)
{
    page.focusDeck (index);
    if (deck.track() == nullptr) return false;
    if (deck.gridLocked.load()) { say ("The grid is locked"); return false; }
    deck.beatOffset = Decks::Grid::downbeatAt (deck.posSec.load(), deck.bpm.load(), deck.beatOffset.load(), snap);
    gridEdited();
    say ("Beat 1 set: the bars count from here");
    return true;
}

bool DeckView::slideGrid (double seconds)
{
    page.focusDeck (index);
    const double bpm = deck.bpm.load();
    if (deck.track() == nullptr || bpm < 20.0) return false;
    if (deck.gridLocked.load()) { say ("The grid is locked"); return false; }
    const double bar = Decks::Grid::beatLen (bpm) * Decks::Grid::beatsPerBar;
    double off = deck.beatOffset.load() + seconds;
    off -= std::floor (off / bar) * bar;
    deck.beatOffset = off;
    gridEdited();
    return true;
}

bool DeckView::stretchGrid (double change)
{
    page.focusDeck (index);
    const double bpm = deck.bpm.load();
    if (deck.track() == nullptr || bpm < 20.0) return false;
    if (deck.gridLocked.load()) { say ("The grid is locked"); return false; }
    const double nb = jlimit (40.0, 300.0, std::round ((bpm + change) * 100.0) / 100.0);
    deck.beatOffset = Decks::Grid::stretchAround (deck.posSec.load(), bpm, deck.beatOffset.load(), nb);
    deck.bpm = nb;
    gridEdited();
    say ("Tempo " + String (nb, 2) + " BPM");
    return true;
}

void DeckView::redetectGrid()
{
    page.focusDeck (index);
    if (deck.track() == nullptr) return;
    if (deck.gridLocked.load()) { say ("The grid is locked"); return; }
    say ("Working out the tempo again...");
    page.redetectGrid (index);
}

void DeckView::beatJump (int beats)
{
    page.focusDeck (index);
    const double bpm = deck.bpm.load();
    if (deck.track() == nullptr) return;
    if (bpm < 20.0) { say ("Beat jump needs a tempo: TAP along first"); return; }
    // whole beats: the same place in the beat, so a synced deck stays in time
    deck.seekReq = jlimit (0.0, trackSeconds, deck.posSec.load() + beats * Decks::Grid::beatLen (bpm));
}

void DeckView::gridEdited()
{
    page.saveGrid (index);
    repaint();
}

void DeckView::say (const String& message)
{
    info.setText (message, dontSendNotification);
    infoHold = Time::getMillisecondCounter() + 3000;
}

void DeckView::tick()
{
    if (playButton.getToggleState() != deck.playing.load() || syncButton.getToggleState() != deck.sync.load()
        || keylockButton.getToggleState() != deck.keylock.load()) refreshButtons();
    for (int s = 0; s < Decks::numStems; ++s)
        if (stemButtons[s].getToggleState() != (deck.stems() != nullptr && deck.stemOn[s].load())) { stemsChanged(); break; }
    {
        bool changed = (deck.looping.load() ? deck.loopBeats.load() : 0) != shownLoop;
        for (int c = 0; c < Decks::Deck::numHotCues && ! changed; ++c) changed = deck.hotCue[c].load() != shownCues[(size_t) c];
        if (changed) cuesChanged();
    }
    if (const float sp = sectionProgress.load(); sp >= 0.0f && Time::getMillisecondCounter() > infoHold)
        info.setText ("Finding the song's sections...  " + String (roundToInt (sp * 100.0f)) + " %", dontSendNotification);
    else if (Time::getMillisecondCounter() > infoHold) info.setText (infoText(), dontSendNotification);
    if (deck.live.load()) { overview.repaint(); zoom.repaint(); platter.repaint(); }
    repaint (getLocalBounds().removeFromBottom (4));
}

void DeckView::doTap (double at)
{
    page.focusDeck (index);
    if (deck.gridLocked.load()) { say ("The grid is locked"); return; }
    if (! deck.playing.load() || deck.track() == nullptr)
    {
        say ("Play the track, then tap along with the beat");
        return;
    }
    // tap against the track's own time: right whatever speed it plays at
    if (taps.tap (at >= 0.0 ? at : deck.posSec.load()))
    {
        const double b = taps.bpm();
        if (b >= 40.0 && b <= 250.0)
        {
            deck.bpm = std::round (b * 100.0) / 100.0;
            deck.beatOffset = taps.beatPhase();
            page.tempoSetByHand (index);
            gridEdited();
        }
        say ("Tapped: " + String (deck.bpm.load(), 2) + " BPM  (" + String ((int) taps.taps.size()) + " taps)");
    }
    else say ("Tap " + String ((int) taps.taps.size()) + "... keep going");
}

void DeckView::filesDropped (const StringArray& files, int, int)
{
    dragOver = false;
    if (! files.isEmpty()) page.loadTrack (index, File (files[0]));
}

void DeckView::itemDropped (const SourceDetails& d)
{
    dragOver = false;
    const auto desc = d.description.toString();
    if (desc.startsWith (trackDragPrefix)) { page.loadTrack (index, File (desc.fromFirstOccurrenceOf (trackDragPrefix, false, false))); return; }
    for (auto& f : ctx.browserItems())
        if (f.existsAsFile()) { page.loadTrack (index, f); return; }
}

void DeckView::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (r, 8.0f);
    const bool focused = page.focusedDeck() == index;
    g.setColour (focused ? deckColour() : line);
    g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, focused ? 2.0f : 1.0f);
    // letter
    g.setColour (deckColour());
    g.setFont (Font (22.0f, Font::bold));
    g.drawText (String::charToString ((juce_wchar) ('A' + index)), getLocalBounds().reduced (10, 6).removeFromTop (24).removeFromLeft (20),
                Justification::centredLeft);
    // in time with the master: a short bar, centre = on the beat
    if (deck.sync.load() && deck.playing.load())
    {
        auto bar = getLocalBounds().reduced (12, 0).removeFromBottom (4).toFloat();
        g.setColour (line);
        g.fillRect (bar);
        const float ph = deck.phase.load();
        const float x = bar.getCentreX() + ph * bar.getWidth();
        g.setColour (std::abs (ph) < 0.03f ? Colours::limegreen : Colours::orange);
        g.fillRect (Rectangle<float> (jmin (x, bar.getCentreX()), bar.getY(), std::abs (x - bar.getCentreX()) + 2.0f, bar.getHeight()));
    }
}

void DeckView::resized()
{
    auto r = getLocalBounds().reduced (10, 8);
    auto top = r.removeFromTop (24);
    loadButton.setBounds (top.removeFromRight (70));
    top.removeFromLeft (24);
    title.setBounds (top);
    info.setBounds (r.removeFromTop (18));
    r.removeFromTop (4);
    const int extra = jmax (0, getHeight() - 470);        // a taller deck: bigger waveforms (mostly the close-up)
    overview.setBounds (r.removeFromTop (40 + extra / 4));
    r.removeFromTop (4);
    zoom.setBounds (r.removeFromTop (72 + extra - extra / 4));
    r.removeFromTop (6);
    {
        auto g = r.removeFromTop (24);
        gridLabel.setBounds (g.removeFromLeft (34));
        beatOneButton.setBounds (g.removeFromLeft (54)); g.removeFromLeft (4);
        slideEarlier.setBounds (g.removeFromLeft (24)); slideLater.setBounds (g.removeFromLeft (24)); g.removeFromLeft (4);
        squeeze.setBounds (g.removeFromLeft (24)); widen.setBounds (g.removeFromLeft (24)); g.removeFromLeft (4);
        lockButton.setBounds (g.removeFromLeft (46)); g.removeFromLeft (4);
        autoButton.setBounds (g.removeFromLeft (46));
        jumpForward.setBounds (g.removeFromRight (30));
        jumpSizeButton.setBounds (g.removeFromRight (30));
        jumpBack.setBounds (g.removeFromRight (30));
    }
    r.removeFromTop (4);
    {
        auto st = r.removeFromTop (24);
        stemsLabel.setBounds (st.removeFromLeft (40));
        splitButton.setBounds (st.withWidth (110));        // in place of the stem buttons until there are stems
        const int w = st.getWidth() / Decks::numStems;
        static const int order[Decks::numStems] = { 0, 1, 3, 2, 4, 5 };   // drums bass vocals other guitar piano (as on the pads)
        for (int i = 0; i < Decks::numStems; ++i) stemButtons[order[i]].setBounds (st.removeFromLeft (w).reduced (1, 0));
    }
    r.removeFromTop (4);
    {
        auto cr = r.removeFromTop (24);
        auto loops = cr.removeFromRight (4 * 26 + 2);
        for (int l = 0; l < 4; ++l) loopButtons[l].setBounds (loops.removeFromLeft (26).reduced (1, 0));
        loopLabel.setBounds (cr.removeFromRight (40));
        cr.removeFromRight (2);
        const int w = cr.getWidth() / Decks::Deck::numHotCues;
        for (int c = 0; c < Decks::Deck::numHotCues; ++c) cueButtons[c].setBounds (cr.removeFromLeft (w).reduced (1, 0));
    }
    r.removeFromTop (8);
    r.removeFromBottom (6);

    pitch.setBounds (r.removeFromRight (26));
    r.removeFromRight (6);
    const int side = jmin (r.getHeight(), (int) (r.getWidth() * 0.5));
    platter.setBounds (r.removeFromLeft (side).withSizeKeepingCentre (side, side));
    r.removeFromLeft (8);
    const int rowH = jmin (44, (r.getHeight() - 12) / 4);
    auto row = [&] { auto x = r.removeFromTop (rowH); r.removeFromTop (4); return x; };
    auto r1 = row();
    cueButton.setBounds (r1.removeFromLeft (r1.getWidth() / 2 - 2)); r1.removeFromLeft (4); playButton.setBounds (r1);
    auto r2 = row();
    syncButton.setBounds (r2.removeFromLeft (r2.getWidth() / 2 - 2)); r2.removeFromLeft (4); keylockButton.setBounds (r2);
    auto r3 = row();
    const int w3 = (r3.getWidth() - 8) / 3;
    tapButton.setBounds (r3.removeFromLeft (w3)); r3.removeFromLeft (4);
    halfButton.setBounds (r3.removeFromLeft (w3)); r3.removeFromLeft (4);
    doubleButton.setBounds (r3);
    auto r4 = row();
    keyDown.setBounds (r4.removeFromLeft (28));
    keyUp.setBounds (r4.removeFromRight (28));
    keyLabel.setBounds (r4);
}

// ---- waveform: the whole track, or a close-up round the playhead with the beat grid

void DeckView::Wave::paint (Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (well());
    g.fillRoundedRectangle (r, 4.0f);
    auto& d = view.deck;
    if (view.peaks.empty() || view.trackSeconds <= 0.0) return;
    const double pos = d.posSec.load();
    const double span = zoomed ? 6.0 : view.trackSeconds;
    const double t0 = zoomed ? pos - span * 0.5 : 0.0;
    const float w = r.getWidth(), mid = r.getCentreY(), h = r.getHeight() * 0.46f;
    const double blocksPerSec = view.srcRate / peakBlock;
    const Colour col = view.deckColour();

    // beat grid (close-up)
    const double bpm = d.bpm.load();
    if (zoomed && bpm >= 20.0)
    {
        const double beat = 60.0 / bpm, off = d.beatOffset.load();
        for (double k = std::ceil ((t0 - off) / beat); ; k += 1.0)
        {
            const double t = off + k * beat;
            if (t > t0 + span) break;
            const float x = (float) ((t - t0) / span * w);
            const bool bar = (((long long) k % 4) + 4) % 4 == 0;
            g.setColour (text.withAlpha (bar ? 0.45f : 0.13f));
            g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            if (bar && k >= 0.0)
            {
                g.setColour (text.withAlpha (0.75f));
                g.setFont (Font (10.0f, Font::bold));
                g.drawText (String ((long long) (k / 4) + 1), (int) x + 2, (int) r.getY(), 30, 11, Justification::centredLeft);
            }
        }
    }
    for (int x = 0; x < (int) w; ++x)
    {
        const double ta = t0 + span * x / w, tb = t0 + span * (x + 1) / w;
        const int ba = (int) (ta * blocksPerSec), bb = jmax (ba + 1, (int) (tb * blocksPerSec));
        float mx = 0.0f;
        for (int b = jmax (0, ba); b < jmin (bb, (int) view.peaks.size()); ++b) mx = jmax (mx, view.peaks[(size_t) b]);
        if (mx <= 0.0f) continue;
        g.setColour (! zoomed && ta < pos ? col.withAlpha (0.45f) : col.withAlpha (0.9f));
        g.drawVerticalLine (x, mid - mx * h, mid + mx * h);
    }
    // the song's sections: a coloured band along the top, named; faintly tinted behind the waveform
    if (! view.sections.empty())
    {
        const float band = zoomed ? 14.0f : 13.0f;
        const auto& parts = view.sections;
        for (int i = 0; i < (int) parts.size(); ++i)
        {
            const double a = parts[(size_t) i].start, b = i + 1 < (int) parts.size() ? parts[(size_t) i + 1].start : view.trackSeconds;
            if (b < t0 || a > t0 + span) continue;
            const float x0 = (float) ((jmax (a, t0) - t0) / span * w), x1 = (float) ((jmin (b, t0 + span) - t0) / span * w);
            const Colour sc = SectionFinder::colour (parts[(size_t) i].label);
            g.setColour (sc.withAlpha (0.10f));
            g.fillRect (Rectangle<float> (x0, r.getY() + band, x1 - x0, r.getHeight() - band));
            g.setColour (sc.withAlpha (0.85f));
            g.fillRect (Rectangle<float> (x0, r.getY(), jmax (1.0f, x1 - x0 - 1.0f), band));
            const String full = SectionFinder::numberedName (parts, i);
            g.setColour (Colours::white);
            g.setFont (Font (10.0f, Font::bold));
            const int room = (int) (x1 - x0) - 4;
            const String label = Font (10.0f, Font::bold).getStringWidth (full) <= room ? full
                               : SectionFinder::shortName (parts[(size_t) i].label);
            if (Font (10.0f, Font::bold).getStringWidth (label) <= room)
                g.drawText (label, (int) x0 + 3, (int) r.getY(), room, (int) band, Justification::centredLeft);
        }
    }
    // the loop, shaded
    if (d.looping.load())
    {
        const double a = jmax (t0, d.loopIn.load()), b = jmin (t0 + span, d.loopOut.load());
        if (b > a)
        {
            g.setColour (Colour (0xff22aa44).withAlpha (0.22f));
            g.fillRect (Rectangle<float> ((float) ((a - t0) / span * w), r.getY(), (float) ((b - a) / span * w), r.getHeight()));
        }
    }
    // hot cues: a coloured line with its number
    for (int c = 0; c < Decks::Deck::numHotCues; ++c)
    {
        const double t = d.hotCue[c].load();
        if (t < 0.0 || t < t0 || t > t0 + span) continue;
        const float x = (float) ((t - t0) / span * w);
        const auto lc = Lights::cueColour (c);
        const Colour col (uint8 (lc.r * 2), uint8 (lc.g * 2), uint8 (lc.b * 2));
        g.setColour (col);
        g.fillRect (x - 0.75f, r.getY(), 1.5f, r.getHeight());
        g.fillRect (x, r.getBottom() - 11.0f, 10.0f, 11.0f);
        g.setColour (Colours::black);
        g.setFont (Font (9.5f, Font::bold));
        g.drawText (String (c + 1), (int) x, (int) r.getBottom() - 11, 10, 11, Justification::centred);
    }
    // cue marker and playhead
    const double cue = d.cue.load();
    if (cue >= t0 && cue <= t0 + span)
    {
        const float x = (float) ((cue - t0) / span * w);
        Path tri; tri.addTriangle (x - 5.0f, r.getY(), x + 5.0f, r.getY(), x, r.getY() + 7.0f);
        g.setColour (Colours::orange);
        g.fillPath (tri);
    }
    const float px = zoomed ? w * 0.5f : (float) (pos / span * w);
    g.setColour (Colours::white);
    g.fillRect (px - 1.0f, r.getY(), 2.0f, r.getHeight());
}

void DeckView::Wave::mouseDown (const MouseEvent& e)
{
    if (view.trackSeconds <= 0.0) return;
    if (! zoomed)
    {
        const double t = e.position.x / (double) getWidth() * view.trackSeconds;
        if (e.position.y < 14.0f && ! view.sections.empty())
        {   // the section band: to the start of that section (in time when playing)
            int i = 0;
            while (i + 1 < (int) view.sections.size() && view.sections[(size_t) i + 1].start <= t) ++i;
            view.page.focusDeck (view.index);
            view.deck.sectionGoto = i;
            return;
        }
        view.deck.seekReq = jlimit (0.0, view.trackSeconds, view.snapped (t));
        return;
    }
    dragLast = e.position.x;                            // close-up: grab the record by its waveform
    view.deck.hand = true;
}

void DeckView::Wave::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (view.trackSeconds <= 0.0) return;
    // down (or right) = later in the song; a wheel mouse: a step per notch; a trackpad: a step per bit of scrolling
    float d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : -w.deltaY;
    if (w.isReversed) d = -d;
    int steps = 0;
    if (! w.isSmooth) steps = d > 0.0f ? 1 : (d < 0.0f ? -1 : 0);
    else
    {
        wheelSum += d;
        steps = (int) (wheelSum / 0.15f);
        wheelSum -= (float) steps * 0.15f;
    }
    if (steps == 0) return;
    view.page.focusDeck (view.index);
    if (e.mods.isCommandDown() && ! view.sections.empty()) { view.proc.decks.sectionJump (view.index, steps); return; }   // Ctrl: a section a notch
    view.proc.decks.search (view.index, steps * (e.mods.isShiftDown() ? Decks::Grid::beatsPerBar : 1));
}

void DeckView::Wave::mouseDrag (const MouseEvent& e)
{
    if (view.trackSeconds <= 0.0) return;
    if (! zoomed) { mouseDown (e); return; }
    const double dx = e.position.x - dragLast;
    dragLast = e.position.x;
    view.deck.move (-dx / getWidth() * 6.0);            // pull the waveform left = the record moves on
}

void DeckView::Wave::mouseUp (const MouseEvent&)
{
    if (zoomed) view.deck.hand = false;
}

// ---- the platter

void DeckView::Platter::paint (Graphics& g)
{
    auto& d = view.deck;
    const double pos = d.posSec.load();
    const float angle = (float) (pos / Scratch::secondsPerTurn * MathConstants<double>::twoPi);
    const float progress = view.trackSeconds > 0.0 ? (float) jlimit (0.0, 1.0, pos / view.trackSeconds) : 0.0f;
    ScratchPanel::drawRecord (g, getLocalBounds().toFloat().reduced (2.0f), angle, view.deckColour(), progress);
}

void DeckView::Platter::mouseDown (const MouseEvent& e)
{
    const auto c = getLocalBounds().toFloat().getCentre();
    if (c.getDistanceFrom (e.position) > getWidth() * 0.5f || view.deck.track() == nullptr) return;
    const auto dl = e.position - c;
    lastAngle = std::atan2 (dl.y, dl.x);
    dragging = true;
    view.deck.hand = true;
}

void DeckView::Platter::mouseDrag (const MouseEvent& e)
{
    if (! dragging) return;
    const auto dl = e.position - getLocalBounds().toFloat().getCentre();
    if (dl.getDistanceFromOrigin() < 8.0f) return;
    const double a = std::atan2 (dl.y, dl.x);
    double delta = a - lastAngle;
    if (delta > MathConstants<double>::pi) delta -= MathConstants<double>::twoPi;
    if (delta < -MathConstants<double>::pi) delta += MathConstants<double>::twoPi;
    lastAngle = a;
    view.deck.move (delta / MathConstants<double>::twoPi * Scratch::secondsPerTurn);
}

void DeckView::Platter::mouseUp (const MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    view.deck.hand = false;
}

// ------------------------------------------------------------------------------- page

DecksPage::DecksPage (EditorContext& c) : ctx (c), proc (c.getProc())
{
    for (int i = 0; i < Decks::numDecks; ++i)
    {
        deckViews[i] = std::make_unique<DeckView> (*this, ctx, i);
        addAndMakeVisible (*deckViews[i]);

        auto& v = volume[i];
        v.setSliderStyle (Slider::LinearVertical);
        v.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        v.setRange (0.0, 1.0, 0.001);
        v.setValue (proc.decks.deck[i].volume.load(), dontSendNotification);
        v.setColour (Slider::trackColourId, i == 0 ? zoneCyan : zoneYellow);
        v.onValueChange = [this, i] { proc.decks.deck[i].volume = (float) volume[i].getValue(); };
        addAndMakeVisible (v);

        auto& f = filter[i];
        f.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
        f.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
        f.setRange (-1.0, 1.0, 0.001);
        f.setValue (proc.decks.deck[i].filter.load(), dontSendNotification);
        f.setDoubleClickReturnValue (true, 0.0);
        f.setColour (Slider::rotarySliderFillColourId, i == 0 ? zoneCyan : zoneYellow);
        f.setTooltip ("Filter: left takes the highs away, right takes the lows away. Double-click: off");
        f.onValueChange = [this, i] { proc.decks.deck[i].filter = (float) filter[i].getValue(); };
        addAndMakeVisible (f);
    }
    crossfader.setSliderStyle (Slider::LinearHorizontal);
    crossfader.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    crossfader.setRange (0.0, 1.0, 0.001);
    crossfader.setValue (proc.decks.crossfader.load(), dontSendNotification);
    crossfader.setDoubleClickReturnValue (true, 0.5);
    crossfader.setColour (Slider::thumbColourId, Colours::white);
    crossfader.setTooltip ("Crossfader: A on the left, B on the right. Double-click: middle");
    crossfader.onValueChange = [this] { proc.decks.crossfader = (float) crossfader.getValue(); };
    addAndMakeVisible (crossfader);

    for (auto* b : { &curveButton, &masterTap, &masterDown, &masterUp, &folderButton, &fitsAButton, &fitsBButton, &toA, &toB, &quantizeButton, &padMixerButton, &controllerButton })
    {
        styleButton (*b);
        addAndMakeVisible (b);
    }
    curveButton.setTooltip ("Crossfader curve. Smooth: for blending. Scratch: a sharp cut at the ends, for cutting");
    curveButton.onClick = [this]
    {
        proc.decks.scratchCurve = ! proc.decks.scratchCurve.load();
        curveButton.setButtonText (proc.decks.scratchCurve.load() ? "Scratch" : "Smooth");
    };
    curveButton.setButtonText (proc.decks.scratchCurve.load() ? "Scratch" : "Smooth");   // as saved
    quantizeButton.setTooltip ("Cues and clicks on the waveform land on the beat grid");
    padMixerButton.setTooltip ("Turn the TempoPAD into a mixer: a fader per column (A volume, filter, vocals, music, then B), "
                               "the crossfader on the bottom row. Also the top-right pad of the third row; the bottom-right pad goes back");
    padMixerButton.onClick = [this] { proc.mixerView = ! proc.mixerView.load(); padMixerButton.setToggleState (proc.mixerView.load(), dontSendNotification); };
    controllerButton.setTooltip ("Teach your controller: jog wheels (with their touch sensors), Cut, search and section knobs, "
                                 "for the deck you last clicked or for deck A and deck B each. The mouse wheel over a waveform moves a beat per notch, a bar with Shift");
    controllerButton.onClick = [this] { ScratchPanel::showControllerMenu (ctx, controllerButton, {}); };
    quantizeButton.setToggleState (proc.decks.quantize.load(), dontSendNotification);
    quantizeButton.onClick = [this] { proc.decks.quantize = ! proc.decks.quantize.load(); quantizeButton.setToggleState (proc.decks.quantize.load(), dontSendNotification); };
    masterTap.setTooltip ("Tap the master tempo (the decks' and the sequencer's)");
    masterTap.onClick = [this] { tapMaster (Time::getMillisecondCounterHiRes() * 0.001); };
    masterDown.onClick = [this] { proc.internalBpm = jmax (40.0, std::round (proc.internalBpm.load()) - 1.0); };
    masterUp.onClick = [this] { proc.internalBpm = jmin (250.0, std::round (proc.internalBpm.load()) + 1.0); };
    styleLabel (masterLabel, 15.0f, text);
    masterLabel.setJustificationType (Justification::centred);
    masterLabel.setFont (Font (15.0f, Font::bold));
    styleLabel (mixLabel, 10.5f);
    mixLabel.setJustificationType (Justification::centred);
    mixLabel.setText ("A                    B", dontSendNotification);
    addAndMakeVisible (masterLabel);
    addAndMakeVisible (mixLabel);

    // finder
    folderButton.setTooltip ("Pick the folder of songs to look through (its subfolders too)");
    folderButton.onClick = [this]
    {
        chooser = std::make_unique<FileChooser> ("Folder of songs", library.getFolder().isDirectory() ? library.getFolder()
                                                                                                     : File::getSpecialLocation (File::userMusicDirectory));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                              [this] (const FileChooser& fc) { if (fc.getResult().isDirectory()) setLibraryFolder (fc.getResult()); });
    };
    fitsAButton.setTooltip ("Only tracks that mix with deck A: a tempo within 6 % (or half / double) and a key that fits");
    fitsBButton.setTooltip ("Only tracks that mix with deck B: a tempo within 6 % (or half / double) and a key that fits");
    fitsAButton.onClick = [this] { setFits (fits == fitsA ? fitsOff : fitsA); };
    fitsBButton.onClick = [this] { setFits (fits == fitsB ? fitsOff : fitsB); };
    toA.onClick = [this] { if (const int r = table.getSelectedRow(); isPositiveAndBelow (r, (int) shown.size())) loadTrack (0, shown[(size_t) r].file); };
    toB.onClick = [this] { if (const int r = table.getSelectedRow(); isPositiveAndBelow (r, (int) shown.size())) loadTrack (1, shown[(size_t) r].file); };
    search.setTextToShowWhenEmpty ("Search tracks", muted);
    search.setColour (TextEditor::backgroundColourId, well());
    search.setColour (TextEditor::textColourId, text);
    search.setColour (TextEditor::outlineColourId, line);
    search.onTextChange = [this] { refreshList(); if (mashupMode) refreshPairs (300); };   // once the typing pauses
    addAndMakeVisible (search);
    styleLabel (status, 11.0f);
    addAndMakeVisible (status);

    auto& hd = table.getHeader();
    hd.addColumn ("Track", 1, 300, 80, -1, TableHeaderComponent::defaultFlags);
    hd.addColumn ("BPM", 2, 64, 40, 100, TableHeaderComponent::defaultFlags);
    hd.addColumn ("Key", 3, 84, 40, 140, TableHeaderComponent::defaultFlags);
    hd.addColumn ("Time", 4, 56, 40, 100, TableHeaderComponent::defaultFlags);
    hd.addColumn ("Mixes with", 5, 84, 40, 140, TableHeaderComponent::defaultFlags);
    hd.setStretchToFitActive (true);
    hd.setColour (TableHeaderComponent::backgroundColourId, panel.brighter (0.05f));
    hd.setColour (TableHeaderComponent::textColourId, text);
    table.setColour (ListBox::backgroundColourId, well());
    table.setRowHeight (22);
    table.setMultipleSelectionEnabled (false);
    addAndMakeVisible (table);

    // mashups
    mashupsButton.setTooltip ("Show the best pairs of tracks for a mashup: tempos within 8 % (counting half / double time) and keys that fit, best first");
    mashupsButton.setClickingTogglesState (false);
    mashupsButton.onClick = [this] { setMashupMode (! mashupMode); };
    tryButton.setTooltip ("Put the selected pair on the decks: A on deck A, B on deck B, both synced at A's tempo with keylock, "
                          "B's key moved to fit and B's vocals muted (once its stems are split). Double-click a pair does the same");
    tryButton.onClick = [this] { tryPair (pairTable.getSelectedRow()); };
    for (auto* b : { &mashupsButton, &tryButton }) { styleButton (*b); addAndMakeVisible (b); }
    {
        auto& ph = pairTable.getHeader();
        ph.addColumn ("Match", 1, 58, 40, 80, TableHeaderComponent::notSortable);
        ph.addColumn ("Track A (vocals)", 2, 260, 80, -1, TableHeaderComponent::notSortable);
        ph.addColumn ("Track B (music)", 3, 260, 80, -1, TableHeaderComponent::notSortable);
        ph.addColumn ("Tempo", 4, 130, 60, 200, TableHeaderComponent::notSortable);
        ph.addColumn ("Keys", 5, 130, 60, 200, TableHeaderComponent::notSortable);
        ph.setStretchToFitActive (true);
        ph.setColour (TableHeaderComponent::backgroundColourId, panel.brighter (0.05f));
        ph.setColour (TableHeaderComponent::textColourId, text);
        pairTable.setColour (ListBox::backgroundColourId, well());
        pairTable.setRowHeight (22);
        addChildComponent (pairTable);
        tryButton.setVisible (false);
    }

    if (library.getFolder().isDirectory()) library.setFolder (library.getFolder());   // look for anything new
    refreshList();
}

DecksPage::~DecksPage()
{
    proc.decks.focus = -1;
    proc.decksView = false;
    closing = true;                                     // a section search (or a pair search) stops at its next step
    pairJobs.removeAllJobs (true, 20000);
    analyser.removeAllJobs (true, 20000);
    loader.removeAllJobs (true, 20000);
}

void DecksPage::findSections (int d)
{
    auto& dk = proc.decks.deck[d];
    auto t = dk.track();
    auto stems = dk.stems();
    if (t == nullptr || stems == nullptr) return;
    const File trackFile = t->file;
    const double bpm = dk.bpm.load(), offset = dk.beatOffset.load();
    auto* view = deckViews[d].get();
    view->sectionProgress = 0.0f;
    SafePointer<DecksPage> safe (this);
    analyser.addJob ([this, d, stems, trackFile, bpm, offset, view, safe]
    {
        auto parts = SectionFinder::find (*stems, bpm, offset, [this, view] (float p)
        {
            view->sectionProgress = p;
            return ! closing.load();
        });
        if (closing.load()) return;
        MessageManager::callAsync ([safe, d, parts, trackFile]
        {
            if (safe == nullptr) return;
            auto& v = *safe->deckViews[d];
            v.sectionProgress = -1.0f;
            if (parts.empty()) { v.say ("Couldn't find this track's sections"); return; }
            safe->library.rememberSections (trackFile, parts);
            auto& dk = safe->proc.decks.deck[d];
            if (dk.track() != nullptr && dk.track()->file == trackFile)
            {
                v.setSections (parts);
                v.say ("Found " + String ((int) parts.size()) + " sections");
            }
        });
    });
}

void DecksPage::visibilityChanged()
{
    // (the TempoPAD's deck rows: the editor decides, by which window was used last)
    if (isVisible()) { proc.decks.focus = focus; startTimerHz (30); }
    else { proc.decks.focus = -1; stopTimer(); for (auto& d : proc.decks.deck) d.hand = false; }
}

void DecksPage::focusDeck (int d)
{
    if (focus == d) return;
    focus = d;
    if (isVisible()) proc.decks.focus = d;
    for (auto& v : deckViews) v->repaint();
}

void DecksPage::saveGrid (int d)
{
    auto& dk = proc.decks.deck[d];
    auto t = dk.track();
    if (t == nullptr) return;
    Decks::Analysis a;
    a.bpm = dk.bpm.load() / tempoMul[d]; a.beatOffset = dk.beatOffset.load(); a.key = dk.trackKey.load();
    library.remember (t->file, a, t->audio.getNumSamples() / t->sampleRate, dk.gridLocked.load());
    library.flush();
}

void DecksPage::redetectGrid (int d)
{
    auto t = proc.decks.deck[d].track();
    if (t == nullptr) return;
    loader.addJob ([this, d, t, safe = Component::SafePointer<DecksPage> (this)]
    {
        const auto a = Decks::analyse (*t);
        MessageManager::callAsync ([safe, d, t, a]
        {
            if (safe == nullptr) return;
            auto& dk = safe->proc.decks.deck[d];
            auto& v = *safe->deckViews[d];
            if (dk.track() != t) return;                    // another track went on meanwhile
            if (a.bpm < 20.0) { v.say ("Couldn't find a steady beat: play it and TAP along"); return; }
            dk.bpm = a.bpm;
            dk.beatOffset = a.beatOffset;
            safe->tempoSetByHand (d);
            v.gridEdited();
            v.say ("Tempo worked out again: " + String (a.bpm, 2) + " BPM");
        });
    });
}

void DecksPage::splitStems (int d)
{
    auto t = proc.decks.deck[d].track();
    if (t == nullptr) return;
    auto& v = *deckViews[d];
    SafePointer<DecksPage> safe (this);
    const File trackFile = t->file;
    const bool started = ctx.splitStemsThen (t, [safe, d, trackFile] (const Array<File>& stems)
    {
        if (safe == nullptr) return;
        safe->deckViews[d]->splitting = false;
        safe->library.rememberStems (trackFile, stems);
        safe->library.changes.fetch_add (1);
        safe->loadStems (d, stems);
        safe->deckViews[d]->stemsChanged();
    });
    if (! started) { v.say ("Splitting stems needs the Windows version of FlipKit64"); return; }
    v.splitting = true;
    v.stemsChanged();
}

void DecksPage::loadStems (int d, const Array<File>& files)
{
    if (files.size() != Decks::numStems) return;
    auto t = proc.decks.deck[d].track();
    if (t == nullptr) return;
    const File trackFile = t->file;
    loader.addJob ([this, d, files, trackFile, safe = Component::SafePointer<DecksPage> (this)]
    {
        auto set = std::make_shared<Decks::StemSet>();
        for (int s = 0; s < Decks::numStems; ++s)
            if ((set->stem[s] = proc.readTrack (files[s])) == nullptr) return;
        MessageManager::callAsync ([safe, d, set, trackFile]
        {
            if (safe == nullptr) return;
            auto& dk = safe->proc.decks.deck[d];
            if (dk.track() == nullptr || dk.track()->file != trackFile) return;   // another track went on meanwhile
            for (auto& on : dk.stemOn) on = true;
            dk.setStems (set);
            safe->deckViews[d]->stemsChanged();
            std::vector<SectionFinder::Part> known;
            if (! safe->library.sectionsFor (trackFile, known)) safe->findSections (d);   // the stems are what it needs
        });
    });
}

void DecksPage::setLibraryFolder (const File& f)
{
    library.setFolder (f);
    refreshList();
}

void DecksPage::setFits (int which)
{
    fits = which;
    fitsAButton.setToggleState (fits == fitsA, dontSendNotification);
    fitsBButton.setToggleState (fits == fitsB, dontSendNotification);
    refreshList();
}

void DecksPage::loadTrack (int d, const File& file)
{
    if (! isPositiveAndBelow (d, Decks::numDecks) || ! file.existsAsFile()) return;
    auto& view = *deckViews[d];
    view.loading = true;
    view.title.setText ("Loading " + file.getFileNameWithoutExtension() + "...", dontSendNotification);
    focusDeck (d);
    loader.addJob ([this, d, file, safe = Component::SafePointer<DecksPage> (this)]
    {
        auto s = proc.readTrack (file);
        Decks::Analysis a;
        double secs = 0.0;
        bool locked = false;
        if (s != nullptr && ! library.cached (file, a, secs, &locked))
        {
            a = Decks::analyse (*s);
            library.remember (file, a, s->audio.getNumSamples() / s->sampleRate);
        }
        MessageManager::callAsync ([safe, d, s, a, file, locked]
        {
            if (safe == nullptr) return;
            auto& v = *safe->deckViews[d];
            v.loading = false;
            if (s == nullptr) { v.title.setText ("Couldn't read " + file.getFileName(), dontSendNotification); return; }
            auto& dk = safe->proc.decks.deck[d];
            dk.bpm = a.bpm;
            dk.beatOffset = a.beatOffset;
            dk.trackKey = a.key;
            dk.gridLocked = locked;
            {
                const auto cues = safe->library.cuesFor (file);
                for (int c = 0; c < Decks::Deck::numHotCues; ++c) dk.hotCue[c] = cues[(size_t) c];
                safe->savedCues[d] = cues;
                safe->savedCuesFor[d] = file;
                safe->proc.decks.exitLoop (d);
            }
            dk.key = 0;
            dk.cue = 0.0;
            dk.setTrack (s);
            safe->tempoMul[d] = 1.0;
            if (auto& pt = safe->pendingTry[d]; pt.file == file)    // "Try it": this deck's part of the mashup
            {
                if (dk.bpm.load() >= 20.0) { dk.bpm = dk.bpm.load() * pt.tempoMul; safe->tempoMul[d] = pt.tempoMul; }   // counted at double / half time (not saved)
                dk.key = pt.keyShift;
                dk.keylock = true;
                dk.sync = dk.bpm.load() >= 20.0;
                for (int st = 0; st < Decks::numStems; ++st) dk.stemOn[st] = ! (pt.muteVocals && st == Decks::vocals);
                pt = {};
                v.refreshButtons();
                v.stemsChanged();
            }
            v.trackChanged();
            safe->refreshList();
            if (auto stems = safe->library.stemsFor (file); ! stems.isEmpty()) safe->loadStems (d, stems);   // split before: back they come
        });
    });
}

bool DecksPage::fitsDeck (const TrackLibrary::Entry& e, int d) const
{
    const auto& dk = proc.decks.deck[d];
    if (dk.track() == nullptr) return false;
    const double t = dk.tempoNow.load() > 0.0 ? dk.tempoNow.load() : dk.bpm.load();
    const int k = playedKey (dk);
    const bool tempoOk = t < 20.0 || Decks::tempoFits (e.bpm, t);
    const bool keyOk = k < 0 || Decks::keysFit (e.key, k);
    return tempoOk && keyOk && (t >= 20.0 || k >= 0);
}

void DecksPage::refreshList()
{
    auto all = library.snapshot();
    const auto q = search.getText().trim();
    shown.clear();
    for (auto& e : all)
    {
        if (q.isNotEmpty() && ! e.name.containsIgnoreCase (q)) continue;
        if (fits == fitsA && ! fitsDeck (e, 0)) continue;
        if (fits == fitsB && ! fitsDeck (e, 1)) continue;
        shown.push_back (e);
    }
    const int col = sortCol;
    const bool fwd = sortForwards;
    std::stable_sort (shown.begin(), shown.end(), [col, fwd] (const TrackLibrary::Entry& a, const TrackLibrary::Entry& b)
    {
        auto lt = [&] (const TrackLibrary::Entry& x, const TrackLibrary::Entry& y)
        {
            switch (col)
            {
                case 2: return x.bpm < y.bpm;
                case 3: { const int cx = Decks::camelotNumber (x.key) * 2 + (x.key >= 12 ? 0 : 1),
                                    cy = Decks::camelotNumber (y.key) * 2 + (y.key >= 12 ? 0 : 1); return cx < cy; }
                case 4: return x.seconds < y.seconds;
                default: return x.name.compareNatural (y.name) < 0;
            }
        };
        return fwd ? lt (a, b) : lt (b, a);
    });
    table.updateContent();
    table.repaint();
}

void DecksPage::sortOrderChanged (int col, bool forwards)
{
    sortCol = col; sortForwards = forwards;
    refreshList();
}

void DecksPage::cellDoubleClicked (int row, int, const MouseEvent&)
{
    if (isPositiveAndBelow (row, (int) shown.size())) loadTrack (focus, shown[(size_t) row].file);
}

var DecksPage::getDragSourceDescription (const SparseSet<int>& rows)
{
    if (rows.isEmpty() || ! isPositiveAndBelow (rows[0], (int) shown.size())) return {};
    return trackDragPrefix + shown[(size_t) rows[0]].file.getFullPathName();
}

void DecksPage::paintRowBackground (Graphics& g, int row, int w, int h, bool selected)
{
    if (selected) { g.fillAll (accent.withAlpha (0.35f)); return; }
    if (row % 2) g.fillAll (Colours::white.withAlpha (0.03f));
    ignoreUnused (w, h);
}

void DecksPage::paintCell (Graphics& g, int row, int col, int w, int h, bool)
{
    if (! isPositiveAndBelow (row, (int) shown.size())) return;
    const auto& e = shown[(size_t) row];
    String s;
    Colour c = text;
    switch (col)
    {
        case 1: s = e.name; break;
        case 2: s = e.analysed ? (e.bpm >= 20.0 ? String (e.bpm, 1) : String ("?")) : String ("..."); break;
        case 3: s = e.analysed ? (e.key >= 0 ? Decks::camelot (e.key) + "  " + Decks::keyName (e.key) : String ("?")) : String ("..."); break;
        case 4: s = e.seconds > 0.0 ? timeText (e.seconds) : String(); break;
        case 5:
        {
            const bool a = fitsDeck (e, 0), b = fitsDeck (e, 1);
            s = String (a ? "A " : "") + (b ? "B" : "");
            c = Colours::limegreen;
            break;
        }
        default: break;
    }
    if (e.failed) c = muted;
    g.setColour (c);
    g.setFont (Font (12.5f, col == 5 ? Font::bold : Font::plain));
    g.drawText (s, 6, 0, w - 8, h, col == 1 ? Justification::centredLeft : Justification::centred, true);
}

void DecksPage::tapMaster (double seconds)
{
    if (masterTaps.tap (seconds))
        proc.internalBpm = jlimit (40.0, 250.0, std::round (masterTaps.bpm() * 10.0) / 10.0);
}

void DecksPage::timerCallback()
{
    // the TempoPAD's TAP pad: the deck you last clicked, or the master tempo
    for (PadRomplerProcessor::PadTap t; proc.padTaps.pop (t);)
    {
        if (isPositiveAndBelow (t.deck, Decks::numDecks)) deckViews[t.deck]->doTap (t.time);
        else tapMaster (t.time);
    }
    for (auto& v : deckViews) v->tick();
    // master tempo: LUNA's when it plays, otherwise FlipKit's own
    const bool host = proc.hostPlaying.load();
    masterLabel.setText (String (host ? proc.hostBpm.load() : proc.internalBpm.load(), 1) + " BPM" + (host ? "  (LUNA)" : ""),
                         dontSendNotification);
    masterDown.setEnabled (! host); masterUp.setEnabled (! host); masterTap.setEnabled (! host);
    // the pad mixer moves these too: follow it (unless the mouse is on them)
    padMixerButton.setToggleState (proc.mixerView.load(), dontSendNotification);
    auto follow = [] (Slider& s, double v) { if (! s.isMouseButtonDown() && std::abs (s.getValue() - v) > 1.0e-4) s.setValue (v, dontSendNotification); };
    for (int i = 0; i < Decks::numDecks; ++i)
    {
        follow (volume[i], proc.decks.deck[i].volume.load());
        follow (filter[i], proc.decks.deck[i].filter.load());
    }
    follow (crossfader, proc.decks.crossfader.load());
    // hot cues set (from here or the pads) are remembered with the track
    for (int d = 0; d < Decks::numDecks; ++d)
    {
        auto t = proc.decks.deck[d].track();
        if (t == nullptr) continue;
        std::array<double, 8> now;
        for (int c = 0; c < 8; ++c) now[(size_t) c] = proc.decks.deck[d].hotCue[c].load();
        if (t->file == savedCuesFor[d] && now == savedCues[d]) continue;
        if (t->file != savedCuesFor[d]) { savedCuesFor[d] = t->file; savedCues[d] = now; continue; }   // just loaded elsewhere
        savedCues[d] = now;
        library.rememberCues (t->file, now);
    }
    // finder
    if (const int ch = library.changes.load(); ch != seenChanges)
    {   // (while a folder is being analysed this changes all the time: the pairs follow a few seconds behind)
        seenChanges = ch; refreshList();
        if (mashupMode && pairsDueAt == 0) refreshPairs (library.busy() ? 4000 : 300);
    }
    if (pairsDueAt != 0 && Time::getMillisecondCounter() >= pairsDueAt && pairJobs.getNumJobs() == 0) startPairs();
    const int done = library.progressDone(), total = library.progressTotal();
    const String folderName = library.getFolder().isDirectory() ? library.getFolder().getFileName() : String ("no folder yet");
    status.setText (library.busy() && total > 0 && done < total ? "Working out tempo and key: " + String (done) + " of " + String (total)
                    : mashupMode && mashupStatus.isNotEmpty() ? mashupStatus
                    : folderName + ": " + String ((int) shown.size()) + (fits != fitsOff || search.getText().isNotEmpty() ? " matching" : "") + " tracks",
                    dontSendNotification);
    repaint (mixerArea);
}

void DecksPage::paint (Graphics& g)
{
    g.setColour (panel);
    g.fillRoundedRectangle (mixerArea.toFloat(), 8.0f);
    g.fillRoundedRectangle (finderArea.toFloat(), 8.0f);
    g.setColour (muted);
    g.setFont (Font (11.0f, Font::bold));
    g.drawText ("MASTER", mixerArea.reduced (8, 6).removeFromTop (14), Justification::centred);
    g.drawText ("TRACKS", finderArea.reduced (12, 8).removeFromTop (14), Justification::centredLeft);
    // level meters beside the volume faders
    for (int i = 0; i < Decks::numDecks; ++i)
    {
        const auto vb = volume[i].getBounds().toFloat();
        const auto m = Rectangle<float> (i == 0 ? vb.getX() - 7.0f : vb.getRight() + 2.0f, vb.getY() + 6.0f, 5.0f, vb.getHeight() - 12.0f);
        g.setColour (well());
        g.fillRect (m);
        const float lv = jlimit (0.0f, 1.0f, proc.decks.deck[i].level.load());
        g.setColour (lv > 0.95f ? Colours::red : (i == 0 ? zoneCyan : zoneYellow));
        g.fillRect (m.withTop (m.getBottom() - m.getHeight() * lv));
    }
    g.setColour (muted);
    g.setFont (Font (10.5f));
    for (int i = 0; i < Decks::numDecks; ++i)
        g.drawText (String ("FILTER ") + String::charToString ((juce_wchar) ('A' + i)), filter[i].getBounds().translated (0, filter[i].getHeight() - 2).withHeight (14),
                    Justification::centred);
}

void DecksPage::resized()
{
    auto r = getLocalBounds();
    // on a big window (a monitor of its own) the decks grow, and their waveforms with them
    auto top = r.removeFromTop (r.getHeight() > 860 ? (int) (r.getHeight() * 0.62) : jmin (480, (int) (r.getHeight() * 0.67)));
    r.removeFromTop (10);
    finderArea = r;
    const int mixW = 150;
    const int deckW = (top.getWidth() - mixW - 20) / 2;
    deckViews[0]->setBounds (top.removeFromLeft (deckW));
    top.removeFromLeft (10);
    mixerArea = top.removeFromLeft (mixW);
    top.removeFromLeft (10);
    deckViews[1]->setBounds (top);

    auto m = mixerArea.reduced (10, 8);
    m.removeFromTop (16);
    masterLabel.setBounds (m.removeFromTop (22));
    auto mt = m.removeFromTop (24);
    masterDown.setBounds (mt.removeFromLeft (28));
    masterUp.setBounds (mt.removeFromRight (28));
    mt.reduce (4, 0);
    masterTap.setBounds (mt);
    m.removeFromTop (6);
    padMixerButton.setBounds (m.removeFromTop (24));
    m.removeFromTop (4);
    controllerButton.setBounds (m.removeFromTop (24));
    m.removeFromTop (8);
    auto fl = m.removeFromTop (56);
    filter[0].setBounds (fl.removeFromLeft (fl.getWidth() / 2).withSizeKeepingCentre (44, 44).withY (fl.getY()));
    filter[1].setBounds (fl.withSizeKeepingCentre (44, 44).withY (fl.getY()));
    m.removeFromTop (8);
    auto bottom = m.removeFromBottom (24);
    quantizeButton.setBounds (bottom.removeFromRight (bottom.getWidth() / 2 + 6).reduced (2, 0));
    curveButton.setBounds (bottom.reduced (2, 0));
    m.removeFromBottom (4);
    mixLabel.setBounds (m.removeFromBottom (14));
    crossfader.setBounds (m.removeFromBottom (28));
    m.removeFromBottom (6);
    const int half = m.getWidth() / 2;
    volume[0].setBounds (m.withWidth (half).withSizeKeepingCentre (30, m.getHeight()).translated (6, 0));
    volume[1].setBounds (m.withTrimmedLeft (half).withSizeKeepingCentre (30, m.getHeight()).translated (-6, 0));

    auto f = finderArea.reduced (10, 8);
    auto head = f.removeFromTop (26);
    head.removeFromLeft (58);
    folderButton.setBounds (head.removeFromLeft (80)); head.removeFromLeft (8);
    mashupsButton.setBounds (head.removeFromLeft (84)); head.removeFromLeft (8);
    {
        auto loadArea = head.removeFromRight (172);
        tryButton.setBounds (loadArea);
        toB.setBounds (loadArea.removeFromRight (84)); loadArea.removeFromRight (4);
        toA.setBounds (loadArea);
    }
    head.removeFromRight (10);
    fitsBButton.setBounds (head.removeFromRight (64)); head.removeFromRight (4);
    fitsAButton.setBounds (head.removeFromRight (64)); head.removeFromRight (10);
    search.setBounds (head.removeFromRight (jmin (180, head.getWidth() / 2)));
    head.removeFromRight (8);
    status.setBounds (head);
    f.removeFromTop (6);
    table.setBounds (f);
    pairTable.setBounds (f);
}

// ------------------------------------------------------------------------------- mashups

std::vector<DecksPage::Pair> DecksPage::findPairs (const std::vector<TrackLibrary::Entry>& tracks, const String& query, int maxPairs,
                                                   const std::function<bool()>& stop)
{
    struct T { const TrackLibrary::Entry* e; String lower; bool matches; };
    std::vector<T> ok;                                  // analysed tracks, in the library's order
    const auto q = query.trim();
    for (auto& e : tracks)
        if (e.analysed && e.bpm >= 20.0 && isPositiveAndBelow (e.key, 24))
            ok.push_back ({ &e, e.name.toLowerCase(), q.isEmpty() || e.name.containsIgnoreCase (q) });
    if (ok.size() < 2 || maxPairs <= 0) return {};

    // which keys can go together at all (B moved up to 2 semitones): checked before anything else
    bool keysCan[24][24];
    for (int a = 0; a < 24; ++a)
        for (int b = 0; b < 24; ++b) { Decks::MashupFit f; keysCan[a][b] = Decks::mashupFit (120.0, a, 120.0, b, f); }

    // by tempo, so each track only meets the ones within 8 % (counting half / double time)
    std::vector<std::pair<double, int>> byTempo;
    byTempo.reserve (ok.size());
    for (int i = 0; i < (int) ok.size(); ++i) byTempo.push_back ({ ok[(size_t) i].e->bpm, i });
    std::sort (byTempo.begin(), byTempo.end());

    // the best maxPairs so far: a heap with the worst on top (higher score, then less stretch, then library order)
    struct Cand { float score; double stretch; int a, b; bool swapped; Decks::MashupFit fit; };
    auto better = [] (const Cand& x, const Cand& y)         // one consistent order: score to 0.01, then less stretch, then library order
    {
        const auto sx = std::lround (x.score * 100.0f), sy = std::lround (y.score * 100.0f);
        if (sx != sy) return sx > sy;
        if (std::abs (x.stretch) != std::abs (y.stretch)) return std::abs (x.stretch) < std::abs (y.stretch);
        return std::make_pair (x.a, x.b) < std::make_pair (y.a, y.b);
    };
    std::vector<Cand> best;
    best.reserve ((size_t) maxPairs + 1);

    const double lo = 1.0 / (1.0 + Decks::mashupMaxStretch), hi = 1.0 / (1.0 - Decks::mashupMaxStretch);
    for (int i = 0; i < (int) ok.size(); ++i)
    {
        if ((i & 255) == 0 && stop && stop()) return {};
        const auto& A = ok[(size_t) i];
        for (double mul : { 1.0, 2.0, 0.5 })
        {
            // B's tempo x mul within 8 % of A's: bpmA / bpmB / mul - 1 in [-0.08, 0.08]
            const double from = A.e->bpm * lo / mul - 1.0e-9, to = A.e->bpm * hi / mul + 1.0e-9;
            auto it = std::lower_bound (byTempo.begin(), byTempo.end(), std::make_pair (from, -1));
            for (; it != byTempo.end() && it->first <= to; ++it)
            {
                const int j = it->second;
                if (j <= i) continue;                   // each pair once, A first in the library's order
                const auto& B = ok[(size_t) j];
                if (! keysCan[A.e->key][B.e->key] && ! keysCan[B.e->key][A.e->key]) continue;
                if (q.isNotEmpty() && ! A.matches && ! B.matches) continue;
                Decks::MashupFit f;
                if (! Decks::mashupFit (A.e->bpm, A.e->key, B.e->bpm, B.e->key, f) || f.score < 50.0f) continue;
                if (A.e->file == B.e->file || A.lower == B.lower) continue;
                Cand c { f.score, f.stretch, i, j, false, f };
                // A is the one searched for, when a search names only one of them
                if (q.isNotEmpty() && ! A.matches && B.matches)
                {
                    Decks::MashupFit g;
                    if (Decks::mashupFit (B.e->bpm, B.e->key, A.e->bpm, A.e->key, g)) c = { g.score, g.stretch, i, j, true, g };
                }
                if ((int) best.size() < maxPairs) { best.push_back (c); std::push_heap (best.begin(), best.end(), better); }
                else if (better (c, best.front()))
                {
                    std::pop_heap (best.begin(), best.end(), better);
                    best.back() = c;
                    std::push_heap (best.begin(), best.end(), better);
                }
            }
        }
    }
    std::sort (best.begin(), best.end(), better);
    std::vector<Pair> out;
    out.reserve (best.size());
    for (auto& c : best)
    {
        const auto& a = *ok[(size_t) c.a].e;
        const auto& b = *ok[(size_t) c.b].e;
        out.push_back (c.swapped ? Pair { b, a, c.fit } : Pair { a, b, c.fit });
    }
    return out;
}

void DecksPage::refreshPairs (int delayMs)
{
    ++pairGeneration;                                   // whatever is searching now is out of date
    pairsDueAt = jmax (1u, Time::getMillisecondCounter() + (uint32) jmax (0, delayMs));
}

void DecksPage::startPairs()
{
    // in the background: on the message thread, a big library would freeze FlipKit64
    pairsDueAt = 0;
    const int gen = ++pairGeneration;
    auto all = std::make_shared<std::vector<TrackLibrary::Entry>> (library.snapshot());
    int analysed = 0;
    for (auto& e : *all) if (e.analysed && e.bpm >= 20.0 && e.key >= 0) ++analysed;
    const String query = search.getText();
    if (pairs.empty()) mashupStatus = "Finding the best pairs among " + String (analysed) + " tracks...";
    SafePointer<DecksPage> safe (this);
    pairJobs.addJob ([this, safe, gen, all, analysed, query]
    {
        auto found = findPairs (*all, query, 300, [this, gen] { return closing.load() || pairGeneration.load() != gen; });
        if (closing.load() || pairGeneration.load() != gen) return;
        MessageManager::callAsync ([safe, gen, analysed, found = std::move (found)]() mutable
        {
            if (safe == nullptr || safe->pairGeneration.load() != gen) return;
            safe->pairs = std::move (found);
            safe->pairTracks = analysed;
            safe->pairTable.updateContent();
            safe->pairTable.repaint();
            if (safe->mashupMode)
                safe->mashupStatus = safe->pairs.empty()
                    ? (analysed < 2 ? String ("Pick a folder of songs first (Folder...)") : String ("No pairs fit yet: try more songs"))
                    : String ((int) safe->pairs.size()) + " pairs from " + String (analysed) + " tracks, best first. Double-click one to try it";
        });
    });
}

void DecksPage::setMashupMode (bool on)
{
    mashupMode = on;
    mashupsButton.setToggleState (on, dontSendNotification);
    table.setVisible (! on);
    pairTable.setVisible (on);
    for (auto* b : { &fitsAButton, &fitsBButton, &toA, &toB }) b->setVisible (! on);
    tryButton.setVisible (on);
    search.setTextToShowWhenEmpty (on ? "Search: pairs with this track" : "Search tracks", muted);
    if (on) refreshPairs();
    else mashupStatus = {};
    repaint();
}

void DecksPage::tryPair (int row)
{
    if (! isPositiveAndBelow (row, (int) pairs.size())) { mashupStatus = "Pick a pair first"; return; }
    const auto p = pairs[(size_t) row];
    const bool bStems = ! library.stemsFor (p.b.file).isEmpty();
    for (int d = 0; d < Decks::numDecks; ++d) proc.decks.deck[d].playing = false;
    pendingTry[0] = { p.a.file, 1.0, 0, false };
    pendingTry[1] = { p.b.file, p.fit.tempoMul, p.fit.keyShift, true };
    if (! proc.hostPlaying.load()) proc.internalBpm = jlimit (40.0, 250.0, std::round (p.a.bpm * 10.0) / 10.0);   // A at its own tempo
    loadTrack (0, p.a.file);
    loadTrack (1, p.b.file);
    String msg = "Trying " + p.a.name + " + " + p.b.name + ": press PLAY on both";
    if (! bStems) msg << ". Split B's stems to drop its vocals";
    mashupStatus = msg;
}

void DecksPage::PairModel::paintRowBackground (Graphics& g, int row, int, int, bool selected)
{
    if (selected) { g.fillAll (accent.withAlpha (0.35f)); return; }
    if (row % 2) g.fillAll (Colours::white.withAlpha (0.03f));
}

void DecksPage::PairModel::paintCell (Graphics& g, int row, int col, int w, int h, bool)
{
    if (! isPositiveAndBelow (row, (int) page.pairs.size())) return;
    const auto& p = page.pairs[(size_t) row];
    String s;
    Colour c = text;
    switch (col)
    {
        case 1: s = String (roundToInt (p.fit.score)) + "%"; c = p.fit.score >= 85.0f ? Colours::limegreen : (p.fit.score >= 70.0f ? accent : muted); break;
        case 2: s = p.a.name; break;
        case 3: s = p.b.name; break;
        case 4:
        {
            s = String (p.a.bpm, 1) + " / " + String (p.b.bpm, 1);
            if (std::abs (p.fit.tempoMul - 1.0) > 0.1) s << (p.fit.tempoMul > 1.0 ? " x2" : " /2");
            s << "  (" << (p.fit.stretch >= 0 ? "+" : "") << String (p.fit.stretch * 100.0, 1) << "%)";
            break;
        }
        case 5: s = Decks::mashupKeyText (p.a.key, p.b.key, p.fit); break;
        default: break;
    }
    g.setColour (c);
    g.setFont (Font (12.5f, col == 1 ? Font::bold : Font::plain));
    g.drawText (s, 6, 0, w - 8, h, (col == 2 || col == 3) ? Justification::centredLeft : Justification::centred, true);
}
