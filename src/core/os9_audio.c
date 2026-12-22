/* os9_audio.c — Portable OS-9 tone & bell PCM synthesizer (design.md §6.3, §7 M7).
 *
 * Pure C11, zero Pico SDK headers, zero malloc/free (AGENTS.md).
 * Render functions are placed in SRAM (.time_critical.*) via OS9_HOT1 so the
 * RP2350B PWM5 DMA ISR never stalls on XIP flash misses (HW §5.4, §10).
 */
#include "os9_audio.h"

#include <string.h>

#include "hot.h"

_Static_assert((OS9_SPEECH_RING & (OS9_SPEECH_RING - 1u)) == 0,
               "OS9_SPEECH_RING must be a power of two");
_Static_assert((OS9_TONE_QUEUE_LEN & (OS9_TONE_QUEUE_LEN - 1u)) == 0,
               "OS9_TONE_QUEUE_LEN must be a power of two");

/* CoCo 3 CPU E-clock in Hz (1.7897725 MHz) used by snddrv_cc3.asm SendDely. */
#define OS9_COCO3_ECLK_HZ 1789773u

/* Soft 6-bit volume curve (0..63 -> 0..22000 signed 16-bit peak amplitude).
 * Quadratic-ish perceptual taper so low volumes are audible and vol=63 is loud
 * without saturating the PicoCalc speaker amplifier. */
static inline int32_t vol_to_amp(uint8_t vol) {
    uint32_t v = vol & 0x3Fu;
    if (v == 0u) return 0;
    /* Mix linear + quadratic for pleasant perceptual ladder:
     * v=1 -> ~360, v=32 -> ~8500, v=63 -> ~22000. */
    uint32_t lin  = v * 170u;
    uint32_t quad = (v * v * 11300u) / (63u * 63u);
    return (int32_t)(lin + quad);
}

void os9_audio_init(os9_audio_synth_t *s, uint32_t sample_rate) {
    memset(s, 0, sizeof(*s));
    s->sample_rate = (sample_rate > 0u) ? sample_rate : 36621u;
    s->tail_len    = s->sample_rate / 300u;
}

uint16_t os9_audio_tone_freq_hz(uint16_t pitch) {
    /* snddrv_cc3.asm lines 69-74, 165-169:
     *   delay = 4096 - pitch  (valid pitch: 1..4095)
     *   half-period = 8 * delay + 25 cycles  ->  full period = 16 * delay + 50 */
    if (pitch == 0u || pitch >= 0x1000u) {
        return 0u;
    }
    uint32_t delay  = 4096u - (uint32_t)pitch;
    uint32_t period = delay * 16u + 50u;
    uint32_t hz     = OS9_COCO3_ECLK_HZ / period;
    if (hz < 20u)    hz = 20u;
    if (hz > 16000u) hz = 16000u;
    return (uint16_t)hz;
}

static bool push_cmd(os9_audio_synth_t *s, const os9_audio_cmd_t *cmd) {
    uint32_t head = s->q_head;
    uint32_t tail = s->q_tail;
    if ((uint32_t)(head - tail) >= OS9_TONE_QUEUE_LEN) {
        s->queue_drops++;
        return false;
    }
    s->queue[head & (OS9_TONE_QUEUE_LEN - 1u)] = *cmd;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    s->q_head = head + 1u;
    return true;
}

bool os9_audio_push_tone(os9_audio_synth_t *s, uint8_t vol, uint8_t dur_ticks,
                         uint16_t pitch) {
    if (s == NULL) return false;
    uint16_t hz = os9_audio_tone_freq_hz(pitch);
    vol &= 0x3Fu;
    if (hz == 0u || vol == 0u || dur_ticks == 0u) {
        return false;
    }
    uint32_t samples = (uint32_t)(((uint64_t)dur_ticks * (uint64_t)s->sample_rate) / OS9_TPS);
    if (samples == 0u) samples = 1u;

    os9_audio_cmd_t cmd = {
        .phase_inc = (uint32_t)(((uint64_t)hz << 32) / s->sample_rate),
        .vol       = vol,
        .decay     = 0u,
        .samples   = samples,
    };
    if (push_cmd(s, &cmd)) {
        s->tones_queued++;
        return true;
    }
    return false;
}

