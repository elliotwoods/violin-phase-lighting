// Full-window canvas renderer. Draws `numLanes` vertical bars left-to-right, each
// the full height of the window, brightness driven by its envelope's current level.
// Optional labels (lane number and/or MIDI note name) are drawn at the bottom.

const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

function noteName(midi) {
  return NOTE_NAMES[midi % 12] + (Math.floor(midi / 12) - 1);
}

export function createRenderer(canvas, envelopes, params) {
  const ctx = canvas.getContext('2d');
  let cssW = 0;
  let cssH = 0;

  function resize() {
    const dpr = window.devicePixelRatio || 1;
    cssW = window.innerWidth;
    cssH = window.innerHeight;
    canvas.width = Math.round(cssW * dpr);
    canvas.height = Math.round(cssH * dpr);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0); // draw in CSS pixels
  }

  function frame() {
    const now = performance.now();

    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, cssW, cssH);

    const n = params.numLanes;
    const gap = params.gap;
    const laneW = cssW / n;

    // Draw bars first so labels sit on top.
    const levels = new Array(n);
    for (let i = 0; i < n; i++) {
      const level = envelopes[i].sample(now, params);
      levels[i] = level;
      if (level <= 0) continue;
      const v = Math.round(Math.max(0, Math.min(1, level)) * 255);
      ctx.fillStyle = `rgb(${v},${v},${v})`;
      const x = i * laneW;
      // Inset by half the gap on each side so gaps sit between bars.
      ctx.fillRect(x + gap / 2, 0, Math.max(0, laneW - gap), cssH);
    }

    // Light grey hairlines on each lane boundary (and the edges).
    if (params.showGrid) {
      ctx.strokeStyle = 'rgba(255,255,255,0.18)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      for (let i = 0; i <= n; i++) {
        // +0.5 keeps a 1px line crisp on the pixel grid.
        const x = Math.round(i * laneW) + 0.5;
        ctx.moveTo(x, 0);
        ctx.lineTo(x, cssH);
      }
      ctx.stroke();
    }

    // Labels at the bottom of each lane.
    if (params.showNumbers || params.showNoteNames) {
      const fontPx = Math.max(8, Math.min(16, Math.floor(laneW * 0.4)));
      ctx.font = `${fontPx}px system-ui, sans-serif`;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'bottom';
      const lineH = fontPx + 3;
      const pad = 8;

      for (let i = 0; i < n; i++) {
        const cx = i * laneW + laneW / 2;
        // Contrast against the bar underneath: dark text on a bright bar, else light.
        ctx.fillStyle = levels[i] > 0.5 ? 'rgba(0,0,0,0.8)' : 'rgba(255,255,255,0.55)';

        let y = cssH - pad;
        if (params.showNoteNames) {
          ctx.fillText(noteName(params.baseNote + i), cx, y);
          y -= lineH;
        }
        if (params.showNumbers) {
          ctx.fillText(String(i + 1), cx, y); // 1-based lane numbers
        }
      }
    }

    requestAnimationFrame(frame);
  }

  window.addEventListener('resize', resize);
  resize();
  requestAnimationFrame(frame);
}
