#include "PluginEditor.h"
#include "Lights.h"
#include "KitFill.h"
#if FLIPKIT_STEMS
 #include "StemJob.h"
#endif

using namespace juce;
using namespace UI;

// ===================================================================================== PadButton

PadButton::PadButton (EditorContext& c, int i, int r, int co)
    : index (i), row (r), col (co), note (PadLayout::noteFor (r, co)), ctx (c)
{
    setRepaintsOnMouseActivity (true);
}

void PadButton::paint (Graphics& g)
{
    auto pad = ctx.getProc().getPad (index);
    const bool loaded = ! pad->layers.empty();
    const Colour hue = padHue (index);
    auto r = getLocalBounds().toFloat().reduced (3.0f);

    // Loaded pads light up in their zone colour (like the controller's drum mode);
    // empty pads keep a faint tint of it so the four zones stay visible.
    Colour fill = loaded ? hue.withMultipliedBrightness (0.92f)
                         : panel.interpolatedWith (hue, 0.10f);
    if (isMouseOver()) fill = loaded ? fill.brighter (0.12f) : fill.interpolatedWith (hue, 0.12f);
    if (flashLevel > 0.0f) fill = fill.interpolatedWith (Colours::white, flashLevel * 0.85f);
    g.setColour (fill);
    g.fillRoundedRectangle (r, 6.0f);

    if (selected || dragOver)
    {
        g.setColour (text);   // white on dark themes, dark on Daylight
        g.drawRoundedRectangle (r, 6.0f, 2.5f);
    }
    else
    {
        g.setColour (loaded ? hue.brighter (0.25f) : hue.withAlpha (0.25f));
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
    }

    const Colour padInk = loaded ? ink : muted;   // dark text on lit pads
    auto inner = r.reduced (6.0f, 4.0f);
    g.setColour (loaded ? padInk.withAlpha (0.6f) : muted);
    g.setFont (Font (10.0f));
    g.drawText (String (note), inner.removeFromTop (12.0f), Justification::topLeft);

    if (loaded)
    {
        String badge;
        if (pad->layers.size() > 1)
            badge << (pad->mode == LayerMode::RoundRobin ? "RR " : pad->mode == LayerMode::Velocity ? "VEL " : "RND ")
                  << (int) pad->layers.size();
        if (pad->choke > 0) badge << (badge.isEmpty() ? "" : " ") << "C" << pad->choke;
        if (badge.isNotEmpty())
        {
            g.setColour (ink.withAlpha (0.75f));
            g.drawText (badge, r.reduced (6.0f, 4.0f).removeFromTop (12.0f), Justification::topRight);
        }
        g.setColour (ink);
        g.setFont (Font (12.0f, Font::bold));
        g.drawFittedText (pad->name, inner.toNearestInt(), Justification::centred, 2, 0.8f);
    }
}

void PadButton::decay()
{
    if (flashLevel > 0.0f) { flashLevel = jmax (0.0f, flashLevel - 0.12f); repaint(); }
}

void PadButton::mouseDown (const MouseEvent& e)
{
    ctx.selectPad (index);
    if (e.mods.isPopupMenu())                          // right-click: MIDI learn for this pad
    {
        auto& proc = ctx.getProc();
        const int n = proc.getPadNote (index);
        PopupMenu m;
        m.addSectionHeader ("MIDI learn (use any pad controller)");
        m.addItem (1, "Learn this pad..." + String (n >= 0 ? "  (now note " + String (n) + ")" : "  (no note)"));
        m.addItem (2, "Learn this pad and the ones after it, in order...");
        m.addItem (3, "Forget this pad's note", n >= 0);
        m.addSeparator();
        m.addItem (4, "Back to the TempoPAD layout", ! proc.padNotesAreDefault());
        m.showMenuAsync (PopupMenu::Options(), [this, safe = Component::SafePointer<PadButton> (this)] (int r)
        {
            if (safe == nullptr) return;
            auto& p = ctx.getProc();
            if (r == 1) ctx.learnPadNotes (index, false);
            else if (r == 2) ctx.learnPadNotes (index, true);
            else if (r == 3) { p.setPadNote (index, -1); ctx.padNotesChanged(); }
            else if (r == 4) { p.resetPadNotes(); ctx.padNotesChanged(); }
        });
        return;
    }
    // click lower on the pad = softer hit, so velocity layers can be auditioned
    const float vel = jlimit (0.05f, 1.0f, 1.0f - (float) e.y / (float) jmax (1, getHeight()) * 0.95f);
    ctx.getProc().triggerPad (index, vel, true);       // a Hold pad plays until the mouse is let go
}

void PadButton::mouseUp (const MouseEvent&) { ctx.getProc().releasePad (index); }

void PadButton::filesDropped (const StringArray& files, int, int)
{
    dragOver = false;
    Array<File> fs;
    for (auto& f : files) { File file (f); if (file.existsAsFile() || file.isDirectory()) fs.add (file); }
    ctx.dropFiles (index, fs);
}

bool PadButton::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString() == EditorContext::dragId;
}

void PadButton::itemDropped (const SourceDetails&)
{
    dragOver = false;
    ctx.dropFiles (index, ctx.browserItems());
}

// ===================================================================================== LayerList

int LayerList::getNumRows() { return (int) ctx.getProc().getPad (ctx.getSelectedPad())->layers.size(); }

void LayerList::paintListBoxItem (int row, Graphics& g, int w, int h, bool sel)
{
    auto pad = ctx.getProc().getPad (ctx.getSelectedPad());
    if (! isPositiveAndBelow (row, (int) pad->layers.size())) return;
    if (sel) { g.setColour (accent.withAlpha (0.25f)); g.fillRect (0, 0, w, h); }

    String prefix = String (row + 1) + ".  ";
    if (pad->mode == LayerMode::Velocity)
    {
        const int n = (int) pad->layers.size();
        const int lo = (int) std::ceil (127.0 * row / n), hi = (int) (127.0 * (row + 1) / n);
        prefix = "vel " + String (jmax (1, lo)) + "-" + String (hi) + "   ";
    }
    g.setColour (muted);
    g.setFont (Font (12.0f));
    g.drawText (prefix, 6, 0, 90, h, Justification::centredLeft);
    g.setColour (text);
    g.drawText (pad->layers[(size_t) row]->file.getFileName(), 96, 0, w - 100, h, Justification::centredLeft);
}

void LayerList::listBoxItemDoubleClicked (int row, const MouseEvent&)
{
    auto pad = ctx.getProc().getPad (ctx.getSelectedPad());
    if (isPositiveAndBelow (row, (int) pad->layers.size()))
        ctx.getProc().previewFile (pad->layers[(size_t) row]->file);
}

// ===================================================================================== PadsPage

PadsPage::PadsPage (EditorContext& c) : ctx (c), proc (c.getProc())
{
    for (int r = 0; r < PadLayout::rows; ++r)
        for (int co = 0; co < PadLayout::cols; ++co)
            addAndMakeVisible (padButtons.add (new PadButton (ctx, PadLayout::padIndex (r, co), r, co)));
    for (int i = 0; i < PadLayout::numPads; ++i) lastHits[i] = proc.hitCounter[i].load();

    styleLabel (padTitle, 15.0f, text);
    padTitle.setFont (Font (15.0f, Font::bold));
    addAndMakeVisible (padTitle);

    nameLabel.setEditable (false, true);
    nameLabel.setColour (Label::textColourId, text);
    nameLabel.setColour (Label::backgroundColourId, panel.brighter (0.05f));
    nameLabel.setTooltip ("Double-click to rename the pad");
    nameLabel.onTextChange = [this] { auto t = nameLabel.getText(); proc.updatePad (ctx.getSelectedPad(), [t] (PadState& p) { p.name = t; }); };
    addAndMakeVisible (nameLabel);

    modeLabel.setText ("Layers", dontSendNotification);  styleLabel (modeLabel, 11.0f); addAndMakeVisible (modeLabel);
    chokeLabel.setText ("Choke", dontSendNotification);  styleLabel (chokeLabel, 11.0f); addAndMakeVisible (chokeLabel);
    modeBox.addItem ("Round-robin", 1);
    modeBox.addItem ("Velocity layers", 2);
    modeBox.addItem ("Random", 3);
    modeBox.onChange = [this] { if (refreshing) return; const auto m = (LayerMode) (modeBox.getSelectedId() - 1);
                                proc.updatePad (ctx.getSelectedPad(), [m] (PadState& p) { p.mode = m; }); };
    addAndMakeVisible (modeBox);
    playLabel.setText ("Play", dontSendNotification); styleLabel (playLabel, 11.0f); addAndMakeVisible (playLabel);
    playBox.addItem ("One-shot (plays to the end)", 1);
    playBox.addItem ("Hold (plays while held)", 2);
    playBox.addItem ("Toggle (press again to stop)", 3);
    playBox.addItem ("Scratch (a record on a turntable)", 4);
    playBox.setTooltip ("One-shot for drum hits. Hold: plays only while you hold the pad (one step from the sequencer). "
                        "Toggle: one press starts it, the next stops it - good for long loops and records. "
                        "Scratch: the pad becomes a record you scratch with the turntable here or a knob, strip or jog wheel.");
    playBox.onChange = [this] { if (refreshing) return; const auto m = (PlayMode) (playBox.getSelectedId() - 1);
                                proc.updatePad (ctx.getSelectedPad(), [m] (PadState& p) { p.play = m; });
                                refreshPanel(); };
    addAndMakeVisible (playBox);
    for (auto* b : { &stopAllButton, &clearAllButton }) { styleButton (*b); addAndMakeVisible (b); }
    stopAllButton.setTooltip ("Stop every sound that's still playing (Esc)");
    stopAllButton.onClick = [this] { ctx.stopAllRequested(); };
    clearAllButton.setTooltip ("Clear all the pads, or start a new kit (you can save first)");
    clearAllButton.onClick = [this] { ctx.clearAllRequested(); };
    chokeBox.addItem ("Off", 1);
    for (int i = 1; i <= 8; ++i) chokeBox.addItem ("Group " + String (i), i + 1);
    chokeBox.setTooltip ("Pads in the same choke group cut each other off (e.g. closed hat stops open hat)");
    chokeBox.onChange = [this] { if (refreshing) return; const int g = chokeBox.getSelectedId() - 1;
                                 proc.updatePad (ctx.getSelectedPad(), [g] (PadState& p) { p.choke = g; }); };
    addAndMakeVisible (chokeBox);

    auto dB  = [] (double v) { return v <= -35.9 ? String ("-inf") : String (v, 1) + " dB"; };
    setupKnob (level, -36.0, 12.0, 0.1, 0.0, dB, [] (PadState& p, double v) { p.gain = Decibels::decibelsToGain ((float) v, -36.0f); });
    setupKnob (pan, -1.0, 1.0, 0.01, 0.0,
               [] (double v) { return std::abs (v) < 0.01 ? String ("C") : (v < 0 ? "L" : "R") + String ((int) std::round (std::abs (v) * 100)); },
               [] (PadState& p, double v) { p.pan = (float) v; });
    setupKnob (tune, -24.0, 24.0, 1.0, 0.0, [] (double v) { return (v > 0 ? "+" : "") + String ((int) v) + " st"; },
               [] (PadState& p, double v) { p.tune = (float) v; });
    setupKnob (fine, -100.0, 100.0, 1.0, 0.0, [] (double v) { return (v > 0 ? "+" : "") + String ((int) v) + " ct"; },
               [] (PadState& p, double v) { p.fine = (float) v; });
    setupKnob (start, 0.0, 1.0, 0.001, 0.0, [] (double v) { return String (v * 100.0, 1) + "%"; },
               [] (PadState& p, double v) { p.start = (float) jmin (v, (double) p.end - 0.001); });
    setupKnob (end, 0.0, 1.0, 0.001, 0.0, [] (double v) { return String (v * 100.0, 1) + "%"; },
               [] (PadState& p, double v) { p.end = (float) jmax (v, (double) p.start + 0.001); });
    addAndMakeVisible (envelope);
    addChildComponent (scratchPanel);
    setupKnob (cutoff, 20.0, 20000.0, 1.0, 1000.0,
               [] (double v) { return v >= 19999.0 ? String ("Off") : v < 1000.0 ? String ((int) v) + " Hz" : String (v / 1000.0, 1) + " kHz"; },
               [] (PadState& p, double v) { p.cutoff = (float) v; });
    setupKnob (reso, 0.0, 1.0, 0.01, 0.0, [] (double v) { return String ((int) std::round (v * 100)) + "%"; },
               [] (PadState& p, double v) { p.reso = (float) v; });
    auto setupBar = [this] (Slider& sl, double min, double max, double interval, double skewMid, double resetTo,
                            std::function<String (double)> fmt, std::function<void (PadState&, double)> apply)
    {
        sl.setSliderStyle (Slider::LinearBar);
        sl.setRange (min, max, interval);
        if (skewMid > min && skewMid < max) sl.setSkewFactorFromMidPoint (skewMid);
        sl.setTextBoxIsEditable (false);
        sl.textFromValueFunction = fmt;
        sl.setDoubleClickReturnValue (true, resetTo);
        sl.setColour (Slider::trackColourId, accent.withAlpha (0.55f));
        sl.setColour (Slider::backgroundColourId, panel.brighter (0.08f));
        sl.setColour (Slider::textBoxTextColourId, text);
        sl.updateText();
        sl.onValueChange = [this, &sl, apply]
        {
            if (refreshing) return;
            const double v = sl.getValue();
            proc.updatePad (ctx.getSelectedPad(), [apply, v] (PadState& p) { apply (p, v); });
        };
        addAndMakeVisible (sl);
    };
    setupBar (stretchAmt, TimeStretch::minLength, TimeStretch::maxLength, 0.01, 1.0, 1.0,
              [] (double v) { return "Length  x" + String (v, 2); },
              [] (PadState& p, double v) { p.stretch = (float) v; });
    setupBar (srcBpm, 0.0, 300.0, 0.01, 0.0, 0.0,
              [] (double v) { return v < 20.0 ? String ("Sample BPM  ?") : "Sample  " + String (v, 1) + " bpm"; },
              [] (PadState& p, double v) { p.srcBpm = v < 20.0 ? 0.0f : (float) v; });
    stretchAmt.setTooltip ("How long the pad plays: x2 = twice as long, x0.5 = half. Pitch stays put (Tune moves it). Double-click to reset.");
    srcBpm.setTooltip ("The tempo this sample was made at. With Sync on, the pad plays at the project's tempo. Drag up from ? to set it.");
    level.slider.setDoubleClickReturnValue (true, 0.0);
    pan.slider.setDoubleClickReturnValue (true, 0.0);
    tune.slider.setDoubleClickReturnValue (true, 0.0);
    fine.slider.setDoubleClickReturnValue (true, 0.0);
    cutoff.slider.setDoubleClickReturnValue (true, 20000.0);

    for (auto* t : { &reverseToggle, &monoToggle })
    {
        t->setColour (ToggleButton::textColourId, text);
        t->setColour (ToggleButton::tickColourId, accent);
        addAndMakeVisible (t);
    }
    for (auto* t : { &stretchToggle, &syncToggle })
    {
        t->setColour (ToggleButton::textColourId, text);
        t->setColour (ToggleButton::tickColourId, accent);
        addAndMakeVisible (t);
    }
    stretchToggle.setTooltip ("Time stretch: change the length without changing the pitch, and Tune / Keys change the pitch without changing the length");
    syncToggle.setTooltip ("Play at the project's tempo (needs the sample's BPM). Length multiplies with this.");
    stretchToggle.onClick = [this] { if (refreshing) return; const bool b = stretchToggle.getToggleState();
                                     proc.updatePad (ctx.getSelectedPad(), [b] (PadState& p) { p.stretchOn = b; }); };
    syncToggle.onClick = [this] { if (refreshing) return; const bool b = syncToggle.getToggleState();
                                  proc.updatePad (ctx.getSelectedPad(), [b] (PadState& p) { p.stretchSync = b; }); };
    monoToggle.setTooltip ("Mono: hitting the pad again cuts off the previous hit");
    reverseToggle.onClick = [this] { if (refreshing) return; const bool b = reverseToggle.getToggleState();
                                     proc.updatePad (ctx.getSelectedPad(), [b] (PadState& p) { p.reverse = b; }); };
    monoToggle.onClick = [this] { if (refreshing) return; const bool b = monoToggle.getToggleState();
                                  proc.updatePad (ctx.getSelectedPad(), [b] (PadState& p) { p.mono = b; }); };

    layerList.setColour (ListBox::backgroundColourId, panel.brighter (0.03f));
    layerList.setRowHeight (20);
    addAndMakeVisible (layerList);

    for (auto* b : { &upButton, &downButton, &removeButton, &clearButton }) { styleButton (*b); addAndMakeVisible (b); }
    upButton.onClick     = [this] { const int r = layerList.getSelectedRow(); proc.moveLayer (ctx.getSelectedPad(), r, -1); layerList.selectRow (r - 1); };
    downButton.onClick   = [this] { const int r = layerList.getSelectedRow(); proc.moveLayer (ctx.getSelectedPad(), r, +1); layerList.selectRow (r + 1); };
    removeButton.onClick = [this] { proc.removeLayer (ctx.getSelectedPad(), layerList.getSelectedRow()); };
    clearButton.onClick  = [this] { proc.clearPad (ctx.getSelectedPad()); };

    defaultHint = "Drop a sample on a pad to replace it. Drop several, or a folder, to fill pads from there "
                  "(Shift+drop adds layers instead). Right-click a folder in the browser to load it as a kit.";
    hint.setText (defaultHint, dontSendNotification);
    styleLabel (hint, 11.0f);
    hint.setJustificationType (Justification::topLeft);
    addAndMakeVisible (hint);
}

