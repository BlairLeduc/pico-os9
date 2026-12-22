/* audio.h — PicoCalc chained PWM5 DMA stereo audio driver (HW §5, §10).
 *
 * Drives GP26 (PWM5_A, Left) and GP27 (PWM5_B, Right) via chained DMA
 * channels 1 and 2 at IRQ priority 0x40, feeding 2x-oversampled ~36.6 kHz
 * audio from the portable os9_audio_synth_t in SRAM.
 */
#ifndef PICO_OS9_PORT_AUDIO_H
#define PICO_OS9_PORT_AUDIO_H

#include <stdint.h>

#include "os9_ssp.h"

/* Initialize PWM slice for GP26/GP27 + chained DMA channels 1 & 2 (Core 0 at boot). */
void audio_init(void);

/* Queue a console bell ($07 BEL) or F$Alarm bell chime (non-blocking). */
void audio_bell(void);

/* Queue a CoCo 3 SS.Tone ($98) tone (non-blocking). */
void audio_tone(uint8_t vol, uint8_t dur_ticks, uint16_t pitch);

/* Speech from /ssp: where os9_ssp's samples go (Core 0). */
void audio_speech_out(os9_ssp_out_t *out, uint32_t rate_hz);

/* Telemetry. */
uint32_t audio_speech_underruns(void);
uint32_t audio_sample_rate(void);
uint32_t audio_pwm_top(void);
uint32_t audio_refills(void);
uint32_t audio_late_refills(void);

/* Clean silence & DMA stop before watchdog reboot. */
void audio_shutdown(void);

#endif /* PICO_OS9_PORT_AUDIO_H */
