# Run the tests on Xvfb with pop-out windows: xvfb-run -a -s "-noreset" sh -c "python3 tools/x11_atoms.py tools/x11_atoms.txt && ./rompler_test test.kit"
# Test helper: create the window-manager atoms JUCE looks up (only-if-exists) on a bare Xvfb display.
import sys
from Xlib import display
d = display.Display()
for name in open(sys.argv[1]).read().split():
    d.intern_atom(name, only_if_exists=False)
d.sync()