bool os9_audio_push_bell(os9_audio_synth_t *s) {
    if (s == NULL) return false;
    /* NormBell in snddrv_cc3.asm: pitch=4000 (~1,128 Hz), soft vol=52, ~110 ms decay. */
    uint32_t samples = (s->sample_rate * 110u) / 1000u;
    if (samples == 0u) samples = 1u;
    uint16_t hz = os9_audio_tone_freq_hz(4000u);

    os9_audio_cmd_t cmd = {
        .phase_inc = (uint32_t)(((uint64_t)hz << 32) / s->sample_rate),
        .vol       = 52u,
        .decay     = 1u,
        .samples   = samples,
    };
    if (push_cmd(s, &cmd)) {
        s->bells_queued++;
        return true;
    }
    return false;
}

/* ---- speech ------------------------------------------------------------- */

void os9_audio_speech_rate(os9_audio_synth_t *s, uint32_t hz) {
    s->sp_step = (uint32_t)(((uint64_t)hz << 16) / s->sample_rate);
}

uint32_t os9_audio_speech_room(const os9_audio_synth_t *s) {
    return OS9_SPEECH_RING - (uint32_t)(s->sp_head - s->sp_tail);
}

void os9_audio_speech_push(os9_audio_synth_t *s, const int16_t *pcm, uint32_t n) {
    uint32_t head = s->sp_head;
    for (uint32_t i = 0; i < n; i++) {
        s->sp_ring[(head + i) & (OS9_SPEECH_RING - 1u)] = pcm[i];
    }
    s->sp_ended = false;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    s->sp_head = head + n;
}

void os9_audio_speech_end(os9_audio_synth_t *s) {
    s->sp_ended = true;
}

bool os9_audio_speech_pending(const os9_audio_synth_t *s) {
    return s->sp_head != s->sp_tail;
}