void PadsPage::setupKnob (Knob& k, double min, double max, double interval, double skewMid,
                          std::function<String (double)> fmt, std::function<void (PadState&, double)> apply)
{
    k.slider.setRange (min, max, interval);
    if (skewMid > min && skewMid < max) k.slider.setSkewFactorFromMidPoint (skewMid);
    k.slider.textFromValueFunction = fmt;
    k.slider.updateText();
    k.slider.onValueChange = [this, &k, apply]
    {
        if (refreshing) return;
        const double v = k.slider.getValue();
        proc.updatePad (ctx.getSelectedPad(), [apply, v] (PadState& p) { apply (p, v); });
    };
    addAndMakeVisible (k);
}

void PadsPage::refreshPanel()
{
    const ScopedValueSetter<bool> svs (refreshing, true);
    const int sel = ctx.getSelectedPad();
    auto pad = proc.getPad (sel);
    auto* b = padButtons[sel];
    for (auto* pb : padButtons) { pb->selected = (pb->index == sel); pb->repaint(); }
    padTitle.setText ("Pad " + String (b->row + 1) + "-" + String (b->col + 1) + "   (note " + String (b->note) + ")",
                      dontSendNotification);
    nameLabel.setText (pad->name.isEmpty() ? String ("(empty)") : pad->name, dontSendNotification);
    modeBox.setSelectedId ((int) pad->mode + 1, dontSendNotification);
    chokeBox.setSelectedId (pad->choke + 1, dontSendNotification);
    playBox.setSelectedId ((int) pad->play + 1, dontSendNotification);
    level.slider.setValue (Decibels::gainToDecibels (pad->gain, -36.0f), dontSendNotification);
    pan.slider.setValue (pad->pan, dontSendNotification);
    tune.slider.setValue (pad->tune, dontSendNotification);
    fine.slider.setValue (pad->fine, dontSendNotification);
    start.slider.setValue (pad->start, dontSendNotification);
    end.slider.setValue (pad->end, dontSendNotification);
    cutoff.slider.setValue (pad->cutoff, dontSendNotification);
    reso.slider.setValue (pad->reso, dontSendNotification);
    stretchAmt.setValue (pad->stretch, dontSendNotification);
    srcBpm.setValue (pad->srcBpm, dontSendNotification);
    stretchToggle.setToggleState (pad->stretchOn, dontSendNotification);
    syncToggle.setToggleState (pad->stretchSync, dontSendNotification);
    reverseToggle.setToggleState (pad->reverse, dontSendNotification);
    monoToggle.setToggleState (pad->mono, dontSendNotification);
    layerList.updateContent();
    layerList.repaint();
    envelope.graph.refresh();
    envelope.refresh();
    const bool scratching = pad->play == PlayMode::Scratch;     // a turntable instead of the envelope
    envelope.setVisible (! scratching);
    scratchPanel.setVisible (scratching);
    if (scratching) { proc.scratchDeck = sel; scratchPanel.refresh(); }
}

void PadsPage::showStatus (const String& message)
{
    hint.setText (message, dontSendNotification);
    hint.setColour (Label::textColourId, accent);
    statusAt = Time::getMillisecondCounter();
}

void PadsPage::tick()
{
    if (statusAt != 0 && Time::getMillisecondCounter() - statusAt > 8000)
    {
        hint.setText (defaultHint, dontSendNotification);
        hint.setColour (Label::textColourId, muted);
        statusAt = 0;
    }
    for (auto* b : padButtons)
    {
        const auto h = proc.hitCounter[b->index].load (std::memory_order_relaxed);
        if (h != lastHits[b->index]) { lastHits[b->index] = h; b->flash(); }
        else b->decay();
    }
}

void PadsPage::paint (Graphics& g)
{
    g.setColour (panel);
    g.fillRoundedRectangle (panelArea.toFloat(), 8.0f);
    g.setColour (muted);
    g.setFont (Font (11.0f, Font::bold));
    g.drawText ("SELECTED PAD", panelArea.reduced (12, 8).removeFromTop (16), Justification::centredLeft);
}

void PadsPage::resized()
{
    auto area = getLocalBounds();
    panelArea = area.removeFromRight (310);
    area.removeFromRight (12);

    const int side = jmin (area.getWidth(), area.getHeight());
    gridArea = area.withSizeKeepingCentre (side, side).withY (area.getY());
    const float cell = (float) side / 8.0f;
    for (auto* b : padButtons)
        b->setBounds (Rectangle<float> (gridArea.getX() + b->col * cell, gridArea.getY() + b->row * cell, cell, cell).toNearestInt());

    auto pr = panelArea.reduced (12);
    {
        auto hdr = pr.removeFromTop (20);
        clearAllButton.setBounds (hdr.removeFromRight (86));
        hdr.removeFromRight (6);
        stopAllButton.setBounds (hdr.removeFromRight (92));
    }
    padTitle.setBounds (pr.removeFromTop (22));
    pr.removeFromTop (4);
    nameLabel.setBounds (pr.removeFromTop (24));
    pr.removeFromTop (8);
    {
        auto row = pr.removeFromTop (14);
        modeLabel.setBounds (row.removeFromLeft (row.getWidth() / 2));
        chokeLabel.setBounds (row);
        row = pr.removeFromTop (24);
        modeBox.setBounds (row.removeFromLeft (row.getWidth() / 2 - 4));
        row.removeFromLeft (8);
        chokeBox.setBounds (row);
        pr.removeFromTop (6);
        row = pr.removeFromTop (24);
        playLabel.setBounds (row.removeFromLeft (36));
        playBox.setBounds (row);
    }
    pr.removeFromTop (10);
    envelope.setBounds (pr.removeFromTop (196));
    scratchPanel.setBounds (envelope.getBounds());
    pr.removeFromTop (8);
    Knob* rows[2][4] = { { &level, &pan, &tune, &fine }, { &start, &end, &cutoff, &reso } };
    const int kw = pr.getWidth() / 4, kh = 78;
    for (auto& r : rows)
    {
        auto rr = pr.removeFromTop (kh);
        pr.removeFromTop (4);
        for (int i = 0; i < 4; ++i) r[i]->setBounds (rr.removeFromLeft (kw).reduced (2, 0));
    }
    {
        auto tr = pr.removeFromTop (24);
        const int tw = tr.getWidth() / 4;
        reverseToggle.setBounds (tr.removeFromLeft (tw + 6));
        monoToggle.setBounds (tr.removeFromLeft (tw - 6));
        stretchToggle.setBounds (tr.removeFromLeft (tw + 6));
        syncToggle.setBounds (tr);
        pr.removeFromTop (2);
        auto br = pr.removeFromTop (22);
        stretchAmt.setBounds (br.removeFromLeft (br.getWidth() / 2 - 3));
        br.removeFromLeft (6);
        srcBpm.setBounds (br);
    }
    pr.removeFromTop (6);
    hint.setBounds (pr.removeFromBottom (30));
    pr.removeFromBottom (6);
    auto btns = pr.removeFromBottom (24);
    const int bw = (btns.getWidth() - 18) / 4;
    upButton.setBounds (btns.removeFromLeft (bw)); btns.removeFromLeft (6);
    downButton.setBounds (btns.removeFromLeft (bw)); btns.removeFromLeft (6);
    removeButton.setBounds (btns.removeFromLeft (bw)); btns.removeFromLeft (6);
    clearButton.setBounds (btns);
    pr.removeFromBottom (6);
    layerList.setBounds (pr);
}

