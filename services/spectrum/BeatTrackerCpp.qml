import QtQuick
import Afloat.Beat

// In-process beat tracker: aubio over PipeWire's default sink monitor, running
// on the Afloat.Beat plugin's own thread instead of in a python subprocess.
//
// This exists as its own file only so that `import Afloat.Beat` is evaluated
// inside a component: SpectrumService loads it through a Loader, so a plugin
// that has not been built fails this file alone. Importing the module from
// SpectrumService directly would instead fail the whole Services module — and
// the top bar imports that — leaving the shell with no services at all.
BeatTracker {}
