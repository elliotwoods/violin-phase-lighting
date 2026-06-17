// Web MIDI access. Enumerates inputs, lets the UI pick one (or "all"), and parses
// note-on/note-off messages on any channel. Web MIDI is supported in Chrome/Edge.

export function createMidi({ onNoteOn, onNoteOff, onState }) {
  let access = null;
  let selectedId = 'all'; // 'all' | input.id

  function handleMessage(e) {
    const [status, data1, data2] = e.data;
    const type = status & 0xf0;
    if (type === 0x90 && data2 > 0) {
      onNoteOn(data1, data2);
    } else if (type === 0x80 || (type === 0x90 && data2 === 0)) {
      onNoteOff(data1);
    }
  }

  function attach() {
    if (!access) return;
    for (const input of access.inputs.values()) {
      const wanted = selectedId === 'all' || input.id === selectedId;
      input.onmidimessage = wanted ? handleMessage : null;
    }
  }

  function listInputs() {
    if (!access) return [];
    return [...access.inputs.values()].map((i) => ({ id: i.id, name: i.name }));
  }

  function selectInput(id) {
    selectedId = id;
    attach();
  }

  function report(extra = {}) {
    onState({
      supported: true,
      inputs: listInputs(),
      selectedId,
      ...extra,
    });
  }

  if (!navigator.requestMIDIAccess) {
    onState({
      supported: false,
      inputs: [],
      message: 'Web MIDI not supported in this browser. Use Chrome or Edge.',
    });
    return { selectInput };
  }

  navigator
    .requestMIDIAccess({ sysex: false })
    .then((a) => {
      access = a;
      attach();
      report();
      access.onstatechange = () => {
        attach();
        report();
      };
    })
    .catch((err) => {
      onState({
        supported: false,
        inputs: [],
        message: 'MIDI access denied: ' + err.message,
      });
    });

  return { selectInput };
}
