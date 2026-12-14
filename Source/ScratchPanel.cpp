#include "ScratchPanel.h"

using namespace juce;
using namespace UI;

ScratchPanel::ScratchPanel (EditorContext& c) : ctx (c), proc (c.getProc())
{
    addAndMakeVisible (cutButton);
    cutButton.setTooltip ("Hold to cut the sound, like pulling the crossfader. Teach a pad or fader to it with Controller...");
    styleButton (controlsButton);
    controlsButton.setTooltip ("Scratch from a controller: a knob, touch strip, jog wheel or pitch bend for the record, a fader or pad for Cut");
    controlsButton.onClick = [this] { showControlsMenu(); };
    addAndMakeVisible (controlsButton);
    help.setText ("Drag the record round to scratch. The pad plays it from the start.", dontSendNotification);
    styleLabel (help, 11.0f);
    help.setMinimumHorizontalScale (1.0f);
    help.setJustificationType (Justification::topLeft);
    help.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (help);
    styleLabel (mapped, 10.5f, muted);
    mapped.setJustificationType (Justification::topLeft);
    mapped.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (mapped);
    refresh();
}

ScratchPanel::~ScratchPanel()
{
    proc.scratchHand = false;
    proc.scratchCutButton = false;
}

String ScratchPanel::describePlatter (int code)
{
    if (code == 0) return "not set";
    const int type = code >> 16, ch = (code >> 8) & 0xFF, num = code & 0x7F;
    String s = type == Scratch::platterBend ? String ("pitch bend")
             : (type == Scratch::platterCC ? "CC " : "jog CC ") + String (num);
    return s + (ch > 0 ? ", ch " + String (ch) : String());
}

String ScratchPanel::describeCut (int code)
{
    if (code == 0) return "not set";
    const int type = code >> 16, ch = (code >> 8) & 0xFF, num = code & 0x7F;
    return (type == Scratch::cutCC ? "fader CC " : "note ") + String (num) + (ch > 0 ? ", ch " + String (ch) : String());
}

void ScratchPanel::refresh()
{
    mapped.setText ("Record: " + describePlatter (proc.scratchPlatterMsg.load())
                    + "\nCut: " + describeCut (proc.scratchCutMsg.load()), dontSendNotification);
    repaint();
}

void ScratchPanel::visibilityChanged()
{
    if (isVisible()) startTimerHz (40);
    else { stopTimer(); proc.scratchHand = false; proc.scratchCutButton = false; dragging = false; }
}

void ScratchPanel::timerCallback()
{
    const bool live = proc.scratchLive.load() && proc.scratchDeck.load() == ctx.getSelectedPad();
    const double pos = live ? proc.scratchPosSec.load() : 0.0;
    const double len = proc.scratchLenSec.load();
    const float angle = (float) (pos / Scratch::secondsPerTurn * MathConstants<double>::twoPi);
    const float progress = live && len > 0.0 ? (float) jlimit (0.0, 1.0, pos / len) : 0.0f;
    const float cut = proc.scratchCutLevel.load();
    if (live != shownLive || std::abs (angle - shownAngle) > 1.0e-3f || std::abs (progress - shownProgress) > 1.0e-3f || cut != shownCut)
    {
        shownLive = live; shownAngle = angle; shownProgress = progress;
        if (cut != shownCut) { shownCut = cut; cutButton.repaint(); }
        repaint();
    }
}

Rectangle<float> ScratchPanel::platterArea() const
{
    auto r = getLocalBounds().toFloat().reduced (4.0f);
    const float side = jmin (r.getHeight(), r.getWidth() * 0.58f);
    return r.removeFromLeft (side).withSizeKeepingCentre (side, side);
}

void ScratchPanel::resized()
{
    auto r = getLocalBounds().reduced (4);
    r.removeFromLeft ((int) platterArea().getWidth() + 12);
    help.setBounds (r.removeFromTop (44));
    controlsButton.setBounds (r.removeFromBottom (24));
    r.removeFromBottom (4);
    mapped.setBounds (r.removeFromBottom (30));
    r.removeFromBottom (4);
    cutButton.setBounds (r.withSizeKeepingCentre (r.getWidth(), jmin (r.getHeight(), 64)));
}

void ScratchPanel::paint (Graphics& g)
{
    g.setColour (well());
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

    const auto p = platterArea();
    drawRecord (g, p, shownAngle, padHue (ctx.getSelectedPad()), shownLive ? shownProgress : 0.0f);
    const auto pad = proc.getPad (ctx.getSelectedPad());
    if (pad->layers.empty())
    {
        g.setColour (text.withAlpha (0.8f));
        g.setFont (Font (12.0f));
        g.drawFittedText ("Drop a sample\non this pad", p.toNearestInt(), Justification::centred, 2);
    }
}

