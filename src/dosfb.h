#ifndef TINYFM_DOSFB_H
#define TINYFM_DOSFB_H

#include <stdint.h>

#include "tinyfm.h"

void dosfb_clear(uint8_t *framebuffer, uint8_t attribute);
void dosfb_put(uint8_t *framebuffer,
               int x,
               int y,
               uint8_t character,
               uint8_t attribute);
void dosfb_fill(uint8_t *framebuffer,
                int x,
                int y,
                int width,
                int height,
                uint8_t character,
                uint8_t attribute);

uint8_t dosfb_attribute(uint8_t foreground, uint8_t background);
uint8_t dosfb_from_unicode(uint32_t codepoint);
uint32_t dosfb_cp437_to_unicode(uint8_t character);

#endif
