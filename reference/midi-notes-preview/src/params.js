// Shared, live-mutable parameters. The UI writes here; the envelope and renderer
// read from here every frame so changes take effect immediately.
const DEFAULTS = {
  // ADSR envelope (seconds, except sustain which is a 0..1 level)
  attack: 0.05,
  decay: 0.5,
  sustain: 0.5,
  release: 0.2,

  // Velocity -> brightness mapping. Velocity 1 maps to brightMin, 127 to brightMax.
  // Defaults compress dynamics into a bright 80%..100% band.
  brightMin: 0.8,
  brightMax: 1.0,

  // Visual
  gap: 0, // black gap between bars, in CSS pixels
  showNumbers: false, // show the lane number at the bottom of each bar
  showNoteNames: false, // show the MIDI note name at the bottom of each bar
  showGrid: false, // light grey hairlines between lanes

  // MIDI input selection: 'all' or a specific input id.
  selectedInput: 'all',

  // Note layout: 24 contiguous lanes starting at C3 (MIDI 48) -> B4 (MIDI 71).
  baseNote: 48,
  numLanes: 24,
};

const STORAGE_KEY = 'midi-notes-preview:params';

function load() {
  const p = { ...DEFAULTS };
  try {
    const saved = JSON.parse(localStorage.getItem(STORAGE_KEY) || '{}');
    // Only adopt keys we know about, keeping types from defaults.
    for (const key of Object.keys(DEFAULTS)) {
      if (key in saved) p[key] = saved[key];
    }
  } catch {
    /* ignore corrupt storage */
  }
  return p;
}

export const params = load();

// Persist the current params. Called by the UI after any change.
export function saveParams() {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(params));
  } catch {
    /* storage may be unavailable (private mode) — ignore */
  }
}