// ===================================================================================== Editor

PadRomplerEditor::PadRomplerEditor (PadRomplerProcessor& p)
    : AudioProcessorEditor (p), proc (p)
{
    setOpaque (true);
    applyLookAndFeelColours();

    // ---- browser
    scanThread.startThread (Thread::Priority::low);
    fileTree.setMultiSelectEnabled (true);
    fileTree.setDragAndDropDescription (dragId);
    fileTree.addListener (this);
    fileTree.setColour (TreeView::backgroundColourId, panel);
    fileTree.setColour (FileTreeComponent::textColourId, text);
    fileTree.setColour (TreeView::selectedItemBackgroundColourId, right.withAlpha (0.35f));
    addAndMakeVisible (fileTree);
    addChildComponent (netBrowser);
    addAndMakeVisible (previewStrip);
    netBrowser.previewEnabled = [this] { return previewToggle.getToggleState(); };
    netBrowser.onPreview = [this] (const File& f) { proc.previewFile (f); };
    netBrowser.onOpen = [this] (const File& f) { fileDoubleClicked (f); };
    netBrowser.onPathChanged = [this] { if (netActive) browserPath.setText (netBrowser.currentDisplayPath(), dontSendNotification); };
    netBrowser.onEdit = [this] { Net::Location l; if (netLib->findLocation (currentNetKey, l)) openNetworkDialog (l, true); };
    loadPlaces();
    placesBox.setTooltip ("Sample locations - your drum kits, music library, recordings. Add any folder.");
    placesBox.onChange = [this]
    {
        const int id = placesBox.getSelectedId();
        if (id == 1000)            // add a folder
        {
            rebuildPlacesBox();
            chooser = std::make_unique<FileChooser> ("Add a folder to the browser", proc.browserRoot);
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                                  [this] (const FileChooser& fc)
                                  {
                                      auto f = fc.getResult();
                                      if (! f.isDirectory()) return;
                                      places.push_back ({ f.getFileName().isEmpty() ? f.getFullPathName() : f.getFileName(), f, {} });
                                      savePlaces();
                                      setBrowserRoot (f);
                                  });
        }
        else if (id == 1002)       // add a network location
        {
            rebuildPlacesBox();
            if (! Net::isAvailable())
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Network locations",
                    "On Windows, choose \"Add a folder...\" and type your PC's share path, for example \\\\PC-NAME\\Music");
                return;
            }
            openNetworkDialog ({}, false);
        }
        else if (id == 1001)       // remove the current place
        {
            const bool removingNet = netActive;
            const auto key = currentNetKey;
            places.erase (std::remove_if (places.begin(), places.end(), [&] (const Place& p)
                          {
                              return removingNet ? p.netKey == key : (! p.isNet() && p.dir == proc.browserRoot);
                          }), places.end());
            if (removingNet) netLib->removeLocation (key);
            savePlaces();
            if (! places.empty())
            {
                if (places.front().isNet()) showNetPlace (places.front().netKey); else setBrowserRoot (places.front().dir);
            }
            else setBrowserRoot (proc.browserRoot);
        }
        else if (isPositiveAndBelow (id - 1, (int) places.size()))
        {
            const auto& p = places[(size_t) (id - 1)];
            if (p.isNet()) showNetPlace (p.netKey); else setBrowserRoot (p.dir);
        }
    };
    addAndMakeVisible (placesBox);
    previewToggle.setToggleState (true, dontSendNotification);
    previewToggle.setColour (ToggleButton::textColourId, muted);
    addAndMakeVisible (previewToggle);
    styleLabel (browserPath, 11.0f);
    addAndMakeVisible (browserPath);

    // ---- search: every sample in this location and its folders
    searchBox.setTextToShowWhenEmpty ("Search samples (Ctrl+F)", muted);
    searchBox.setTooltip ("Type words from the name or folder, e.g. \"808 kick\". Enter or double-click puts it on the selected pad, "
                          "drag it to any pad, Esc clears.");
    searchBox.setFont (Font (13.5f));
    searchBox.setIndents (8, 4);
    searchBox.onTextChange = [this] { search.setQuery (searchBox.getText()); updateSearchView(); };
    searchBox.onEscapeKey = [this] { searchBox.clear(); search.setQuery ({}); updateSearchView(); };
    searchBox.onReturnKey = [this] { search.selectFirst(); };
    searchBox.onKey = [this] (const KeyPress& k)
    {
        if (k == KeyPress::downKey && search.active() && search.numResults() > 0)   // into the results
        {
            if (auto* lb = dynamic_cast<ListBox*> (search.getChildComponent (0)))
            {
                lb->grabKeyboardFocus();
                if (lb->getSelectedRow() < 0) lb->selectRow (0);
            }
            return true;
        }
        return false;
    };
    addAndMakeVisible (searchBox);
    addChildComponent (search);
    search.onPreview = [this] (const File& f) { if (previewToggle.getToggleState()) previewNow (f); };
    search.onOpen = [this] (const File& f) { fileDoubleClicked (f); };
    search.onStatusChanged = [this] { updateSearchView(); };
    search.onShowInFolder = [this] (const File& f)
    {
        searchBox.clear(); search.setQuery ({}); updateSearchView();
        fileTree.setSelectedFile (f);
    };
    setBrowserRoot (proc.browserRoot);

    // ---- pages & tabs
    addChildComponent (padsPage);
    addChildComponent (samplerPage);
    addChildComponent (sequencerPage);
    addChildComponent (decksPage);
    for (int i = 0; i < numTabs; ++i)
    {
        styleButton (tabButtons[i]);
        tabButtons[i].setClickingTogglesState (false);
        tabButtons[i].onClick = [this, i] { showTab (i); };
        tabButtons[i].setTooltip ("Right-click to open " + tabName (i) + " in its own window (for another monitor)");
        tabMice.push_back (std::make_unique<TabMouse> (*this, i));
        tabButtons[i].addMouseListener (tabMice.back().get(), false);
        addAndMakeVisible (tabButtons[i]);
    }
    popButton.setTooltip ("Open this tab in its own window, e.g. on another monitor (press again, or close that window, to bring it back). "
                          "F11 in that window: full screen");
    popButton.onClick = [this] { if (isPoppedOut (currentTab)) dock (currentTab); else popOut (currentTab); };
    addAndMakeVisible (popButton);
    addChildComponent (poppedNote);
    poppedNote.showButton.onClick = [this] { if (auto* w = popOutWindow (currentTab)) { w->setMinimised (false); w->toFront (true); } };
    poppedNote.backButton.onClick = [this] { dock (currentTab); };
    Desktop::getInstance().addGlobalMouseListener (&clickWatcher);

    // ---- top bar
    for (auto* b : { &saveKitButton, &loadKitButton, &themeButton }) { styleButton (*b); addAndMakeVisible (b); }
    themeButton.setTooltip ("Colour theme for FlipKit64's window (the TempoPAD's lights don't change)");
    themeButton.onClick = [this] { showThemeMenu(); };
    supportLink.setColour (HyperlinkButton::textColourId, accent);
    supportLink.setFont (Font (12.0f, Font::bold), false, Justification::centredRight);
    supportLink.setTooltip ("FlipKit64 is free - tips on Ko-fi keep it going");
    addAndMakeVisible (supportLink);
    saveKitButton.onClick = [this] { saveKitAs (nullptr); };
    loadKitButton.onClick = [this]
    {
        chooser = std::make_unique<FileChooser> ("Load kit", proc.browserRoot, "*.flipkit;*.padkit");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                              [this] (const FileChooser& fc) { auto f = fc.getResult(); if (f.existsAsFile()) { proc.loadKit (f); setBrowserRoot (proc.browserRoot); } });
    };
    masterSlider.setSliderStyle (Slider::LinearHorizontal);
    masterSlider.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    masterSlider.setRange (0.0, 1.5, 0.01);
    masterSlider.setValue (proc.masterGain.load(), dontSendNotification);
    masterSlider.setColour (Slider::thumbColourId, accent);
    masterSlider.setColour (Slider::trackColourId, accent.withAlpha (0.5f));
    masterSlider.onValueChange = [this] { proc.masterGain = (float) masterSlider.getValue(); };
    addAndMakeVisible (masterSlider);
    masterLabel.setText ("Master", dontSendNotification);
    styleLabel (masterLabel, 12.0f);
    addAndMakeVisible (masterLabel);

    proc.onPadsChanged = [this]
    {
        padsPage.refreshPanel();
        for (auto* b : padsPage.padButtons) b->repaint();
        sequencerPage.padsChanged();
    };

    if (proc.lights != nullptr) proc.lights->samplerInfo = [this] { return samplerPage.lightInfo(); };
    proc.tempoPadModes = settings->getBoolValue ("tempoPadModes", true);
    proc.padLights = settings->getBoolValue ("padLights", true);
    proc.velocityMode = jlimit (0, 2, settings->getIntValue ("velocityMode", 0));
    proc.transportMsg[PadRomplerProcessor::tbStop]   = settings->getIntValue ("transportStop", PadRomplerProcessor::defaultStopCode);
    proc.transportMsg[PadRomplerProcessor::tbPlay]   = settings->getIntValue ("transportPlay", 0);
    proc.transportMsg[PadRomplerProcessor::tbRecord] = settings->getIntValue ("transportRecord", 0);
    proc.scratchPlatterMsg = settings->getIntValue ("scratchPlatter", 0);
    proc.scratchCutMsg = settings->getIntValue ("scratchCut", 0);
    proc.searchKnobMsg = settings->getIntValue ("searchKnob", 0);
    proc.sectionKnobMsg = settings->getIntValue ("sectionKnob", 0);
    proc.scratchTouchMsg = settings->getIntValue ("scratchTouch", 0);
    for (int set = 1; set < PadRomplerProcessor::numControlSets; ++set)
    {   // deck A's and deck B's own controls
        const String d = set == 1 ? "A" : "B";
        proc.platterMsgs[set] = settings->getIntValue ("platter" + d, 0);
        proc.touchMsgs[set] = settings->getIntValue ("touch" + d, 0);
        proc.searchMsgs[set] = settings->getIntValue ("search" + d, 0);
        proc.sectionMsgs[set] = settings->getIntValue ("section" + d, 0);
    }
    proc.scratchTicksPerTurn = jlimit (8, 4096, settings->getIntValue ("scratchTicksPerTurn", 128));
    proc.scratchLetGoMs = (float) jlimit (40.0, 1000.0, settings->getDoubleValue ("scratchLetGoMs", Scratch::midiLetGoMs));
    proc.scratchSensitivity = (float) jlimit (0.25, 8.0, settings->getDoubleValue ("scratchSensitivity", 1.0));
    smartSort = settings->getBoolValue ("smartSort", true);
    proc.easyLayout = jlimit (0, 2, settings->getIntValue ("easyLayout", 0));
    {   // MIDI learn: the note for each pad, 64 numbers (-1 = none); missing = the TempoPAD layout
        StringArray notes;
        notes.addTokens (settings->getValue ("padNotes"), ",", "");
        notes.removeEmptyStrings();
        if (notes.size() == PadLayout::numPads)
        {
            for (int p = 0; p < PadLayout::numPads; ++p) proc.setPadNote (p, notes[p].getIntValue());
        }
    }
    styleLabel (ctrlLabel, 11.0f, accent);
    ctrlLabel.setFont (Font (11.0f, Font::bold));
    ctrlLabel.setJustificationType (Justification::centred);
    ctrlLabel.setTooltip ("FlipKit64 follows the TempoPAD's mode buttons: Drum = play pads, "
                          "User = step entry, Easy = pattern select. Turn this off in the Sequencer tab.");
    addAndMakeVisible (ctrlLabel);

    showTab (0);
    selectPad (0);
    updateCtrlLabel();

    {   // the saved theme (a preset by name, so preset updates come through, or custom colours)
        auto saved = Theme::fromString (settings->getValue ("theme"), defaultTheme());
        if (auto* preset = findPreset (saved.name)) saved = *preset;
        const auto now = currentTheme();
        if (! saved.sameColours (now) || saved.name != now.name) setTheme (saved, false);
    }

    setSize (1280, 780);
    startTimerHz (30);
    // the windows that were open last time, where they were (once the main window is on screen)
    MessageManager::callAsync ([safe = Component::SafePointer<PadRomplerEditor> (this)] { if (safe != nullptr) safe->restorePopOuts(); });
}