void ScratchPanel::drawRecord (Graphics& g, Rectangle<float> p, float angle, Colour labelCol, float progress)
{
    const auto c = p.getCentre();
    const float rad = p.getWidth() * 0.5f;

    // platter and slipmat
    g.setColour (line.darker (0.3f));
    g.fillEllipse (p);
    // where the record is: an arc round the edge from the cue
    if (progress > 0.0f)
    {
        Path arc;
        arc.addCentredArc (c.x, c.y, rad - 2.0f, rad - 2.0f, 0.0f, 0.0f, progress * MathConstants<float>::twoPi, true);
        g.setColour (accent);
        g.strokePath (arc, PathStrokeType (3.0f));
    }
    // the record: black vinyl with grooves
    const float vr = rad - 6.0f;
    g.setColour (Colour (0xff101012));
    g.fillEllipse (c.x - vr, c.y - vr, vr * 2.0f, vr * 2.0f);
    g.setColour (Colours::white.withAlpha (0.06f));
    for (float gr = vr * 0.42f; gr < vr - 2.0f; gr += 4.0f)
        g.drawEllipse (c.x - gr, c.y - gr, gr * 2.0f, gr * 2.0f, 1.0f);

    // label, turning with the record, with a mark so the movement shows
    const float lr = vr * 0.36f;
    g.setColour (labelCol);
    g.fillEllipse (c.x - lr, c.y - lr, lr * 2.0f, lr * 2.0f);
    const AffineTransform spin = AffineTransform::rotation (angle, c.x, c.y);
    Path mark;
    mark.addRectangle (c.x - 1.5f, c.y - vr + 3.0f, 3.0f, vr - lr - 6.0f);    // a white line on the vinyl, like tape on a record
    g.setColour (Colours::white.withAlpha (0.85f));
    g.fillPath (mark, spin);
    Path labelMark;
    labelMark.addRectangle (c.x - 1.0f, c.y - lr + 2.0f, 2.0f, lr * 0.55f);
    g.setColour (ink.withAlpha (0.8f));
    g.fillPath (labelMark, spin);
    g.setColour (ink);
    g.fillEllipse (c.x - 3.0f, c.y - 3.0f, 6.0f, 6.0f);              // spindle
}

void ScratchPanel::CutButton::paint (Graphics& g)
{
    const bool cut = proc.scratchCutLevel.load() < 0.5f;
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (cut ? rec : panel.brighter (0.1f));
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (cut ? rec.brighter (0.3f) : line);
    g.drawRoundedRectangle (r, 6.0f, 1.5f);
    g.setColour (cut ? Colours::white : text);
    g.setFont (Font (16.0f, Font::bold));
    g.drawText ("CUT", r, Justification::centred);
}

void ScratchPanel::mouseDown (const MouseEvent& e)
{
    const auto p = platterArea();
    if (p.getCentre().getDistanceFrom (e.position) > p.getWidth() * 0.5f) return;
    if (proc.getPad (ctx.getSelectedPad())->layers.empty()) return;
    proc.scratchDeck = ctx.getSelectedPad();
    const auto d = e.position - p.getCentre();
    lastAngle = std::atan2 (d.y, d.x);
    dragging = true;
    proc.scratchHand = true;                         // the record stops under your hand
}

void ScratchPanel::mouseDrag (const MouseEvent& e)
{
    if (! dragging) return;
    const auto d = e.position - platterArea().getCentre();
    if (d.getDistanceFromOrigin() < 8.0f) return;   // too close to the spindle to read an angle
    const double a = std::atan2 (d.y, d.x);
    double delta = a - lastAngle;
    if (delta > MathConstants<double>::pi) delta -= MathConstants<double>::twoPi;
    if (delta < -MathConstants<double>::pi) delta += MathConstants<double>::twoPi;
    lastAngle = a;
    proc.scratchMove (delta / MathConstants<double>::twoPi * Scratch::secondsPerTurn);   // clockwise = forwards
}

void ScratchPanel::mouseUp (const MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    proc.scratchHand = false;                        // let go: the motor takes it back up to speed
}

void ScratchPanel::showControlsMenu()
{
    showControllerMenu (ctx, controlsButton, [safe = Component::SafePointer<ScratchPanel> (this)] { if (safe != nullptr) safe->refresh(); });
}

String ScratchPanel::describeSearch (int code)
{
    if (code == 0) return "not set";
    const int type = code >> 16, ch = (code >> 8) & 0xFF, num = code & 0x7F;
    return (type == Scratch::platterCC ? "knob CC " : "endless CC ") + String (num) + (ch > 0 ? ", ch " + String (ch) : String());
}

