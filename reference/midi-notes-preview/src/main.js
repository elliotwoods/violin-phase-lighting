import { params } from './params.js';
import { Envelope } from './envelope.js';
import { createRenderer } from './renderer.js';
import { createMidi } from './midi.js';
import { createUI } from './ui.js';

// One envelope per lane.
const envelopes = Array.from({ length: params.numLanes }, () => new Envelope());

function laneForNote(note) {
  const lane = note - params.baseNote;
  return lane >= 0 && lane < params.numLanes ? lane : -1;
}

function noteOn(note, velocity) {
  const lane = laneForNote(note);
  if (lane >= 0) envelopes[lane].noteOn(velocity, performance.now(), params);
}

function noteOff(note) {
  const lane = laneForNote(note);
  if (lane >= 0) envelopes[lane].noteOff(performance.now());
}

// --- UI + MIDI wiring ---
const midi = createMidi({
  onNoteOn: noteOn,
  onNoteOff: noteOff,
  onState: (state) => ui.updateMidiState(state),
});

const ui = createUI(params, {
  onSelectInput: (id) => midi.selectInput(id),
});

// --- Renderer ---
const canvas = document.getElementById('strip');
createRenderer(canvas, envelopes, params);

// --- Dev test keyboard: Q..] play lanes 0–11 (lower octave) ---
const TEST_KEYS = ['q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']'];
const heldKeys = new Set();
window.addEventListener('keydown', (e) => {
  const idx = TEST_KEYS.indexOf(e.key.toLowerCase());
  if (idx === -1 || heldKeys.has(e.key)) return;
  heldKeys.add(e.key);
  noteOn(params.baseNote + idx, 100);
});
window.addEventListener('keyup', (e) => {
  const idx = TEST_KEYS.indexOf(e.key.toLowerCase());
  if (idx === -1) return;
  heldKeys.delete(e.key);
  noteOff(params.baseNote + idx);
});