void PadRomplerEditor::applyLookAndFeelColours()
{
    if (auto* v4 = dynamic_cast<LookAndFeel_V4*> (&getLookAndFeel()))
    {   // the base scheme first (call-out boxes, tooltips, tree views...), then FlipKit64's own colours on top
        v4->setColourScheme ({ bg, panel, panel.brighter (0.04f), line, text, accent, text, accent.withAlpha (0.4f), text });
    }
    getLookAndFeel().setColour (ResizableWindow::backgroundColourId, bg);
    getLookAndFeel().setColour (ComboBox::backgroundColourId, panel.brighter (0.06f));
    getLookAndFeel().setColour (ComboBox::textColourId, text);
    getLookAndFeel().setColour (ComboBox::outlineColourId, line);
    getLookAndFeel().setColour (PopupMenu::backgroundColourId, panel.brighter (0.04f));
    getLookAndFeel().setColour (PopupMenu::textColourId, text);
    getLookAndFeel().setColour (PopupMenu::highlightedBackgroundColourId, accent.withAlpha (0.4f));
    getLookAndFeel().setColour (ComboBox::arrowColourId, text);
    getLookAndFeel().setColour (TextButton::buttonColourId, panel.brighter (0.08f));
    getLookAndFeel().setColour (DirectoryContentsDisplayComponent::highlightColourId, right.withAlpha (0.35f));
    getLookAndFeel().setColour (ToggleButton::textColourId, text);
    getLookAndFeel().setColour (ToggleButton::tickColourId, accent);
    getLookAndFeel().setColour (ToggleButton::tickDisabledColourId, muted);
    getLookAndFeel().setColour (ScrollBar::thumbColourId, right.withAlpha (0.6f));
    getLookAndFeel().setColour (Slider::backgroundColourId, line);
    getLookAndFeel().setColour (Slider::trackColourId, right);
    getLookAndFeel().setColour (Slider::thumbColourId, accent);
    getLookAndFeel().setColour (TextEditor::backgroundColourId, panel.brighter (0.06f));
    getLookAndFeel().setColour (TextEditor::outlineColourId, line);
    getLookAndFeel().setColour (ListBox::backgroundColourId, panel);
    getLookAndFeel().setColour (AlertWindow::backgroundColourId, panel.brighter (0.03f));
    getLookAndFeel().setColour (AlertWindow::textColourId, text);
    getLookAndFeel().setColour (AlertWindow::outlineColourId, line);
    getLookAndFeel().setColour (TextEditor::textColourId, text);
    getLookAndFeel().setColour (TextEditor::focusedOutlineColourId, accent);
    getLookAndFeel().setColour (Label::textColourId, text);
    getLookAndFeel().setColour (TooltipWindow::backgroundColourId, panel.brighter (0.06f));
    getLookAndFeel().setColour (TooltipWindow::textColourId, text);
    getLookAndFeel().setColour (TooltipWindow::outlineColourId, line);
    getLookAndFeel().setColour (TreeView::backgroundColourId, Colours::transparentBlack);
    getLookAndFeel().setColour (PopupMenu::headerTextColourId, muted);
    getLookAndFeel().setColour (PopupMenu::highlightedTextColourId, text);
}

void PadRomplerEditor::setTheme (const Theme& t, bool save)
{
    applyTheme (t, this);          // palette + every control coloured from it
    applyLookAndFeelColours();
    sendLookAndFeelChange();       // controls that only use LookAndFeel colours pick them up
    if (auto* top = getTopLevelComponent()) top->repaint();
    repaint();
    if (save && settings != nullptr)
    {
        settings->setValue ("theme", t.toString());
        if (findPreset (t.name) == nullptr) settings->setValue ("customTheme", t.toString());
        // no saveIfNeeded here: the custom editor calls this on every drag; the file saves itself shortly after
    }
}

void PadRomplerEditor::showThemeMenu()
{
    PopupMenu m;
    const auto now = currentTheme();
    m.addSectionHeader ("Theme");
    int id = 1;
    for (auto& t : themePresets()) { m.addItem (id, t.name, true, t.name == now.name); ++id; }
    m.addSeparator();
    m.addItem (100, "Custom colours...", true, findPreset (now.name) == nullptr);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&themeButton),
                     [safe = Component::SafePointer<PadRomplerEditor> (this)] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 100) { safe->openCustomTheme(); return; }
        if (r >= 1 && r <= (int) themePresets().size())
        {
            safe->setTheme (themePresets()[(size_t) (r - 1)]);
            if (safe->settings != nullptr) safe->settings->saveIfNeeded();
        }
    });
}

void PadRomplerEditor::openCustomTheme()
{
    // Start from your last custom colours if there are some, otherwise from what's showing now.
    auto start = currentTheme();
    if (settings != nullptr && settings->containsKey ("customTheme") && findPreset (start.name) != nullptr)
        start = Theme::fromString (settings->getValue ("customTheme"), start);
    start.name = "Custom";
    setTheme (start);

    auto ed = std::make_unique<ThemeEditor> (start, [safe = Component::SafePointer<PadRomplerEditor> (this)] (const Theme& t)
    {
        if (safe != nullptr) safe->setTheme (t);
    });
    CallOutBox::launchAsynchronously (std::move (ed), themeButton.getScreenBounds(), nullptr);
}

PadRomplerEditor::~PadRomplerEditor()
{
    Desktop::getInstance().removeGlobalMouseListener (&clickWatcher);
    savePopOuts();                       // remembered: they reopen with the editor
    for (int t = 0; t < numTabs; ++t)
        if (auto w = std::move (popOuts[t]))
        {   // the pages belong to the editor: take them out of their windows before anything goes
            if (settings != nullptr)
                settings->setValue ("popout" + String (t), w->getBounds().toString() + (w->isFullScreen() ? " fs" : ""));
            w->clearContentComponent();
        }
    if (settings != nullptr) settings->saveIfNeeded();
   #if FLIPKIT_STEMS
    StemJob::cancelAndWait();            // never leave the separation thread running after the editor (or plugin) goes
    SongKit::cancelAndWait();
   #endif
    proc.onPadsChanged = nullptr;
    proc.samplerView = false;
    proc.padLearn = -1;
    if (logStream != nullptr) midiLogChanged (false);
    if (proc.lights != nullptr) proc.lights->samplerInfo = nullptr;
    fileTree.removeListener (this);
    scanThread.stopThread (2000);
}

void PadRomplerEditor::showTab (int tab)
{
    currentTab = tab;
    for (int i = 0; i < numTabs; ++i)
        if (! isPoppedOut (i)) page (i)->setVisible (i == tab);      // a page in its own window stays up
    poppedNote.setVisible (isPoppedOut (tab));
    if (auto* w = popOutWindow (tab))
    {   // that tab is in its own window: say so here, and bring the window up
        poppedNote.setTabName (tabName (tab));
        poppedNote.toFront (false);
        w->setMinimised (false);
        w->toFront (false);
    }
    for (int i = 0; i < numTabs; ++i) tabButtons[i].setToggleState (i == tab, dontSendNotification);
    popButton.repaint();
    if (tab == 2) sequencerPage.padsChanged();
    setPadsOwner (tab);
}

Component* PadRomplerEditor::page (int tab)
{
    switch (tab)
    {
        case 1:  return &samplerPage;
        case 2:  return &sequencerPage;
        case 3:  return &decksPage;
        default: return &padsPage;
    }
}

String PadRomplerEditor::tabName (int tab)
{
    static const char* names[] = { "PADS", "SAMPLER", "SEQUENCER", "DECKS" };
    return isPositiveAndBelow (tab, numTabs) ? names[tab] : "";
}

void PadRomplerEditor::setPadsOwner (int tab)
{
    if (! isPositiveAndBelow (tab, numTabs)) return;
    padsOwner = tab;
    applyPadsOwner();
}

void PadRomplerEditor::applyPadsOwner()
{
    // the TempoPAD's pads: the sampler's slices, the decks' controls, or (pads / sequencer) the pads themselves
    proc.samplerView = padsOwner == 1 && samplerPage.isVisible();
    proc.decksView = padsOwner == 3 && decksPage.isVisible();
}

void PadRomplerEditor::popOut (int tab)
{
    if (! isPositiveAndBelow (tab, numTabs)) return;
    if (auto* w = popOutWindow (tab)) { w->setMinimised (false); w->toFront (true); return; }
    auto* pg = page (tab);
    // where it was last time (if that monitor is still there), else a monitor nothing's on yet
    const auto saved = settings != nullptr ? settings->getValue ("popout" + String (tab)) : String();
    const auto wanted = Rectangle<int>::fromString (saved.upToFirstOccurrenceOf (" fs", false, false));
    Array<Rectangle<int>> taken;
    for (auto& o : popOuts) if (o != nullptr) taken.add (o->getScreenBounds());
    auto* top = getTopLevelComponent();
    const auto mainBounds = top != nullptr && top->isOnDesktop() ? top->getScreenBounds() : getScreenBounds();
    auto w = std::make_unique<PopOutWindow> (*this, tab, tabName (tab), bg);
    removeChildComponent (pg);
    pg->setVisible (true);
    w->setContentNonOwned (pg, false);
    w->setBounds (PopOutWindow::placeFor (wanted, taken, mainBounds));
    w->setVisible (true);
    if (saved.endsWith (" fs")) w->setFullScreen (true);
    popOuts[tab] = std::move (w);
    showTab (currentTab);
    setPadsOwner (tab);
    savePopOuts();
}

void PadRomplerEditor::dock (int tab)
{
    auto w = isPositiveAndBelow (tab, numTabs) ? std::move (popOuts[tab]) : nullptr;
    if (w == nullptr) return;
    if (settings != nullptr)
        settings->setValue ("popout" + String (tab), w->getBounds().toString() + (w->isFullScreen() ? " fs" : ""));
    w->clearContentComponent();
    w.reset();
    auto* pg = page (tab);
    addChildComponent (pg);
    pg->setBounds (contentArea);
    showTab (currentTab == tab ? tab : currentTab);
    savePopOuts();
}

void PadRomplerEditor::savePopOuts()
{
    if (settings == nullptr) return;
    StringArray open;
    for (int t = 0; t < numTabs; ++t)
        if (auto* w = popOutWindow (t))
        {
            open.add (String (t));
            settings->setValue ("popout" + String (t), w->getBounds().toString() + (w->isFullScreen() ? " fs" : ""));
        }
    settings->setValue ("popouts", open.joinIntoString (","));
}

void PadRomplerEditor::restorePopOuts()
{
    if (settings == nullptr) return;
    const int was = currentTab;
    for (auto& t : StringArray::fromTokens (settings->getValue ("popouts"), ",", ""))
        if (t.isNotEmpty()) popOut (t.getIntValue());
    showTab (was);
}

void PadRomplerEditor::showTabMenu (int tab)
{
    PopupMenu m;
    m.addSectionHeader (tabName (tab));
    if (isPoppedOut (tab))
    {
        m.addItem (2, "Show its window");
        m.addItem (3, "Full screen  (F11 in its window)", true, popOutWindow (tab)->isFullScreen());
        m.addItem (1, "Bring it back into this window");
    }
    else m.addItem (1, "Open in its own window (for another monitor)");
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&tabButtons[tab]),
                     [safe = Component::SafePointer<PadRomplerEditor> (this), tab] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 1) { if (safe->isPoppedOut (tab)) safe->dock (tab); else safe->popOut (tab); }
        else if (auto* w = safe->popOutWindow (tab))
        {
            if (r == 3) w->setFullScreen (! w->isFullScreen());
            w->setMinimised (false);
            w->toFront (true);
        }
    });
}

