// Per-lane ADSR envelope. Time-based (uses performance.now() in ms), so fades are
// independent of frame rate. Each ramp starts from the current value, which makes
// retriggers and note-offs mid-fade smooth (no clicks/jumps).

const STAGE = {
  IDLE: 'idle',
  ATTACK: 'attack',
  DECAY: 'decay',
  SUSTAIN: 'sustain',
  RELEASE: 'release',
};

export class Envelope {
  constructor() {
    this.stage = STAGE.IDLE;
    this.value = 0; // current output level 0..1
    this.peak = 1; // velocity-scaled attack target
    this.stageStart = 0; // ms timestamp the current stage began
    this.stageStartValue = 0; // value at the start of the current stage
  }

  _enter(stage, now) {
    this.stage = stage;
    this.stageStart = now;
    this.stageStartValue = this.value;
  }

  // velocity: 0..127. params provides brightMin/brightMax.
  noteOn(velocity, now, params) {
    const v = Math.max(0, Math.min(127, velocity)) / 127;
    this.peak = params.brightMin + (params.brightMax - params.brightMin) * v;
    this._enter(STAGE.ATTACK, now);
  }

  noteOff(now) {
    if (this.stage === STAGE.IDLE) return;
    this._enter(STAGE.RELEASE, now);
  }

  // Advance the envelope to `now` (ms) and return the current level 0..1.
  sample(now, params) {
    const elapsed = (now - this.stageStart) / 1000; // seconds

    switch (this.stage) {
      case STAGE.IDLE:
        this.value = 0;
        break;

      case STAGE.ATTACK: {
        const dur = params.attack;
        if (dur <= 0 || elapsed >= dur) {
          this.value = this.peak;
          this._enter(STAGE.DECAY, now);
        } else {
          const t = elapsed / dur;
          this.value = this.stageStartValue + (this.peak - this.stageStartValue) * t;
        }
        break;
      }

      case STAGE.DECAY: {
        const target = this.peak * params.sustain;
        const dur = params.decay;
        if (dur <= 0 || elapsed >= dur) {
          this.value = target;
          this._enter(STAGE.SUSTAIN, now);
        } else {
          const t = elapsed / dur;
          this.value = this.stageStartValue + (target - this.stageStartValue) * t;
        }
        break;
      }

      case STAGE.SUSTAIN:
        // Hold at the (live) sustain level until note-off.
        this.value = this.peak * params.sustain;
        break;

      case STAGE.RELEASE: {
        const dur = params.release;
        if (dur <= 0 || elapsed >= dur) {
          this.value = 0;
          this._enter(STAGE.IDLE, now);
        } else {
          const t = elapsed / dur;
          this.value = this.stageStartValue * (1 - t);
        }
        break;
      }
    }

    return this.value;
  }
}