void ScratchPanel::showControllerMenu (EditorContext& ctx, Component& target, std::function<void()> after)
{
    auto& proc = ctx.getProc();
    PopupMenu m;
    m.addSectionHeader ("Record (scratching)");
    m.addItem (1, "Learn a knob, touch strip or pitch bend...");
    m.addItem (2, "Learn a jog wheel or endless knob...");
    m.addItem (3, "Forget it  (" + describePlatter (proc.scratchPlatterMsg.load()) + ")", proc.scratchPlatterMsg.load() != 0);
    const int ptype = proc.scratchPlatterMsg.load() >> 16;
    const bool jog = proc.scratchPlatterMsg.load() != 0 && (ptype == Scratch::platterRelative || ptype == Scratch::platterRelative64);
    m.addItem (14, "Match one turn of the jog wheel...  (" + String (proc.scratchTicksPerTurn.load()) + " steps a turn)", jog);
    m.addItem (12, "Learn the jog wheel's touch sensor...");
    m.addItem (13, "Forget the touch sensor  (" + describeCut (proc.scratchTouchMsg.load()) + ")", proc.scratchTouchMsg.load() != 0);
    PopupMenu sens;
    const float sNow = proc.scratchSensitivity.load();
    const float choices[] = { 0.5f, 0.75f, 0.9f, 1.0f, 1.1f, 1.25f, 1.5f, 2.0f, 4.0f };
    constexpr int numChoices = (int) (sizeof (choices) / sizeof (choices[0]));
    for (int i = 0; i < numChoices; ++i)
        sens.addItem (20 + i, "x" + String (choices[i], choices[i] == std::floor (choices[i]) ? 0 : 2).trimCharactersAtEnd ("0")
                               + (choices[i] == 1.0f ? "  (a jog: one turn = one turn of the record)" : ""), true, std::abs (sNow - choices[i]) < 0.01f);
    m.addSubMenu ("How far it moves", sens);
    PopupMenu letGo;
    const float lNow = proc.scratchLetGoMs.load();
    const float waits[] = { 60.0f, 100.0f, 150.0f, 250.0f, 400.0f };
    for (int i = 0; i < 5; ++i)
        letGo.addItem (40 + i, String ((int) waits[i]) + " ms" + (waits[i] == 250.0f ? "  (standard)" : ""), true, std::abs (lNow - waits[i]) < 0.5f);
    m.addSubMenu ("Without a touch sensor: let go after it stops for", letGo, proc.scratchTouchMsg.load() == 0);
    m.addSectionHeader ("Cut");
    m.addItem (4, "Learn a fader, or a pad or button to hold...");
    m.addItem (5, "Forget it  (" + describeCut (proc.scratchCutMsg.load()) + ")", proc.scratchCutMsg.load() != 0);
    m.addSectionHeader ("Search (Decks: a bar per click)");
    m.addItem (6, "Learn an endless knob or jog wheel...");
    m.addItem (7, "Learn an ordinary knob...");
    m.addItem (8, "Forget it  (" + describeSearch (proc.searchKnobMsg.load()) + ")", proc.searchKnobMsg.load() != 0);
    m.addSectionHeader ("Sections (Decks: verse, chorus... a section per click)");
    m.addItem (9, "Learn an endless knob or jog wheel...");
    m.addItem (10, "Learn an ordinary knob...");
    m.addItem (11, "Forget it  (" + describeSearch (proc.sectionKnobMsg.load()) + ")", proc.sectionKnobMsg.load() != 0);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (&target),
                     [&ctx, &proc, after, choices, waits] (int r)
    {
        if (r == 0) return;
        if (r == 1) ctx.learnScratchControl (PadRomplerProcessor::learnPlatter);
        else if (r == 2) ctx.learnScratchControl (PadRomplerProcessor::learnPlatterJog);
        else if (r == 4) ctx.learnScratchControl (PadRomplerProcessor::learnCut);
        else if (r == 6) ctx.learnScratchControl (PadRomplerProcessor::learnSearch);
        else if (r == 7) ctx.learnScratchControl (PadRomplerProcessor::learnSearchAbs);
        else if (r == 3) { proc.scratchPlatterMsg = 0; ctx.scratchControlsChanged(); }
        else if (r == 5) { proc.scratchCutMsg = 0; ctx.scratchControlsChanged(); }
        else if (r == 8) { proc.searchKnobMsg = 0; ctx.scratchControlsChanged(); }
        else if (r == 9) ctx.learnScratchControl (PadRomplerProcessor::learnSection);
        else if (r == 10) ctx.learnScratchControl (PadRomplerProcessor::learnSectionAbs);
        else if (r == 11) { proc.sectionKnobMsg = 0; ctx.scratchControlsChanged(); }
        else if (r >= 20 && r < 20 + (int) (sizeof (choices) / sizeof (choices[0]))) { proc.scratchSensitivity = choices[r - 20]; ctx.scratchControlsChanged(); }
        else if (r >= 40 && r < 45) { proc.scratchLetGoMs = waits[r - 40]; ctx.scratchControlsChanged(); }
        else if (r == 12) ctx.learnScratchControl (PadRomplerProcessor::learnTouch);
        else if (r == 13) { proc.scratchTouchMsg = 0; ctx.scratchControlsChanged(); }
        else if (r == 14) ctx.learnScratchControl (PadRomplerProcessor::learnTurn);
        if (after) after();
    });
}