void PadRomplerEditor::PopButton::paintButton (Graphics& g, bool over, bool down)
{
    // a window with an arrow out of it (filled in when the current tab is out)
    auto* ed = findParentComponentOfClass<PadRomplerEditor>();
    const bool out = ed != nullptr && ed->isPoppedOut (ed->currentTab);
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (findColour (TextButton::buttonColourId).brighter (down ? 0.2f : over ? 0.1f : 0.0f));
    g.fillRoundedRectangle (r, 4.0f);
    auto icon = r.withSizeKeepingCentre (14.0f, 12.0f);
    g.setColour (findColour (TextButton::textColourOffId).withAlpha (over ? 1.0f : 0.8f));
    if (out) g.fillRect (icon.withTrimmedTop (3.0f).withTrimmedRight (4.0f));
    g.drawRect (icon.withTrimmedTop (3.0f).withTrimmedRight (4.0f), 1.4f);
    Path arrow;
    arrow.startNewSubPath (icon.getX() + 6.0f, icon.getBottom() - 6.0f);
    arrow.lineTo (icon.getRight(), icon.getY());
    arrow.startNewSubPath (icon.getRight() - 5.0f, icon.getY());
    arrow.lineTo (icon.getRight(), icon.getY());
    arrow.lineTo (icon.getRight(), icon.getY() + 5.0f);
    g.strokePath (arrow, PathStrokeType (1.4f));
}

void PadRomplerEditor::ClickWatcher::mouseDown (const MouseEvent& e)
{
    // a click in a tab's own window: the TempoPAD follows it; in the main window: the tab shown there
    auto* c = e.eventComponent;
    if (c == nullptr) return;
    for (int t = 0; t < numTabs; ++t)
        if (auto* w = ed.popOutWindow (t); w != nullptr && (w == c || w->isParentOf (c))) { ed.setPadsOwner (t); return; }
    if (&ed == c || ed.isParentOf (c)) ed.setPadsOwner (ed.currentTab);
}

void PadRomplerEditor::loadPlaces()
{
    PropertiesFile::Options o;
    o.applicationName = "FlipKit64";
    o.folderName = "FlipKit64";
    o.filenameSuffix = ".settings";
    o.osxLibrarySubFolder = "Application Support";
    settings = std::make_unique<PropertiesFile> (o);

    places.clear();
    StringArray lines;
    lines.addLines (settings->getValue ("places"));
    for (auto& l : lines)
    {
        if (! l.contains ("|")) continue;
        const auto name = l.upToFirstOccurrenceOf ("|", false, false);
        const auto where = l.fromFirstOccurrenceOf ("|", false, false);
        if (where.startsWith ("smb://"))
        {
            Net::Location loc;
            if (Net::isAvailable() && netLib->findLocation (where.substring (6), loc)) places.push_back ({ name, {}, loc.key() });
        }
        else places.push_back ({ name, File (where), {} });
    }
    if (places.empty())     // first run: bring over locations from Pad Rompler (the beta's old name), if any
    {
        PropertiesFile::Options old = o;
        old.applicationName = "Pad Rompler"; old.folderName = "Pad Rompler";
        PropertiesFile oldSettings (old);
        StringArray oldLines;
        oldLines.addLines (oldSettings.getValue ("places"));
        for (auto& l : oldLines)
            if (l.contains ("|")) places.push_back ({ l.upToFirstOccurrenceOf ("|", false, false), File (l.fromFirstOccurrenceOf ("|", false, false)), {} });
    }
    if (places.empty())
    {
        places.push_back ({ "Music", File::getSpecialLocation (File::userMusicDirectory), {} });
        places.push_back ({ "Documents", File::getSpecialLocation (File::userDocumentsDirectory), {} });
        places.push_back ({ "Desktop", File::getSpecialLocation (File::userDesktopDirectory), {} });
    }
    {   // always offer the recordings folder
        bool hasRec = false;
        for (auto& p : places) hasRec = hasRec || (! p.isNet() && p.dir == PadRomplerProcessor::recordingsFolder());
        if (! hasRec) places.push_back ({ "My recordings", PadRomplerProcessor::recordingsFolder(), {} });
        savePlaces();
    }
}

void PadRomplerEditor::savePlaces()
{
    StringArray lines;
    for (auto& p : places) lines.add (p.name + "|" + (p.isNet() ? "smb://" + p.netKey : p.dir.getFullPathName()));
    if (settings != nullptr) { settings->setValue ("places", lines.joinIntoString ("\n")); settings->saveIfNeeded(); }
}

void PadRomplerEditor::rebuildPlacesBox()
{
    placesBox.clear (dontSendNotification);
    int current = 0;
    for (int i = 0; i < (int) places.size(); ++i)
    {
        const auto& p = places[(size_t) i];
        placesBox.addItem (p.name, i + 1);
        if (netActive ? p.netKey == currentNetKey : (! p.isNet() && p.dir == proc.browserRoot)) current = i + 1;
    }
    placesBox.addSeparator();
    placesBox.addItem ("Add a folder...", 1000);
    placesBox.addItem ("Add a network location...", 1002);
    placesBox.addItem ("Remove this location", 1001);
    if (current > 0) placesBox.setSelectedId (current, dontSendNotification);
    else placesBox.setText (netActive ? netBrowser.getLocation().name : proc.browserRoot.getFileName(), dontSendNotification);
}

void PadRomplerEditor::setBrowserRoot (const File& f)
{
    proc.browserRoot = f;
    netActive = false;
    currentNetKey.clear();
    netBrowser.setVisible (false);
    fileTree.setVisible (true);
    rebuildPlacesBox();
    if (f.isDirectory())
    {
        dirList.setDirectory (f, true, true);
        browserPath.setText (f.getFullPathName(), dontSendNotification);
    }
    else browserPath.setText (f.getFullPathName() + "  (not found - click Folder...)", dontSendNotification);
    fileTree.refresh();
    search.setRoot (f);
    updateSearchView();
}

void PadRomplerEditor::updateSearchView()
{
    searchBox.setEnabled (! netActive);
    searchBox.setTextToShowWhenEmpty (netActive ? "Search works in folders on this computer" : "Search samples (Ctrl+F)", muted);
    const bool searching = search.active() && ! netActive;
    search.setVisible (searching);
    fileTree.setVisible (! netActive && ! searching);
    netBrowser.setVisible (netActive);
    if (searching) browserPath.setText (search.status(), dontSendNotification);
    else if (netActive) browserPath.setText (netBrowser.currentDisplayPath(), dontSendNotification);
    else if (proc.browserRoot.isDirectory()) browserPath.setText (proc.browserRoot.getFullPathName(), dontSendNotification);
}

Array<File> PadRomplerEditor::browserItems() const
{
    if (netActive) return browserSelection();
    if (search.isVisible()) return search.selectedFiles();
    Array<File> fs;
    for (int i = 0; i < fileTree.getNumSelectedFiles(); ++i)
    {
        auto f = fileTree.getSelectedFile (i);
        if (f.existsAsFile() || f.isDirectory()) fs.add (f);
    }
    return fs;
}

Array<File> PadRomplerEditor::browserSelection() const
{
    if (netActive)                               // network: download (if needed) and hand over the local copies
        return const_cast<NetBrowser&> (netBrowser).selectedFilesNow();
    if (search.isVisible()) return search.selectedFiles();
    Array<File> fs;
    for (int i = 0; i < fileTree.getNumSelectedFiles(); ++i)
    {
        auto f = fileTree.getSelectedFile (i);
        if (f.existsAsFile()) fs.add (f);
    }
    return fs;
}

void PadRomplerEditor::dropFiles (int padIndex, const Array<File>& files)
{
    if (files.isEmpty()) return;
    const bool shift = ModifierKeys::getCurrentModifiersRealtime().isShiftDown();
    const bool anyFolder = std::any_of (files.begin(), files.end(), [] (const File& f) { return f.isDirectory(); });
    if (shift || (files.size() == 1 && ! anyFolder))        // one sample replaces the pad; Shift adds layers
    {
        Array<File> audio = KitFill::audioFiles (files);
        if (audio.isEmpty()) return;
        proc.assignFiles (padIndex, audio, shift);
        selectPad (padIndex);
        return;
    }
    fillPads (padIndex, files, false);                       // several samples or a folder: fill pads from here
}

int PadRomplerEditor::fillPads (int startPad, const Array<File>& filesOrFolders, bool wholeKit)
{
    auto audio = KitFill::audioFiles (filesOrFolders);
    if (audio.isEmpty()) { padsPage.showStatus ("No samples found there"); return 0; }
    const auto slots = KitFill::layout (audio, smartSort, wholeKit);
    const auto order = UI::padsByNote();
    const int startPos = (int) (std::find (order.begin(), order.end(), startPad) - order.begin());

    fillUndo.clear();
    for (int i = 0; i < PadLayout::numPads; ++i) fillUndo.push_back (proc.getPad (i));
    if (wholeKit) proc.clearAllPads();

    int filled = 0, left = 0, first = -1, last = -1;
    for (int k = 0; k < slots.size(); ++k)
    {
        if (slots[k] == File()) continue;
        if (startPos + k >= (int) order.size()) { ++left; continue; }
        const int pad = order[(size_t) (startPos + k)];
        proc.assignFiles (pad, { slots[k] }, false);
        const auto name = KitFill::padName (slots[k]);
        proc.updatePad (pad, [name] (PadState& p) { p.name = name; });
        if (first < 0) first = pad;
        last = pad; ++filled;
    }
    selectPad (first >= 0 ? first : startPad);
    String msg = String (filled) + (filled == 1 ? " sample" : " samples") + " on pads "
               + String (PadLayout::noteForPad (first >= 0 ? first : startPad)) + "-" + String (PadLayout::noteForPad (last >= 0 ? last : startPad));
    if (left > 0) msg << " (" << left << " didn't fit)";
    msg << ". Ctrl+Z puts the pads back.";
    padsPage.showStatus (msg);
    return filled;
}

bool PadRomplerEditor::undoFill()
{
    if (fillUndo.size() != (size_t) PadLayout::numPads) return false;
    for (int i = 0; i < PadLayout::numPads; ++i) proc.setPad (i, fillUndo[(size_t) i]);
    fillUndo.clear();
    padsPage.showStatus ("Pads put back as they were");
    return true;
}

void PadRomplerEditor::showFolderMenu (const File& folder)
{
    PopupMenu m;
    m.addSectionHeader (folder.getFileName());
    m.addItem (1, "Load folder as kit (replaces the pads)");
    m.addItem (2, "Fill pads from the selected pad (" + String (PadLayout::noteForPad (selectedPad)) + ")");
    m.addSeparator();
    m.addItem (3, "Sort by sound type (kicks, snares, hats... each on its own row)", true, smartSort);
    m.showMenuAsync (PopupMenu::Options(), [this, folder] (int r)
    {
        if (r == 1) { fillPads (UI::padsByNote().front(), { folder }, true); showTab (0); }
        else if (r == 2) { fillPads (selectedPad, { folder }, false); showTab (0); }
        else if (r == 3)
        {
            smartSort = ! smartSort;
            if (settings != nullptr) { settings->setValue ("smartSort", smartSort); settings->saveIfNeeded(); }
        }
    });
}

void PadRomplerEditor::openInSampler (const File& file)
{
    samplerPage.loadFile (file);
    showTab (1);
}

void PadRomplerEditor::selectPad (int index)
{
    selectedPad = jlimit (0, PadLayout::numPads - 1, index);
    proc.stepTarget = selectedPad;
    padsPage.refreshPanel();
    samplerPage.selectedPadChanged();
}

void PadRomplerEditor::previewNow (const File& f)
{
    lastPreviewed = f;
    lastPreviewMs = Time::getMillisecondCounter();
    proc.previewFile (f);
}

void PadRomplerEditor::selectionChanged()
{
    if (! previewToggle.getToggleState()) return;
    auto f = fileTree.getSelectedFile (0);
    if (f.existsAsFile() && fileTree.getNumSelectedFiles() == 1) previewNow (f);
}

