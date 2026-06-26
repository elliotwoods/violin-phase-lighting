#!/usr/bin/env python
"""Remove the long held "count-in" note at the very start of a note-MIDI file.

Some source note tracks open with a single sustained note (pitch 61, multiple
seconds) before the real pattern enters; it is an artefact and is removed here.
All other events and their absolute timing are preserved (we do NOT shift the rest
of the piece, so note/lighting/audio stay aligned). Only the first note whose
duration exceeds --threshold seconds is removed; files without such a note (e.g.
Violin 1) are left unchanged. Backups live in data/midi_backup/.

    conda run -n vpsynth python tools/strip_lead_note.py <file.mid> [<file.mid> ...]
"""
import sys
import mido


def first_tempo(track):
    for msg in track:
        if msg.type == "set_tempo":
            return msg.tempo
    return 500000


def strip_file(path, threshold_sec):
    mid = mido.MidiFile(path)
    tpb = mid.ticks_per_beat
    for ti, track in enumerate(mid.tracks):
        tempo = first_tempo(track)
        sec_per_tick = (tempo / 1_000_000.0) / tpb
        abs_t = 0
        evs = []
        for msg in track:
            abs_t += msg.time
            evs.append([abs_t, msg])
        # first note-on with velocity > 0
        on_idx = next((i for i, (a, m) in enumerate(evs)
                       if m.type == "note_on" and m.velocity > 0), None)
        if on_idx is None:
            continue
        on_a, on_m = evs[on_idx]
        off_idx = next((j for j in range(on_idx + 1, len(evs))
                        if (evs[j][1].type == "note_off"
                            or (evs[j][1].type == "note_on" and evs[j][1].velocity == 0))
                        and evs[j][1].note == on_m.note
                        and evs[j][1].channel == on_m.channel), None)
        if off_idx is None:
            continue
        dur_sec = (evs[off_idx][0] - on_a) * sec_per_tick
        if dur_sec <= threshold_sec:
            print(f"  {path}: first note dur {dur_sec:.2f}s <= {threshold_sec}s — unchanged")
            return False
        # Rebuild the track without the held note, preserving absolute times.
        keep = [e for k, e in enumerate(evs) if k not in (on_idx, off_idx)]
        new_track = mido.MidiTrack()
        prev = 0
        for a, m in keep:
            m.time = a - prev
            prev = a
            new_track.append(m)
        mid.tracks[ti] = new_track
        mid.save(path)
        print(f"  {path}: removed held note pitch {on_m.note} dur {dur_sec:.2f}s")
        return True
    return False


def main():
    threshold = 1.0
    files = sys.argv[1:]
    if not files:
        print("usage: strip_lead_note.py <file.mid> ...")
        return 1
    for f in files:
        strip_file(f, threshold)
    return 0


if __name__ == "__main__":
    sys.exit(main())
