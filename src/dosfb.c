#include "dosfb.h"

_Static_assert(TINYFM_FRAMEBUFFER_BYTES == 4800u, "Framebuffer must be 80x30 cells");

uint8_t dosfb_attribute(uint8_t foreground, uint8_t background)
{
    return (uint8_t)((foreground & 0x0fu) | ((background & 0x0fu) << 4u));
}

uint8_t dosfb_from_unicode(uint32_t codepoint)
{
    if (codepoint < 0x80u) {
        return (uint8_t)codepoint;
    }

    switch (codepoint) {
        case 0x2500u: return 0xc4u; /* ─ */
        case 0x2502u: return 0xb3u; /* │ */
        case 0x250cu: return 0xdau; /* ┌ */
        case 0x2510u: return 0xbfu; /* ┐ */
        case 0x2514u: return 0xc0u; /* └ */
        case 0x2518u: return 0xd9u; /* ┘ */
        case 0x251cu: return 0xc3u; /* ├ */
        case 0x2524u: return 0xb4u; /* ┤ */
        case 0x252cu: return 0xc2u; /* ┬ */
        case 0x2534u: return 0xc1u; /* ┴ */
        case 0x253cu: return 0xc5u; /* ┼ */
        case 0x2550u: return 0xcdu; /* ═ */
        case 0x2551u: return 0xbau; /* ║ */
        case 0x2554u: return 0xc9u; /* ╔ */
        case 0x2557u: return 0xbbu; /* ╗ */
        case 0x255au: return 0xc8u; /* ╚ */
        case 0x255du: return 0xbcu; /* ╝ */
        case 0x255fu: return 0xc7u; /* ╟ */
        case 0x2562u: return 0xb6u; /* ╢ */
        case 0x2564u: return 0xd1u; /* ╤ */
        case 0x2567u: return 0xcfu; /* ╧ */
        case 0x256au: return 0xd8u; /* ╪ */
        case 0x256cu: return 0xceu; /* ╬ */
        case 0x2191u: return 0x18u; /* ↑ */
        case 0x2026u: return (uint8_t)'.';
        default: return (uint8_t)'?';
    }
}

uint32_t dosfb_cp437_to_unicode(uint8_t character)
{
    if (character < 0x80u) {
        return character;
    }

    switch (character) {
        case 0xb3u: return 0x2502u;
        case 0xb4u: return 0x2524u;
        case 0xb6u: return 0x2562u;
        case 0xbau: return 0x2551u;
        case 0xbbu: return 0x2557u;
        case 0xbcu: return 0x255du;
        case 0xbfu: return 0x2510u;
        case 0xc0u: return 0x2514u;
        case 0xc1u: return 0x2534u;
        case 0xc2u: return 0x252cu;
        case 0xc3u: return 0x251cu;
        case 0xc4u: return 0x2500u;
        case 0xc5u: return 0x253cu;
        case 0xc7u: return 0x255fu;
        case 0xc8u: return 0x255au;
        case 0xc9u: return 0x2554u;
        case 0xcdu: return 0x2550u;
        case 0xceu: return 0x256cu;
        case 0xcfu: return 0x2567u;
        case 0xd1u: return 0x2564u;
        case 0xd8u: return 0x256au;
        case 0xd9u: return 0x2518u;
        case 0xdau: return 0x250cu;
        case 0x18u: return 0x2191u;
        default: return (uint32_t)'?';
    }
}

void dosfb_clear(uint8_t *framebuffer, uint8_t attribute)
{
    dosfb_fill(framebuffer,
               0,
               0,
               TINYFM_COLUMNS,
               TINYFM_ROWS,
               (uint8_t)' ',
               attribute);
}

void dosfb_put(uint8_t *framebuffer,
               int x,
               int y,
               uint8_t character,
               uint8_t attribute)
{
    if (x < 0 || y < 0 || x >= TINYFM_COLUMNS || y >= TINYFM_ROWS) {
        return;
    }
    size_t offset = ((size_t)y * TINYFM_COLUMNS + (size_t)x) * 2u;
    framebuffer[offset] = character;
    framebuffer[offset + 1u] = attribute;
}

void dosfb_fill(uint8_t *framebuffer,
                int x,
                int y,
                int width,
                int height,
                uint8_t character,
                uint8_t attribute)
{
    for (int row = 0; row < height; ++row) {
        for (int column = 0; column < width; ++column) {
            dosfb_put(framebuffer, x + column, y + row, character, attribute);
        }
    }
}
