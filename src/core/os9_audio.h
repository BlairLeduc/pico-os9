/* os9_audio.h — Portable OS-9 tone & console bell synthesizer (design.md §6.3, §7 M7).
 *
 * Pure C11, integer arithmetic only, zero Pico SDK headers, zero malloc/free.
 * Implements exact CoCo 3 SS.Tone ($98) pitch/volume/duration conversion from
 * upstream nitros9 level2/coco3/modules/snddrv_cc3.asm, plus a clean decaying
 * console bell ($07 BEL).
 *
 * Designed for lock-free SPSC operation: OS-9 syscalls push commands on Core 0
 * while the PWM5 DMA IRQ (or host unit test) drains and synthesizes PCM frames.
 */
#ifndef PICO_OS9_AUDIO_H
#define PICO_OS9_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"

typedef struct {
    uint32_t phase_inc;     /* precomputed (freq_hz << 32) / sample_rate  */
    uint8_t  vol;           /* 0..63 (CoCo 3 6-bit volume)                */
    uint8_t  decay;         /* 0 = sustained (SS.Tone), 1 = bell chime    */
    uint32_t samples;       /* total output frames at synth sample_rate   */
} os9_audio_cmd_t;

typedef struct {
    uint32_t sample_rate;
    uint32_t tail_len;      /* precomputed sample_rate / 300 (3 ms fade)  */

    /* Lock-free SPSC command ring (Core 0 producer -> DMA IRQ consumer). */
    os9_audio_cmd_t   queue[OS9_TONE_QUEUE_LEN];
    volatile uint32_t q_head;
    volatile uint32_t q_tail;

    /* Active voice state (owned exclusively by consumer / DMA IRQ). */
    bool     active;
    uint32_t phase;         /* 32-bit fixed-point phase accumulator       */
    uint32_t phase_inc;
    uint32_t samples_rem;
    uint32_t samples_total;
    int32_t  peak_amp;      /* signed 16-bit target amplitude (0..24576)  */
    uint8_t  decay;         /* 1 = linear/exponential bell decay          */
    int32_t  env_amp;       /* smoothed current amplitude (anti-click)    */

    /* Speech (/ssp, os9_ssp.h), added to the voice above: a ring of samples at
     * a rate of its own (Core 0 producer -> DMA IRQ consumer). It starts once
     * OS9_SPEECH_START samples wait, or the producer has no more to come. */
    int16_t           sp_ring[OS9_SPEECH_RING];
    volatile uint32_t sp_head;
    volatile uint32_t sp_tail;
    volatile bool     sp_ended;     /* the producer's: no more to come        */
    volatile bool     sp_playing;   /* the consumer's                         */
    uint32_t          sp_step;      /* ring samples a frame, 16.16            */
    uint32_t          sp_pos;       /* between sp_a and sp_b, 0.16            */
    int32_t           sp_a, sp_b;

    /* Telemetry. */
    volatile uint32_t sp_underruns;
    volatile uint32_t tones_queued;
    volatile uint32_t bells_queued;
    volatile uint32_t queue_drops;
} os9_audio_synth_t;

/* Initialize synthesizer for `sample_rate` Hz (e.g. 36621 Hz on PicoCalc). */
void os9_audio_init(os9_audio_synth_t *s, uint32_t sample_rate);

/* Convert a CoCo 3 SS.Tone pitch (1..4095) into Hz (snddrv_cc3.asm formula).
 * Returns 0 if pitch is out of valid 1..4095 range. */
uint16_t os9_audio_tone_freq_hz(uint16_t pitch);

/* Queue a CoCo 3 SS.Tone ($98) note (vol 0..63, dur_ticks 1/60 s, pitch 1..4095).
 * Returns false if arguments are silent/invalid or queue is full. */
bool os9_audio_push_tone(os9_audio_synth_t *s, uint8_t vol, uint8_t dur_ticks,
                         uint16_t pitch);

/* Queue a short decaying console bell chime (~1,128 Hz, ~110 ms). */
bool os9_audio_push_bell(os9_audio_synth_t *s);

/* Speech: its rate; room for samples; samples, which must fit; no more to come
 * for now; and whether any is still to be heard. */
void     os9_audio_speech_rate(os9_audio_synth_t *s, uint32_t hz);
uint32_t os9_audio_speech_room(const os9_audio_synth_t *s);
void     os9_audio_speech_push(os9_audio_synth_t *s, const int16_t *pcm, uint32_t n);
void     os9_audio_speech_end(os9_audio_synth_t *s);
bool     os9_audio_speech_pending(const os9_audio_synth_t *s);

/* Render `frames` mono signed-16-bit PCM samples into `out` (in SRAM on Pico). */
void os9_audio_render_i16(os9_audio_synth_t *s, int16_t *out, size_t frames);

/* Render `frames` stereo 2x-oversampled PWM compare words (`left | right<<16`)
 * into `out_pwm[frames * 2]` centered around `mid = (top + 1) / 2` (in SRAM). */
void os9_audio_render_pwm_2x(os9_audio_synth_t *s, uint32_t *out_pwm,
                             size_t frames, uint32_t top);

#endif /* PICO_OS9_AUDIO_H */