void PadRomplerEditor::fileClicked (const File& f, const MouseEvent& e)
{
    if (e.mods.isPopupMenu() && f.isDirectory()) { showFolderMenu (f); return; }
    // Clicking the selected sample again plays it again (quick drum-hit auditioning).
    if (! previewToggle.getToggleState() || ! f.existsAsFile() || e.mods.isAnyModifierKeyDown()) return;
    if (f == lastPreviewed && Time::getMillisecondCounter() - lastPreviewMs < 250) return;   // just played by the selection change
    previewNow (f);
}

void PadRomplerEditor::fileDoubleClicked (const File& f)
{
    if (! f.existsAsFile()) return;
    if (currentTab == 1) samplerPage.loadFile (f);       // in the sampler: open for chopping
    else dropFiles (selectedPad, { f });                  // otherwise: put it on the selected pad
}

void PadRomplerEditor::saveKitAs (std::function<void (bool)> then)
{
    chooser = std::make_unique<FileChooser> ("Save kit", proc.browserRoot.getChildFile ("My Kit.flipkit"), "*.flipkit");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting,
                          [this, then] (const FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              const bool saved = f != File() && proc.saveKit (f.withFileExtension ("flipkit"));
                              if (then) then (saved);
                          });
}

void PadRomplerEditor::doClear (int what)
{
    if (what == 2) proc.newKit(); else proc.clearAllPads();
    selectPad (selectedPad);
    sequencerPage.selectTrack (what == 2 ? 0 : sequencerPage.getSelectedTrack());
    repaint();
}

void PadRomplerEditor::clearAllRequested()
{
    SafePointer<PadRomplerEditor> safe (this);
    auto* w = new AlertWindow ("Clear all", "What do you want to clear?\n\n"
                               "Clear the pads: removes every sample; your patterns stay.\n"
                               "New kit: clears the pads, every pattern and the Keys tracks.",
                               MessageBoxIconType::NoIcon);
    w->addButton ("Clear the pads", 1);
    w->addButton ("New kit", 2);
    w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
    w->enterModalState (true, ModalCallbackFunction::create ([safe] (int what)
    {
        if (safe == nullptr || what == 0) return;
        auto* ask = new AlertWindow ("Save your kit first?",
                                     what == 2 ? "Starting a new kit clears your pads, patterns and Keys tracks."
                                               : "This removes every sample from the pads.",
                                     MessageBoxIconType::NoIcon);
        ask->addButton ("Save...", 1);
        ask->addButton ("Don't save", 2);
        ask->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        ask->enterModalState (true, ModalCallbackFunction::create ([safe, what] (int choice)
        {
            if (safe == nullptr || choice == 0) return;
            if (choice == 2) { safe->doClear (what); return; }
            safe->saveKitAs ([safe, what] (bool saved) { if (saved && safe != nullptr) safe->doClear (what); });   // cancelled save = nothing cleared
        }), true);
    }), true);
}

void PadRomplerEditor::tempoPadModesChanged (bool on)
{
    proc.tempoPadModes = on;
    if (settings != nullptr) { settings->setValue ("tempoPadModes", on); settings->saveIfNeeded(); }
    if (! on) proc.ctrlMode = PadRomplerProcessor::ctrlNone;
    updateCtrlLabel();
}

void PadRomplerEditor::stopAllRequested()
{
    previewStrip.stop();
    samplerPage.stopAuditions();
    proc.stopAllSounds();
}

#if FLIPKIT_STEMS
void PadRomplerEditor::splitStemsRequested (const SamplePtr& sample)
{
    SafePointer<PadRomplerEditor> safe (this);
    runStemSplit (sample, [safe] (const File& folder, const Array<File>& stems)
    {
        if (safe == nullptr) return;
        PopupMenu m;
        m.addSectionHeader ("Stems saved to " + folder.getFileName());
        for (int i = 0; i < stems.size(); ++i)
            m.addItem (i + 1, "Open " + String (StemSeparator::stemName (i)) + " in the Sampler");
        m.addSeparator();
        m.addItem (100, "Show the folder");
        m.showMenuAsync (PopupMenu::Options(), [safe, stems, folder] (int r)
        {
            if (r == 100) folder.revealToUser();
            else if (r > 0 && safe != nullptr && r <= stems.size()) safe->openInSampler (stems[r - 1]);
        });
    });
}

// ---- Song to kit: split (or reuse the stems), find the grid and sections (or reuse them), pick a section, build.
void PadRomplerEditor::songToKitRequested (const SamplePtr& sample)
{
    if (sample == nullptr) return;
    if (SongKit::busy() || StemJob::busy())
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Song to kit", "Something is already being split. Wait for it to finish, or cancel it first.");
        return;
    }
    SafePointer<PadRomplerEditor> safe (this);
    auto& lib = decksPage.getLibrary();
    if (auto stems = lib.stemsFor (sample->file); stems.size() == Decks::numStems)   // split before (here or on a deck): reuse them
    {
        songToKitPrepare (sample, stems);
        return;
    }
    runStemSplit (sample, [safe, sample] (const File&, const Array<File>& stems)
    {
        if (safe == nullptr || stems.size() != Decks::numStems) return;
        auto& l = safe->decksPage.getLibrary();
        l.rememberStems (sample->file, stems);      // the decks get them too, and the next Song to kit skips the split
        l.changes.fetch_add (1);
        safe->songToKitPrepare (sample, stems);
    });
}

void PadRomplerEditor::songToKitPrepare (const SamplePtr& sample, const Array<File>& stems)
{
    auto& lib = decksPage.getLibrary();
    Decks::Analysis grid;
    double seconds = 0.0;
    const bool haveGrid = lib.cached (sample->file, grid, seconds) && grid.bpm >= 20.0;   // a grid fixed on a deck wins
    std::vector<SectionFinder::Part> parts;
    const bool haveParts = lib.sectionsFor (sample->file, parts) && ! parts.empty();
    SafePointer<PadRomplerEditor> safe (this);
    SongKit::prepare (proc, sample, stems, haveGrid ? &grid : nullptr, haveParts ? &parts : nullptr,
                      [safe] (const String& error, const SongKit::Prepared& p)
    {
        if (safe == nullptr) return;
        if (error.isNotEmpty())
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Song to kit", error);
            return;
        }
        auto& l = safe->decksPage.getLibrary();
        if (p.analysisIsNew) l.remember (p.track, p.analysis, p.seconds);
        if (p.partsAreNew) l.rememberSections (p.track, p.parts);
        l.flush();
        l.changes.fetch_add (1);
        safe->songToKitPick (p);
    });
}

void PadRomplerEditor::songToKitPick (const SongKit::Prepared& p)
{
    PopupMenu m;
    m.addSectionHeader ("Song to kit: which part of " + p.track.getFileNameWithoutExtension() + "?");
    m.addSectionHeader (p.plainBlocks ? String ("(no sections found: here it is in 8-bar blocks)")
                                      : String ("Each stem's first 8 bars of it go on a row of pads"));
    for (int i = 0; i < (int) p.parts.size(); ++i)
    {
        const auto bars = SongKit::sectionBars (p.parts[(size_t) i].start, SongKit::sectionEnd (p, i), p.analysis.bpm, p.analysis.beatOffset, 1);
        m.addItem (i + 1, SongKit::sectionLabel (p, i), ! bars.empty());
    }
    m.addSeparator();
    m.addItem (-1, "This replaces the pads (Ctrl+Z on the Pads tab puts them back)", false);
    SafePointer<PadRomplerEditor> safe (this);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&samplerPage).withMinimumWidth (380), [safe, p] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        auto& ed = *safe;
        ed.fillUndo.clear();
        for (int i = 0; i < PadLayout::numPads; ++i) ed.fillUndo.push_back (ed.proc.getPad (i));
        const auto res = SongKit::build (ed.proc, p, r - 1);
        if (res.error.isNotEmpty())
        {
            ed.undoFill();                                    // anything half-built goes, the old pads come back
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Song to kit", res.error);
            return;
        }
        ed.selectPad (0);
        ed.showTab (0);
        ed.padsPage.showStatus (res.message);
    });
}

bool PadRomplerEditor::splitStemsThen (const SamplePtr& sample, std::function<void (const Array<File>&)> done)
{
    runStemSplit (sample, [done] (const File&, const Array<File>& stems) { if (done) done (stems); });
    return true;
}

void PadRomplerEditor::runStemSplit (const SamplePtr& sample, std::function<void (const File&, const Array<File>&)> onDone)
{
    if (sample == nullptr) return;
    SafePointer<PadRomplerEditor> safe (this);

    if (StemJob::busy())
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "Splitting stems",
                                          "A split is already running. Wait for it to finish, or cancel it first.");
        return;
    }

    if (! StemSeparator::runtimeAvailable())
    {
        auto folder = StemSeparator::stemsFolder();
        folder.createDirectory();
        auto* w = new AlertWindow ("Stem splitting needs ONNX Runtime",
                                   "Stem splitting uses the free ONNX Runtime library, which isn't part of FlipKit64.\n\n"
                                   "Put the ONNX Runtime library (onnxruntime.dll on Windows, libonnxruntime.so on Linux and Chromebook) "
                                   "into this folder, then try again:\n\n" + folder.getFullPathName(),
                                   MessageBoxIconType::NoIcon);
        w->addButton ("Open the folder", 1);
        w->addButton ("Close", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([folder] (int r) { if (r == 1) folder.revealToUser(); }), true);
        return;
    }

    auto go = [safe, sample, onDone]
    {
        if (safe == nullptr) return;
        StemJob::start (sample, [safe, onDone] (const String& error, const File& folder, const Array<File>& stems)
        {
            if (error == "cancelled") return;
            if (error.isNotEmpty())
            {
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Couldn't split the stems", error);
                return;
            }
            if (safe != nullptr && onDone) onDone (folder, stems);
        });
    };

    if (StemSeparator::modelPresent()) { go(); return; }

    auto* ask = new AlertWindow ("Download the stem model?",
                                 "Splitting stems needs a one-time download of the HTDemucs model (about 110 MB) from Hugging Face "
                                 "(HRSadeghi/demucs-onnx). It is saved on this computer and everything runs locally after that.\n\n"
                                 "The model's weights come from Meta's Demucs, whose licence terms are worth a look before you use stems commercially.",
                                 MessageBoxIconType::NoIcon);
    ask->addButton ("Download and split", 1);
    ask->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
    ask->enterModalState (true, ModalCallbackFunction::create ([go] (int r) { if (r == 1) go(); }), true);
}
#endif

void PadRomplerEditor::padLightsChanged (bool on)
{
    proc.padLights = on;
    if (settings != nullptr) { settings->setValue ("padLights", on); settings->saveIfNeeded(); }
}

void PadRomplerEditor::easyLayoutChanged (int layout)
{
    proc.easyLayout = jlimit (0, 2, layout);
    if (settings != nullptr) { settings->setValue ("easyLayout", proc.easyLayout.load()); settings->saveIfNeeded(); }
}

void PadRomplerEditor::velocityModeChanged (int mode)
{
    proc.velocityMode = jlimit (0, 2, mode);
    if (settings != nullptr) { settings->setValue ("velocityMode", proc.velocityMode.load()); settings->saveIfNeeded(); }
}

void PadRomplerEditor::transportButtonsChanged()
{
    if (settings == nullptr) return;
    const char* keys[] = { "transportStop", "transportPlay", "transportRecord" };
    for (int b = 0; b < PadRomplerProcessor::numTransportButtons; ++b) settings->setValue (keys[b], proc.transportMsg[b].load());
    settings->saveIfNeeded();
}

void PadRomplerEditor::padNotesChanged()
{
    if (settings != nullptr)
    {
        if (proc.padNotesAreDefault()) settings->removeValue ("padNotes");
        else
        {
            StringArray notes;
            for (int p = 0; p < PadLayout::numPads; ++p) notes.add (String (proc.getPadNote (p)));
            settings->setValue ("padNotes", notes.joinIntoString (","));
        }
        settings->saveIfNeeded();
    }
    for (auto* b : padsPage.padButtons) b->repaint();
}

