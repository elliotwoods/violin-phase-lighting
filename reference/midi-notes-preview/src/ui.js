// Overlay UI: binds sliders to the shared params object and wires the MIDI device
// picker. Toggle visibility with the H key. All changes are persisted via saveParams.
import { saveParams } from './params.js';

export function createUI(params, { onSelectInput }) {
  const overlay = document.getElementById('overlay');
  const select = document.getElementById('midi-input');
  const statusEl = document.getElementById('midi-status');

  // Slider key -> formatter for its readout.
  const sliders = {
    attack: (v) => `${v.toFixed(2)}s`,
    decay: (v) => `${v.toFixed(2)}s`,
    sustain: (v) => `${Math.round(v * 100)}%`,
    release: (v) => `${v.toFixed(2)}s`,
    brightMin: (v) => `${Math.round(v * 100)}%`,
    brightMax: (v) => `${Math.round(v * 100)}%`,
    gap: (v) => `${v}px`,
  };

  for (const [key, fmt] of Object.entries(sliders)) {
    const input = document.getElementById(key);
    const valEl = document.getElementById(`${key}-val`);
    const sync = (persist) => {
      const v = parseFloat(input.value);
      params[key] = v;
      valEl.textContent = fmt(v);
      if (persist) saveParams();
    };
    input.value = String(params[key]); // reflect persisted/default value
    input.addEventListener('input', () => sync(true));
    sync(false);
  }

  // Boolean toggles (checkboxes).
  for (const key of ['showNumbers', 'showNoteNames', 'showGrid']) {
    const input = document.getElementById(key);
    input.checked = Boolean(params[key]); // reflect persisted/default value
    input.addEventListener('change', () => {
      params[key] = input.checked;
      saveParams();
    });
  }

  select.addEventListener('change', () => {
    onSelectInput(select.value);
    params.selectedInput = select.value;
    saveParams();
  });

  // H toggles the overlay (ignore while typing in a field, though we have none).
  window.addEventListener('keydown', (e) => {
    if (e.key === 'h' || e.key === 'H') overlay.classList.toggle('hidden');
  });

  // Called by main whenever MIDI state changes.
  function updateMidiState(state) {
    if (!state.supported) {
      statusEl.textContent = state.message || 'Web MIDI unavailable.';
      select.innerHTML = '<option>— none —</option>';
      select.disabled = true;
      return;
    }
    select.disabled = false;
    const options = ['<option value="all">All inputs</option>'];
    for (const inp of state.inputs) {
      options.push(`<option value="${inp.id}">${inp.name}</option>`);
    }
    select.innerHTML = options.join('');

    // Restore the persisted selection if that input is present; else fall back.
    const wanted = params.selectedInput || 'all';
    const available = wanted === 'all' || state.inputs.some((i) => i.id === wanted);
    const desired = available ? wanted : 'all';
    select.value = desired;
    if (desired !== state.selectedId) onSelectInput(desired);

    const count = state.inputs.length;
    statusEl.textContent = count
      ? `${count} MIDI input${count > 1 ? 's' : ''} available.`
      : 'No MIDI inputs detected. Connect a device or virtual port.';
  }

  return { updateMidiState };
}
