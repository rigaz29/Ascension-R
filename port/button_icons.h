/*
 * The button icons the game shows, as those of what the player plays with: Xbox's, Nintendo's or the keyboard's keys
 * in place of the PlayStation ones it has. Drawn here when the game starts (Windows' GDI+), handed to the game as a
 * texture mod's pictures are (textures.h); a mod's own picture of a button wins.
 *
 * input.button_icons: auto (the default) follows the controller or keyboard last used, while the game runs;
 * playstation (the game's own), xbox, nintendo or keyboard stay with one. GOWA_BUTTON_ICONS does the same for one
 * run; cycle there goes through all four, a few seconds each, for a look at them.
 *
 * Buttons go by their place on the controller: Cross, the bottom one, is A on Xbox's and B on Nintendo's. The
 * keyboard's are the first key [keyboard] has for each. What has no letter of a maker on it stays the game's: the
 * sticks and the D-pad (with the keyboard, the stick is its four keys, and the D-pad an arrow key when it is on them).
 */
#ifndef GOWA_BUTTON_ICONS_H
#define GOWA_BUTTON_ICONS_H

#include <stdint.h>
#include <vector>

enum { ICONS_OWN = 0, ICONS_XBOX, ICONS_NINTENDO, ICONS_KEYBOARD, ICONS_SETS };

struct IconPicture {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba;   /* rows top down, tightly packed; the alpha not multiplied in */
};

/* Reads the setting; 0 when it is the game's own icons for good (nothing to do), else 1: a thread draws the icons
 * and follows the device, calling changed() when other icons are to be shown. */
int icons_start(void (*changed)(void));

/* Whether a texture of this size may be one of them, and whether id is. */
bool icons_size(uint32_t w, uint32_t h);
bool icons_known(uint64_t id);
/* The set shown now, ICONS_*: the game's own until the others are drawn. */
int icons_now(void);
/* id in this set: 0 the game's own, 1 a picture (icons_get), 2 one made over the game's own (icons_over). */
int icons_kind(int set, uint64_t id);
/* The picture; stays as it is until the program ends. NULL: none. */
const IconPicture* icons_get(int set, uint64_t id);
/* The controls screen's controller with this set's letters on its buttons, over the game's own picture of it. */
bool icons_over(int set, uint64_t id, uint32_t w, uint32_t h, const uint8_t* base, IconPicture* out);

/* Draws every picture now, for tests: what icons_get gives. False when GDI+ does not start. */
bool icons_draw_all(void);

#endif