/* The speech for one frame, between two of its samples. */
static inline int32_t OS9_HOT1(speech_next)(os9_audio_synth_t *s) {
    if (!s->sp_playing) {
        uint32_t n = s->sp_head - s->sp_tail;
        if (n < OS9_SPEECH_START && !(s->sp_ended && n > 0u)) {
            /* Nothing to say: what is left of the last sample dies away. */
            if (s->sp_a != 0) s->sp_a -= s->sp_a / 32 + (s->sp_a > 0 ? 1 : -1);
            return s->sp_a;
        }
        s->sp_playing = true;
        s->sp_b       = s->sp_a;
        s->sp_pos     = 0x10000u;
    } else {
        s->sp_pos += s->sp_step;
    }
    while (s->sp_pos >= 0x10000u) {
        uint32_t tail = s->sp_tail;
        s->sp_a = s->sp_b;
        s->sp_pos -= 0x10000u;
        if (tail == s->sp_head) {
            if (!s->sp_ended) s->sp_underruns++;
            s->sp_playing = false;
            return s->sp_a;
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        s->sp_b    = s->sp_ring[tail & (OS9_SPEECH_RING - 1u)];
        s->sp_tail = tail + 1u;
    }
    return s->sp_a + (int32_t)(((s->sp_b - s->sp_a) * (int32_t)(s->sp_pos >> 2)) >> 14);
}

static inline void OS9_HOT1(synth_pop_next)(os9_audio_synth_t *s) {
    uint32_t tail = s->q_tail;
    uint32_t head = s->q_head;
    if (tail == head) {
        s->active = false;
        return;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    os9_audio_cmd_t cmd = s->queue[tail & (OS9_TONE_QUEUE_LEN - 1u)];
    s->q_tail = tail + 1u;

    s->active        = true;
    s->phase         = 0u;
    s->phase_inc     = cmd.phase_inc;
    s->samples_rem   = cmd.samples;
    s->samples_total = (cmd.samples > 0u) ? cmd.samples : 1u;
    s->peak_amp      = vol_to_amp(cmd.vol);
    s->decay         = cmd.decay;
}

static inline int16_t OS9_HOT1(synth_next_sample)(os9_audio_synth_t *s) {
    if (!s->active) {
        synth_pop_next(s);
    }

    int32_t target_amp = 0;
    int32_t sample     = 0;

    if (s->active) {
        if (s->decay) {
            /* Smooth quadratic decay for bell chime: (rem / total)^2 * peak. */
            uint32_t frac = (s->samples_rem * 256u) / s->samples_total;
            target_amp = (int32_t)(((uint32_t)s->peak_amp * ((frac * frac) >> 8)) >> 8);
        } else {
            /* Short 3 ms fade-out tail on sustained tones to eliminate click. */
            uint32_t tail_len = s->tail_len;
            if (tail_len > 0u && s->samples_rem < tail_len) {
                target_amp = (int32_t)(((uint32_t)s->peak_amp * s->samples_rem) / tail_len);
            } else {
                target_amp = s->peak_amp;
            }
        }

        /* Smooth attack/slew (~1.5 ms) so transitions never pop. */
        int32_t diff = target_amp - s->env_amp;
        s->env_amp += (diff >> 5);
        if (diff > 0 && (diff >> 5) == 0) s->env_amp++;
        if (diff < 0 && (diff >> 5) == 0) s->env_amp--;

        /* Soft-edged waveform: 75% square + 25% triangle gives classic CoCo
         * square-wave character without harsh aliasing buzz on the small speaker. */
        uint32_t p = s->phase;
        int32_t sq  = (p & 0x80000000u) ? s->env_amp : -s->env_amp;
        /* Triangle in [-1, +1] scaled by env_amp: */
        uint32_t tri_u = (p & 0x80000000u) ? (~p >> 16) : (p >> 16); /* 0..32767 */
        int32_t  tri   = (int32_t)((((int32_t)tri_u - 16384) * s->env_amp) >> 14);
        sample = ((sq * 3) + tri) >> 2;

        s->phase += s->phase_inc;
        if (s->samples_rem > 0u) {
            s->samples_rem--;
        }
        if (s->samples_rem == 0u) {
            s->active = false;
        }
    } else if (s->env_amp != 0) {
        /* Decay residual amplitude to zero cleanly. */
        s->env_amp -= (s->env_amp >> 4) + 1;
        if (s->env_amp < 0) s->env_amp = 0;
        sample = 0;
    }

    sample += speech_next(s);

    if (sample > 32767)  sample = 32767;
    if (sample < -32768) sample = -32768;
    return (int16_t)sample;
}

void OS9_HOT1(os9_audio_render_i16)(os9_audio_synth_t *s, int16_t *out, size_t frames) {
    for (size_t i = 0; i < frames; i++) {
        out[i] = synth_next_sample(s);
    }
}

void OS9_HOT1(os9_audio_render_pwm_2x)(os9_audio_synth_t *s, uint32_t *out_pwm,
                                       size_t frames, uint32_t top) {
    const int32_t mid = (int32_t)((top + 1u) >> 1);
    /* Shift signed 16-bit (-32768..32767) into [-mid, +mid-1].
     * For top=2047 (mid=1024), shift = 5; for top=4095 (mid=2048), shift = 4. */
    const unsigned shift = (top >= 4095u) ? 4u : 5u;

    for (size_t i = 0; i < frames; i++) {
        int32_t samp = (int32_t)synth_next_sample(s);
        int32_t lvl  = mid + (samp >> shift);
        if (lvl < 0)             lvl = 0;
        if (lvl > (int32_t)top)  lvl = (int32_t)top;
        uint32_t w = (uint32_t)lvl | ((uint32_t)lvl << 16);
        /* 2x oversample: write each stereo compare word twice (HW §5.2). */
        out_pwm[i * 2u]      = w;
        out_pwm[i * 2u + 1u] = w;
    }
}