void PadRomplerEditor::scratchControlsChanged()
{
    if (settings != nullptr)
    {
        settings->setValue ("scratchPlatter", proc.scratchPlatterMsg.load());
        settings->setValue ("scratchCut", proc.scratchCutMsg.load());
        settings->setValue ("searchKnob", proc.searchKnobMsg.load());
        settings->setValue ("sectionKnob", proc.sectionKnobMsg.load());
        settings->setValue ("scratchTouch", proc.scratchTouchMsg.load());
        for (int set = 1; set < PadRomplerProcessor::numControlSets; ++set)
        {
            const String d = set == 1 ? "A" : "B";
            settings->setValue ("platter" + d, proc.platterMsgs[set].load());
            settings->setValue ("touch" + d, proc.touchMsgs[set].load());
            settings->setValue ("search" + d, proc.searchMsgs[set].load());
            settings->setValue ("section" + d, proc.sectionMsgs[set].load());
        }
        settings->setValue ("scratchTicksPerTurn", proc.scratchTicksPerTurn.load());
        settings->setValue ("scratchLetGoMs", (double) proc.scratchLetGoMs.load());
        settings->setValue ("scratchSensitivity", (double) proc.scratchSensitivity.load());
        settings->saveIfNeeded();
    }
    padsPage.scratchPanel.refresh();
}

void PadRomplerEditor::learnScratchControl (int which, int set)
{
    proc.scratchLearnSet = jlimit (0, PadRomplerProcessor::numControlSets - 1, set);
    String msg;
    if (which == PadRomplerProcessor::learnPlatter)
        msg = "Move the knob, touch strip or pitch bend that should scratch the record.\n\n"
              "Turn it up to push the record forwards, down to pull it back.";
    else if (which == PadRomplerProcessor::learnPlatterJog)
        msg = "Turn the jog wheel or endless knob that should scratch the record, a click or two forwards (clockwise).";
    else if (which == PadRomplerProcessor::learnCut)
        msg = "Move the fader, or press the pad or button, that should cut the sound.\n\n"
              "A fader cuts at the bottom; a pad or button cuts while you hold it.";
    else if (which == PadRomplerProcessor::learnSearch)
        msg = "Turn the endless knob or jog wheel that should search through the song, a click or two forwards (clockwise).\n\n"
              "On the Decks tab it moves the deck you last clicked a bar per click, staying in time.";
    else if (which == PadRomplerProcessor::learnSearchAbs)
        msg = "Turn the knob that should search through the song.\n\n"
              "On the Decks tab it moves the deck you last clicked a bar per step, staying in time.";
    else if (which == PadRomplerProcessor::learnSection)
        msg = "Turn the endless knob or jog wheel that should jump between the song's sections (intro, verse, chorus...), a click forwards.\n\n"
              "On the Decks tab it moves the deck you last clicked a section per click, landing in time.";
    else if (which == PadRomplerProcessor::learnSectionAbs)
        msg = "Turn the knob that should jump between the song's sections (intro, verse, chorus...).\n\n"
              "On the Decks tab it moves the deck you last clicked a section per few steps, landing in time.";
    else if (which == PadRomplerProcessor::learnTouch)
        msg = "Touch the top of the jog wheel (without turning it), then let go.\n\n"
              "From then on the record is held exactly while you touch the jog, however still your finger is, "
              "and spins again the moment you let go.";
    else if (which == PadRomplerProcessor::learnTurn)
        msg = turnMessage (0);
    else return;
    scratchLearnSeen = proc.scratchLearned.load();
    proc.scratchTurnCount = 0;
    turnShown = 0;
    proc.scratchLearn = which;
    const String title = set == 1 ? "Controller: deck A" : set == 2 ? "Controller: deck B" : "Controller";
    if (set > 0 && which != PadRomplerProcessor::learnTurn && which != PadRomplerProcessor::learnCut)
        msg << "\n\nThis one is for deck " << (set == 1 ? "A" : "B") << " only, whichever deck you click.";
    scratchLearnWindow = std::make_unique<AlertWindow> (title, msg, MessageBoxIconType::NoIcon, this);
    if (which == PadRomplerProcessor::learnTurn)
    {
        scratchLearnWindow->addButton ("Done", 1, KeyPress (KeyPress::returnKey));
        scratchLearnWindow->addButton ("Start again", 2);
    }
    scratchLearnWindow->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
    scratchLearnWindow->enterModalState (true, ModalCallbackFunction::create ([this, which, set] (int result)
    {
        if (which == PadRomplerProcessor::learnTurn && result == 2)
        {   // count again from zero
            scratchLearnWindow.reset();
            learnScratchControl (which, set);
            return;
        }
        if (which == PadRomplerProcessor::learnTurn && result == 1)
        {
            const int n = proc.scratchTurnCount.load();
            if (n >= 8) proc.scratchTicksPerTurn = n;
        }
        proc.scratchLearn = PadRomplerProcessor::learnNone;
        scratchControlsChanged();
    }), false);
}

String PadRomplerEditor::turnMessage (int counted)
{
    return "Turn the jog wheel exactly one full turn (use a mark on it), then press Done.\n\n"
           "FlipKit64 counts its steps, so that one turn of your jog turns the record once.\n\n"
           "Counted so far: " + String (counted) + " steps" + (counted > 0 && counted < 8 ? "  (keep going)" : "");
}

void PadRomplerEditor::scratchLearnTick()
{
    if (scratchLearnWindow != nullptr && proc.scratchLearn.load() == PadRomplerProcessor::learnTurn)
    {   // counting a turn: show the count as it goes
        const int n = proc.scratchTurnCount.load();
        if (n != turnShown) { turnShown = n; scratchLearnWindow->setMessage (turnMessage (n)); }
        return;
    }
    if (scratchLearnWindow == nullptr || proc.scratchLearned.load() == scratchLearnSeen) return;
    scratchLearnSeen = proc.scratchLearned.load();
    scratchLearnWindow->exitModalState (1);             // taught: close (the callback saves it)
    scratchLearnWindow.reset();
}

void PadRomplerEditor::padLearnMessage()
{
    if (padLearnWindow == nullptr || learnPad < 0) return;
    const int r = learnPad / PadLayout::cols, c = learnPad % PadLayout::cols;
    padLearnWindow->setMessage ("Hit the pad on your controller that should play FlipKit64 pad "
                                + String (PadLayout::noteForPad (learnPad)) + " (row " + String (r + 1) + ", column " + String (c + 1) + ").\n\n"
                                + (learnInOrder ? "Then keep going: each hit teaches the next pad, left to right, top to bottom. Press Done when you've taught enough."
                                                : "It learns the next note your controller sends."));
}

void PadRomplerEditor::learnPadNotes (int firstPad, bool inOrder)
{
    if (! isPositiveAndBelow (firstPad, PadLayout::numPads)) return;
    learnPad = firstPad;
    learnInOrder = inOrder;
    learnSeen = proc.padLearned.load();
    selectPad (learnPad);
    proc.padLearn = learnPad;
    padLearnWindow = std::make_unique<AlertWindow> ("MIDI learn", "", MessageBoxIconType::NoIcon, this);
    padLearnMessage();
    padLearnWindow->addButton (inOrder ? "Done" : "Cancel", 0, KeyPress (KeyPress::escapeKey));
    padLearnWindow->enterModalState (true, ModalCallbackFunction::create ([this] (int)
    {
        proc.padLearn = -1;
        learnPad = -1;
        padNotesChanged();
    }), false);
}

void PadRomplerEditor::padLearnTick()
{
    if (padLearnWindow == nullptr || learnPad < 0) return;
    const int seen = proc.padLearned.load();
    if (seen == learnSeen) return;                       // nothing taught yet
    learnSeen = seen;
    padNotesChanged();
    if (learnInOrder && learnPad + 1 < PadLayout::numPads)
    {
        ++learnPad;
        selectPad (learnPad);
        proc.padLearn = learnPad;
        padLearnMessage();
        return;
    }
    padLearnWindow->exitModalState (0);                 // taught: close
    padLearnWindow.reset();
}

void PadRomplerEditor::midiLogChanged (bool on)
{
    if (! on)
    {
        drainMidiLog();
        proc.midiLog = false;
        if (logStream != nullptr) { logStream->writeText ("--- log stopped\n", false, false, "\n"); logStream->flush(); }
        logStream.reset();
        return;
    }
    // Next to FlipKit64.exe when it can write there (the standalone), else in Documents.
    auto dir = File::getSpecialLocation (File::currentExecutableFile).getParentDirectory();
    logFile = dir.getChildFile ("FlipKit64 MIDI log.txt");
    if (! dir.hasWriteAccess() || PluginHostType::getPluginLoadedAs() != AudioProcessor::wrapperType_Standalone)
        logFile = File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("FlipKit64 MIDI log.txt");
    logFile.getParentDirectory().createDirectory();
    logFile.deleteFile();
    logStream = std::make_unique<FileOutputStream> (logFile);
    if (logStream->failedToOpen()) { logStream.reset(); return; }
    logStream->writeText ("FlipKit64 MIDI log, " + Time::getCurrentTime().toString (true, true) + ", " + String (proc.logRate(), 0) + " Hz\n"
                          , false, false, "\n");
    {   // the settings that decide how Keys notes sound
        String ctx;
        const char* modes[] = { "One-shot", "Hold", "Toggle" };
        for (int t = 0; t < Keys::numTracks; ++t)
        {
            auto& kt = proc.keysTracks[t];
            const int src = kt.sourcePad.load();
            ctx << "Keys " << (t + 1) << " (" << kt.name << "): ";
            if (src < 0) { ctx << "no sound\n"; continue; }
            ctx << "pad " << PadLayout::noteForPad (src) << ", root " << kt.root.load() << ", slices " << kt.sliceCount.load()
                << ", mono " << (kt.mono.load() ? "on" : "off") << ", glide " << kt.glideMs.load() << " ms, level " << kt.level.load() << "\n";
            const int nPads = jmax (1, kt.sliceCount.load());
            for (int k = 0; k < jmin (nPads, 8); ++k)
            {
                const int pi = PadLayout::padForNote (PadLayout::noteForPad (src) + k);
                if (pi < 0) break;
                if (auto p = proc.getPad (pi); p != nullptr && ! p->layers.empty())
                    ctx << "    pad " << PadLayout::noteForPad (pi) << " \"" << p->name << "\": " << modes[jlimit (0, 2, (int) p->play)]
                        << ", gain " << String (p->gain, 2) << ", attack " << p->attackMs << " decay " << p->decayMs << " sustain " << String (p->sustain, 2)
                        << " release " << p->releaseMs << " ms, layers " << (int) p->layers.size() << ", mono " << (p->mono ? "on" : "off")
                        << ", choke " << p->choke << "\n";
            }
        }
        ctx << "Pads play Keys track: " << (proc.keysInput.load() >= 0 ? String (proc.keysInput.load() + 1) : String ("none (drums)")) << "\n\ntime (s)  what\n";
        logStream->writeText (ctx, false, false, "\n");
    }
    while (proc.logFifo.getNumReady() > 0) { int s1, n1, s2, n2; proc.logFifo.prepareToRead (proc.logFifo.getNumReady(), s1, n1, s2, n2); proc.logFifo.finishedRead (n1 + n2); }
    proc.midiLog = true;
}

