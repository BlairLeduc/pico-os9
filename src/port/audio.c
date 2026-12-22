/* audio.c — PicoCalc chained PWM5 DMA stereo audio driver (HW §5, §10).
 *
 * Hardware invariants (HW §5, §10):
 *   - GP26 (PWM5_A, Left) + GP27 (PWM5_B, Right), slice queried dynamically.
 *   - Explicit DMA channels 1 & 2 (LCD owns 0; carrier PSRAM owns 3-4).
 *   - Power-of-two aligned 2,048-byte ring (2 x 256 words = 2 x 128 frames
 *     at 2x oversampling -> ~3.5 ms refill period at 36.6 kHz).
 *   - DMA_IRQ_0 at priority 0x40 (preempts default 0x80 I2C/UART/timer IRQs).
 *   - ISR and synth render functions live in SRAM (__not_in_flash_func / OS9_HOT1).
 */
#include "audio.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "pico/platform.h"

#include "os9_audio.h"

#define AUDIO_PIN_L       26u
#define AUDIO_PIN_R       27u

/* Explicit DMA channels (LCD=0, Audio=1..2, Carrier PSRAM=3..4). */
#define AUDIO_DMA_CH0     1u
#define AUDIO_DMA_CH1     2u

/* 2 halves x 256 words (128 stereo frames x 2x oversample) = 2,048 bytes. */
#define AUDIO_HALF_FRAMES 128u
#define AUDIO_HALF_WORDS  (AUDIO_HALF_FRAMES * 2u)
#define AUDIO_RING_WORDS  (AUDIO_HALF_WORDS * 2u)
#define AUDIO_RING_BITS   11u /* 2^11 = 2048 bytes */

static uint32_t s_audio_ring[AUDIO_RING_WORDS] __attribute__((aligned(2048)));
static os9_audio_synth_t s_synth;

static uint              s_slice;
static uint32_t          s_pwm_top;
static uint32_t          s_sample_rate;
static bool              s_running;
static volatile uint32_t s_refills;
static volatile uint32_t s_late_refills;

static void __not_in_flash_func(audio_dma_isr)(void) {
    uint32_t mask = dma_hw->ints0 & ((1u << AUDIO_DMA_CH0) | (1u << AUDIO_DMA_CH1));
    dma_hw->ints0 = mask;

    if (mask & (1u << AUDIO_DMA_CH0)) {
        if (dma_channel_is_busy(AUDIO_DMA_CH0)) {
            s_late_refills++;
        } else {
            os9_audio_render_pwm_2x(&s_synth, &s_audio_ring[0],
                                    AUDIO_HALF_FRAMES, s_pwm_top);
            dma_channel_set_read_addr(AUDIO_DMA_CH0, &s_audio_ring[0], false);
            dma_channel_set_trans_count(AUDIO_DMA_CH0, AUDIO_HALF_WORDS, false);
            s_refills++;
        }
    }
    if (mask & (1u << AUDIO_DMA_CH1)) {
        if (dma_channel_is_busy(AUDIO_DMA_CH1)) {
            s_late_refills++;
        } else {
            os9_audio_render_pwm_2x(&s_synth, &s_audio_ring[AUDIO_HALF_WORDS],
                                    AUDIO_HALF_FRAMES, s_pwm_top);
            dma_channel_set_read_addr(AUDIO_DMA_CH1, &s_audio_ring[AUDIO_HALF_WORDS], false);
            dma_channel_set_trans_count(AUDIO_DMA_CH1, AUDIO_HALF_WORDS, false);
            s_refills++;
        }
    }
}

