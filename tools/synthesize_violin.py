#!/usr/bin/env python
"""Render each violin's note-MIDI to a violin WAV with FluidSynth + a SoundFont.

OFFLINE, optional. The app never imports this — it just loads the WAVs it writes
(data/synth/violinN.wav) when you pick "Audio: SoundFont synth" in the Simulate
panel. If a WAV is absent the app falls back to the real recording, then to
synthetic tones.

FluidSynth is a lightweight local softsynth (no ML, no TensorFlow). We force the
violin patch (General MIDI program 40) onto every channel so the timbre is a violin
regardless of the source MIDI's program, then FluidSynth renders MIDI -> 48 kHz WAV.

Setup (one small conda env):
    conda create -n vpsynth -c conda-forge --override-channels python=3.11 fluidsynth -y
    conda run -n vpsynth pip install mido
    # provide any GM SoundFont (.sf2) with a violin patch, e.g. in data/soundfonts/
    conda run -n vpsynth python tools/synthesize_violin.py --soundfont data/soundfonts/GeneralUser.sf2
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MANIFEST = os.path.join(ROOT, "data", "manifest.json")
OUT_DIR = os.path.join(ROOT, "data", "synth")
GM_VIOLIN = 40  # General MIDI program (0-based) for "Violin"
TARGET_SR = 48000


def find_soundfont(arg):
    if arg:
        return arg if os.path.isfile(arg) else None
    for d in (os.path.join(ROOT, "data", "soundfonts"), os.path.join(ROOT, "tools")):
        hits = sorted(glob.glob(os.path.join(d, "*.sf2")) + glob.glob(os.path.join(d, "*.sf3")))
        if hits:
            return hits[0]
    return None


def find_fluidsynth(arg):
    """Locate fluidsynth.exe: explicit arg, PATH, or the vendored Windows binary."""
    if arg and os.path.isfile(arg):
        return arg
    on_path = shutil.which("fluidsynth")
    if on_path:
        return on_path
    for pat in (os.path.join(ROOT, "tools", "fluidsynth", "**", "fluidsynth.exe"),
                os.path.join(ROOT, "tools", "fluidsynth", "**", "fluidsynth")):
        hits = glob.glob(pat, recursive=True)
        if hits:
            return hits[0]
    return None


def force_violin(in_path, out_path):
    """Copy the MIDI with a program-change to Violin prepended on every used channel."""
    import mido

    mid = mido.MidiFile(in_path)
    channels = set()
    for tr in mid.tracks:
        for msg in tr:
            if msg.type == "note_on" and msg.velocity > 0:
                channels.add(getattr(msg, "channel", 0))
    if not channels:
        channels = {0}
    # Prepend program-change(s) at tick 0 of the first track.
    pc = [mido.Message("program_change", channel=ch, program=GM_VIOLIN, time=0)
          for ch in sorted(channels)]
    mid.tracks[0][0:0] = pc
    mid.save(out_path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--soundfont", help="path to a GM .sf2/.sf3 with a violin patch")
    ap.add_argument("--fluidsynth", help="path to fluidsynth executable")
    ap.add_argument("--gain", type=float, default=0.8)
    args = ap.parse_args()

    fs = find_fluidsynth(args.fluidsynth)
    if fs is None:
        print("fluidsynth not found. Pass --fluidsynth PATH, put it on PATH, or extract the")
        print("Windows release under tools/fluidsynth/ (see README).")
        return 1
    try:
        import mido  # noqa: F401
    except Exception:
        print("Missing 'mido'. Install with: conda run -n vpsynth pip install mido")
        return 1

    sf = find_soundfont(args.soundfont)
    if not sf:
        print("No SoundFont found. Pass --soundfont PATH or drop a .sf2 in data/soundfonts/.")
        print("Free options: GeneralUser GS, FluidR3_GM, MuseScore_General.")
        return 1
    print("SoundFont:", sf)

    if not os.path.isfile(MANIFEST):
        print("manifest not found:", MANIFEST)
        return 1
    with open(MANIFEST) as f:
        manifest = json.load(f)
    corpus_root = os.path.normpath(os.path.join(os.path.dirname(MANIFEST),
                                                manifest.get("corpusRoot", ".")))
    os.makedirs(OUT_DIR, exist_ok=True)

    rc = 0
    with tempfile.TemporaryDirectory() as tmp:
        for v in manifest["violins"]:
            vid = v["violinId"]
            midi_path = os.path.normpath(os.path.join(corpus_root, v["noteMidiFile"]))
            if not os.path.isfile(midi_path):
                print("  skip (no MIDI):", midi_path)
                continue
            tmp_mid = os.path.join(tmp, f"violin{vid}.mid")
            out_wav = os.path.join(OUT_DIR, f"violin{vid}.wav")
            force_violin(midi_path, tmp_mid)
            print(f"Rendering violin {vid} -> {os.path.relpath(out_wav, ROOT)} ...")
            cmd = [fs, "-ni", "-g", str(args.gain), "-r", str(TARGET_SR),
                   "-F", out_wav, sf, tmp_mid]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0 or not os.path.isfile(out_wav):
                print("  FAILED:", res.stderr.strip()[:400])
                rc = 1
            else:
                print("  ok", f"({os.path.getsize(out_wav) // 1024} KB)")

    if rc == 0:
        print("Done. Pick 'Audio: SoundFont synth' in the app's Simulate panel.")
    return rc


if __name__ == "__main__":
    sys.exit(main())