void PadRomplerEditor::drainMidiLog()
{
    if (logStream == nullptr) return;
    auto& f = proc.logFifo;
    const int ready = f.getNumReady();
    if (ready <= 0) return;
    int s1, n1, s2, n2;
    f.prepareToRead (ready, s1, n1, s2, n2);
    const double rate = jmax (1.0, proc.logRate());
    auto who = [] (const PadRomplerProcessor::LogEvent& e)
    {
        if (e.track >= 0) return "Keys " + String (e.track + 1);
        if (e.pad >= 0) return "pad " + String (PadLayout::noteForPad (e.pad));
        return String ("preview");
    };
    auto line = [&] (const PadRomplerProcessor::LogEvent& e)
    {
        String t = String (e.clock / rate, 3).paddedLeft (' ', 9) + "  ";
        using E = PadRomplerProcessor::LogEvent;
        switch (e.kind)
        {
            case E::midi:
            {
                String hex;
                for (int k = 0; k < jmin (3, e.size); ++k) hex << String::toHexString (e.bytes[k]).paddedLeft ('0', 2).toUpperCase() << " ";
                const int st = e.bytes[0] & 0xF0, ch = (e.bytes[0] & 0x0F) + 1;
                String what;
                if (e.bytes[0] == 0xF0) what = "SysEx, " + String (e.size) + " bytes";
                else if (st == 0x90 && e.bytes[2] > 0) what = "note on   ch " + String (ch) + "  note " + String (e.bytes[1]) + "  velocity " + String (e.bytes[2]);
                else if (st == 0x80 || st == 0x90) what = "note off  ch " + String (ch) + "  note " + String (e.bytes[1]);
                else if (st == 0xA0) what = "pressure  ch " + String (ch) + "  note " + String (e.bytes[1]) + "  " + String (e.bytes[2]);
                else if (st == 0xB0) what = "CC        ch " + String (ch) + "  " + String (e.bytes[1]) + " = " + String (e.bytes[2]);
                else if (st == 0xD0) what = "channel pressure ch " + String (ch) + "  " + String (e.bytes[1]);
                else if (st == 0xE0) what = "pitch bend ch " + String (ch);
                return t + "MIDI   " + hex.paddedRight (' ', 10) + what;
            }
            case E::soundStart:
                return t + "  sound starts   " + who (e) + "  volume " + String (e.a, 3)
                     + (std::abs (e.b) > 0.01f ? "  pitch " + String (e.b, 1) : String())
                     + (e.gate < 0 ? "  (until let go)" : e.gate > 0 ? "  (for " + String (roundToInt (e.gate / rate * 1000.0)) + " ms)" : "  (one-shot)");
            case E::soundRelease:
                return t + "  sound let go   " + who (e) + "  after " + String (roundToInt (e.a * 1000.0f)) + " ms, level " + String (e.b, 2)
                     + (e.how == 2 ? "  (quick fade: stopped, choked or cut by the next note)" : "  (release)");
            case E::soundEnd:
            {
                const char* how[] = { "reached the end of the sample", "release finished", "faded out after being cut", "decayed to silence" };
                return t + "  sound ends     " + who (e) + "  after " + String (roundToInt (e.a * 1000.0f)) + " ms  (" + how[jlimit (0, 3, e.how)] + ")";
            }
            case E::soundStolen:
                return t + "  sound CUT OFF  " + who (e) + "  after " + String (roundToInt (e.a * 1000.0f)) + " ms  (out of voices: a new sound took its place)";
            default: return t + "?";
        }
    };
    String out;
    for (int i = 0; i < n1; ++i) out << line (proc.logBuf[s1 + i]) << "\n";
    for (int i = 0; i < n2; ++i) out << line (proc.logBuf[s2 + i]) << "\n";
    f.finishedRead (n1 + n2);
    logStream->writeText (out, false, false, "\n");
    logStream->flush();
}

void PadRomplerEditor::updateCtrlLabel()
{
    String t;
    if (proc.tempoPadModes.load())
        switch (proc.ctrlMode.load())
        {
            case PadRomplerProcessor::ctrlPads:     t = "TEMPOPAD: PADS"; break;
            case PadRomplerProcessor::ctrlSteps:    t = "TEMPOPAD: STEPS"; break;
            case PadRomplerProcessor::ctrlPatterns: t = "TEMPOPAD: PATTERNS"; break;
            default: break;
        }
    ctrlLabel.setText (t, dontSendNotification);
}

void PadRomplerEditor::timerCallback()
{
    sequencerPage.historyTick();
    drainMidiLog();
    padLearnTick();
    scratchLearnTick();
    // Follow the TempoPAD's mode buttons: User/Easy open the sequencer, Drum goes back.
    const int mode = proc.ctrlMode.load();
    if (mode != lastCtrlMode)
    {
        const bool toSeq = mode == PadRomplerProcessor::ctrlSteps || mode == PadRomplerProcessor::ctrlPatterns;
        if (proc.tempoPadModes.load())
        {
            if (toSeq && currentTab != 2) { tabBeforeCtrl = currentTab; showTab (2); }
            if (mode == PadRomplerProcessor::ctrlSteps) selectPad (proc.stepTarget.load());
            if (mode == PadRomplerProcessor::ctrlPads && tabBeforeCtrl >= 0) { showTab (tabBeforeCtrl); tabBeforeCtrl = -1; }
        }
        lastCtrlMode = mode;
        updateCtrlLabel();
        sequencerPage.ctrlModeChanged();
    }
    // Steps picked on the TempoPAD (Easy mode's bottom half): the screen follows
    if (mode == PadRomplerProcessor::ctrlSteps && proc.tempoPadModes.load() && proc.stepTarget.load() != selectedPad)
        selectPad (proc.stepTarget.load());
    previewStrip.tick();
    if (padsPage.isVisible()) padsPage.tick();
    samplerPage.tick();
    if (sequencerPage.isVisible()) sequencerPage.tick();
}

void PadRomplerEditor::paint (Graphics& g)
{
    g.fillAll (bg);
    auto top = getLocalBounds().removeFromTop (52);
    g.setColour (text);
    g.setFont (Font (20.0f, Font::bold));
    g.drawText ("FLIPKIT64", top.reduced (16, 0), Justification::centredLeft);
    g.setColour (accent);
    g.setFont (Font (11.0f, Font::bold));
    g.drawText (FLIPKIT_VERSION_LABEL, top.reduced (16, 0).withTrimmedLeft (122).withTrimmedTop (4), Justification::centredLeft);

    g.setColour (panel);
    g.fillRoundedRectangle (browserArea.toFloat(), 8.0f);
    g.setColour (muted);
    g.setFont (Font (11.0f, Font::bold));
    g.drawText ("SAMPLES", browserArea.reduced (12, 8).removeFromTop (16), Justification::centredLeft);
}

void PadRomplerEditor::resized()
{
    auto area = getLocalBounds();
    auto top = area.removeFromTop (52).reduced (16, 12);
    top.removeFromLeft (205);
    for (auto& t : tabButtons) { t.setBounds (top.removeFromLeft (98)); top.removeFromLeft (4); }
    popButton.setBounds (top.removeFromLeft (28));
    masterSlider.setBounds (top.removeFromRight (124));
    masterLabel.setBounds (top.removeFromRight (50));
    top.removeFromRight (12);
    themeButton.setBounds (top.removeFromRight (62));
    top.removeFromRight (6);
    loadKitButton.setBounds (top.removeFromRight (86));
    top.removeFromRight (6);
    saveKitButton.setBounds (top.removeFromRight (86));
    top.removeFromRight (6);
    supportLink.setBounds (top.removeFromRight (122));
    ctrlLabel.setBounds (top.reduced (6, 0));

    area.reduce (12, 0);
    area.removeFromBottom (12);
    browserArea = area.removeFromLeft (270);
    area.removeFromLeft (12);
    contentArea = area;
    for (int t = 0; t < numTabs; ++t)
        if (! isPoppedOut (t)) page (t)->setBounds (contentArea);   // a page in its own window fills that window
    poppedNote.setBounds (contentArea);

    auto br = browserArea.reduced (10);
    br.removeFromTop (22);
    auto bTop = br.removeFromTop (26);
    previewToggle.setBounds (bTop.removeFromRight (124));
    bTop.removeFromRight (6);
    placesBox.setBounds (bTop);
    br.removeFromTop (6);
    searchBox.setBounds (br.removeFromTop (26));
    br.removeFromTop (4);
    browserPath.setBounds (br.removeFromTop (18));
    br.removeFromTop (4);
    previewStrip.setBounds (br.removeFromBottom (PreviewStrip::preferredHeight));
    br.removeFromBottom (4);
    fileTree.setBounds (br);
    netBrowser.setBounds (br);
    search.setBounds (br);
}

bool PadRomplerEditor::keyPressed (const KeyPress& key)
{
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'F' || key.getKeyCode() == 'f') && ! netActive)
    {
        searchBox.grabKeyboardFocus();
        searchBox.selectAll();
        return true;
    }
    if (key == KeyPress::spaceKey)
    {
        // Space plays / pauses; if the selected file isn't the one in the player, load it first.
        const auto sel = netActive ? Array<File>() : browserSelection();
        auto current = proc.playerSampleRef();
        if (sel.size() == 1 && (current == nullptr || current->file != sel[0]))
            proc.previewFile (sel[0]);
        else
            previewStrip.togglePlay();
        return true;
    }
    if (key == KeyPress::escapeKey) { previewStrip.stop(); samplerPage.stopAuditions(); proc.stopAllSounds(); return true; }
    const auto cmd = key.getModifiers().isCommandDown();
    if (cmd && (key.getKeyCode() == 'Z' || key.getKeyCode() == 'z'))
    {
        if (currentTab == 0 && ! key.getModifiers().isShiftDown() && undoFill()) return true;   // Pads tab: undo the last fill
        if (key.getModifiers().isShiftDown()) sequencerPage.redo(); else sequencerPage.undo();
        return true;
    }
    if (cmd && (key.getKeyCode() == 'Y' || key.getKeyCode() == 'y')) { sequencerPage.redo(); return true; }
    return false;
}

void PadRomplerEditor::showNetPlace (const String& key)
{
    Net::Location l;
    if (! netLib->findLocation (key, l)) return;
    netActive = true;
    currentNetKey = l.key();
    fileTree.setVisible (false);
    netBrowser.setVisible (true);
    netBrowser.setLocation (l);
    browserPath.setText (netBrowser.currentDisplayPath(), dontSendNotification);
    rebuildPlacesBox();
    updateSearchView();
}

void PadRomplerEditor::openNetworkDialog (const Net::Location& prefill, bool editing)
{
    auto* w = new AlertWindow (editing ? "Edit network location" : "Add a network location",
                               "A shared folder on your PC. To share one: on the PC, right-click the folder > "
                               "Properties > Sharing > Advanced Sharing > Share this folder.",
                               MessageBoxIconType::NoIcon);
    w->addTextEditor ("server", prefill.server, "PC name or IP address (e.g. 192.168.1.20)");
    w->addTextEditor ("share", prefill.share, "Shared folder name (e.g. Music)");
    w->addTextEditor ("folder", prefill.folder.replaceCharacter ('/', '\\'), "Start in a subfolder (optional)");
    w->addTextEditor ("user", prefill.user, "Windows username or Microsoft account email");
    w->addTextEditor ("password", prefill.password, "Password", true);
    w->addTextEditor ("name", prefill.name, "Name in FlipKit64 (optional)");
    w->addButton (editing ? "Save" : "Add", 1, KeyPress (KeyPress::returnKey));
    w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));

    SafePointer<PadRomplerEditor> safe (this);
    const auto oldKey = prefill.key();
    w->enterModalState (true, ModalCallbackFunction::create ([safe, w, editing, oldKey] (int result)
    {
        if (result != 1 || safe == nullptr) return;
        Net::Location l;
        l.server   = w->getTextEditorContents ("server").trim();
        l.share    = w->getTextEditorContents ("share").trim();
        l.folder   = Net::joinPath ({}, w->getTextEditorContents ("folder"));
        l.user     = w->getTextEditorContents ("user").trim();
        l.password = w->getTextEditorContents ("password");
        l.name     = w->getTextEditorContents ("name").trim();

        // Accept a pasted path like \\PC\Music\Drum Kits in the PC field.
        auto full = l.server.replaceCharacter ('\\', '/').trimCharactersAtStart ("/");
        if (full.startsWithIgnoreCase ("smb:")) full = full.substring (4).trimCharactersAtStart ("/");
        if (full.containsChar ('/'))
        {
            auto parts = StringArray::fromTokens (full, "/", "");
            parts.removeEmptyStrings();
            l.server = parts[0];
            if (parts.size() > 1 && l.share.isEmpty()) l.share = parts[1];
            if (parts.size() > 2 && l.folder.isEmpty()) { parts.removeRange (0, 2); l.folder = parts.joinIntoString ("/"); }
        }
        if (l.server.isEmpty() || l.share.isEmpty())
        {
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Network location",
                                              "Please enter both the PC (name or IP address) and the shared folder name.");
            return;
        }
        if (l.name.isEmpty()) l.name = l.folder.isNotEmpty() ? l.folder.fromLastOccurrenceOf ("/", false, false) : l.share;

        auto& ed = *safe;
        if (editing && oldKey != l.key())
        {
            ed.netLib->removeLocation (oldKey);
            for (auto& p : ed.places) if (p.netKey == oldKey) p.netKey = l.key();
        }
        ed.netLib->saveLocation (l);
        bool known = false;
        for (auto& p : ed.places)
            if (p.netKey == l.key()) { p.name = l.name; known = true; }
        if (! known) ed.places.push_back ({ l.name, {}, l.key() });
        ed.savePlaces();
        ed.showNetPlace (l.key());
    }), true);
}