void audio_init(void) {
    if (s_running) return;

    uint32_t clk_hz = clock_get_hz(clk_sys);
    /* HW §5.2: ~73.2 kHz ultrasonic carrier at 150 MHz (TOP=2047, 11-bit) or
     * 300 MHz (TOP=4095, 12-bit), 2x oversampled -> ~36,621 Hz sample rate. */
    s_pwm_top     = (clk_hz >= 250000000u) ? 4095u : 2047u;
    s_sample_rate = clk_hz / ((s_pwm_top + 1u) * 2u);
    os9_audio_init(&s_synth, s_sample_rate);

    /* Ramp smoothly from 0 to mid-scale over the initial ring to avoid boot pop. */
    uint32_t mid = (s_pwm_top + 1u) >> 1;
    for (uint32_t i = 0; i < AUDIO_RING_WORDS; i++) {
        uint32_t lvl = (i < AUDIO_HALF_WORDS)
                           ? ((mid * i) / AUDIO_HALF_WORDS)
                           : mid;
        s_audio_ring[i] = lvl | (lvl << 16);
    }

    /* Configure GP26/GP27 on their shared PWM slice (slice 5). */
    gpio_set_function(AUDIO_PIN_L, GPIO_FUNC_PWM);
    gpio_set_function(AUDIO_PIN_R, GPIO_FUNC_PWM);
    s_slice = pwm_gpio_to_slice_num(AUDIO_PIN_L);

    pwm_config pcfg = pwm_get_default_config();
    pwm_config_set_clkdiv_int(&pcfg, 1u);
    pwm_config_set_wrap(&pcfg, (uint16_t)s_pwm_top);
    pwm_init(s_slice, &pcfg, false);
    pwm_set_both_levels(s_slice, 0u, 0u);

    /* Claim and configure ping-pong chained DMA channels 1 & 2. */
    dma_channel_claim(AUDIO_DMA_CH0);
    dma_channel_claim(AUDIO_DMA_CH1);

    uint dreq = pwm_get_dreq(s_slice);
    volatile void *cc_reg = &pwm_hw->slice[s_slice].cc;

    dma_channel_config c0 = dma_channel_get_default_config(AUDIO_DMA_CH0);
    channel_config_set_transfer_data_size(&c0, DMA_SIZE_32);
    channel_config_set_read_increment(&c0, true);
    channel_config_set_write_increment(&c0, false);
    channel_config_set_ring(&c0, false, AUDIO_RING_BITS);
    channel_config_set_dreq(&c0, dreq);
    channel_config_set_chain_to(&c0, AUDIO_DMA_CH1);

    dma_channel_config c1 = dma_channel_get_default_config(AUDIO_DMA_CH1);
    channel_config_set_transfer_data_size(&c1, DMA_SIZE_32);
    channel_config_set_read_increment(&c1, true);
    channel_config_set_write_increment(&c1, false);
    channel_config_set_ring(&c1, false, AUDIO_RING_BITS);
    channel_config_set_dreq(&c1, dreq);
    channel_config_set_chain_to(&c1, AUDIO_DMA_CH0);

    dma_channel_configure(AUDIO_DMA_CH0, &c0, cc_reg, &s_audio_ring[0],
                          AUDIO_HALF_WORDS, false);
    dma_channel_configure(AUDIO_DMA_CH1, &c1, cc_reg, &s_audio_ring[AUDIO_HALF_WORDS],
                          AUDIO_HALF_WORDS, false);

    dma_hw->ints0 = (1u << AUDIO_DMA_CH0) | (1u << AUDIO_DMA_CH1);
    dma_channel_set_irq0_enabled(AUDIO_DMA_CH0, true);
    dma_channel_set_irq0_enabled(AUDIO_DMA_CH1, true);

    irq_set_exclusive_handler(DMA_IRQ_0, audio_dma_isr);
    irq_set_priority(DMA_IRQ_0, 0x40u);
    irq_set_enabled(DMA_IRQ_0, true);

    s_refills      = 0u;
    s_late_refills = 0u;
    s_running      = true;

    pwm_set_enabled(s_slice, true);
    dma_channel_start(AUDIO_DMA_CH0);
}

void audio_bell(void) {
    if (!s_running) return;
    (void)os9_audio_push_bell(&s_synth);
}

void audio_tone(uint8_t vol, uint8_t dur_ticks, uint16_t pitch) {
    if (!s_running) return;
    (void)os9_audio_push_tone(&s_synth, vol, dur_ticks, pitch);
}

static uint32_t speech_room(void *ctx) {
    (void)ctx;
    return os9_audio_speech_room(&s_synth);
}

static void speech_push(void *ctx, const int16_t *pcm, uint32_t n) {
    (void)ctx;
    os9_audio_speech_push(&s_synth, pcm, n);
}

static void speech_end(void *ctx) {
    (void)ctx;
    os9_audio_speech_end(&s_synth);
}

static bool speech_pending(void *ctx) {
    (void)ctx;
    return os9_audio_speech_pending(&s_synth);
}

void audio_speech_out(os9_ssp_out_t *out, uint32_t rate_hz) {
    os9_audio_speech_rate(&s_synth, rate_hz);
    out->ctx     = NULL;
    out->room    = speech_room;
    out->push    = speech_push;
    out->end     = speech_end;
    out->pending = speech_pending;
}

uint32_t audio_speech_underruns(void) { return s_synth.sp_underruns; }

uint32_t audio_sample_rate(void)  { return s_sample_rate; }
uint32_t audio_pwm_top(void)      { return s_pwm_top; }
uint32_t audio_refills(void)      { return s_refills; }
uint32_t audio_late_refills(void) { return s_late_refills; }

void audio_shutdown(void) {
    if (!s_running) return;
    s_running = false;
    irq_set_enabled(DMA_IRQ_0, false);
    dma_channel_set_irq0_enabled(AUDIO_DMA_CH0, false);
    dma_channel_set_irq0_enabled(AUDIO_DMA_CH1, false);
    /* Break chaining on both channels before aborting so aborting one cannot
     * re-trigger its partner and leave a non-zero DC level on PWM CC (L1). */
    dma_channel_config stop0 = dma_channel_get_default_config(AUDIO_DMA_CH0);
    channel_config_set_enable(&stop0, false);
    channel_config_set_chain_to(&stop0, AUDIO_DMA_CH0);
    dma_channel_set_config(AUDIO_DMA_CH0, &stop0, false);

    dma_channel_config stop1 = dma_channel_get_default_config(AUDIO_DMA_CH1);
    channel_config_set_enable(&stop1, false);
    channel_config_set_chain_to(&stop1, AUDIO_DMA_CH1);
    dma_channel_set_config(AUDIO_DMA_CH1, &stop1, false);

    dma_channel_abort(AUDIO_DMA_CH0);
    dma_channel_abort(AUDIO_DMA_CH1);
    pwm_set_both_levels(s_slice, 0u, 0u);
    pwm_set_enabled(s_slice, false);
}
