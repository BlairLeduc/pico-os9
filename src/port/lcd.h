/* lcd.h — ST7365P 320x320 RGB565 panel on spi1 (HW §4, §10).
 *
 * Owned by Core 1 once launched; never called from an IRQ handler and never
 * masks interrupts (audio DMA IRQ may preempt freely).
 */
#ifndef PICO_OS9_LCD_H
#define PICO_OS9_LCD_H

#include <stdint.h>

uint32_t lcd_init(void);
uint32_t lcd_reapply_baud(void);

void lcd_fill(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t rgb565);

void lcd_blit_begin(unsigned x, unsigned y, unsigned w, unsigned h);
void lcd_blit_row(const uint16_t *px, unsigned n);
void lcd_blit_end(void);

#endif /* PICO_OS9_LCD_H */
