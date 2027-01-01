/*
 * Ascension-R -- the menu over the running game (game_menu.cpp)
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* The menu and the pad's filter, the photo camera's with it: once, before the title starts. */
void gowa_menu_start(void);
/* It is up. */
int gowa_menu_open(void);
/* The game is in its multiplayer, lobby or match; or back in the main menu. Any thread. */
void gowa_menu_multiplayer(int on);

/* An option as the launcher has it (launcher.cpp); names is NULL for a switch. */
typedef struct {
    const char *label, *def, *desc;
    const char* const* values;
    const char* const* names;
    int n;
} gowa_option_info;
int gowa_option(const char* section, const char* key, gowa_option_info* out);

/* display.frame_cap has changed (main.cpp), graphics.fov (ultrawide.cpp), graphics.photo_camera (photo_camera.cpp),
 * graphics.camera_shake (camera_shake.cpp). */
void gowa_shake_changed(void);
/* graphics.cloth read (cloth.cpp); gowa_cloth_start says so in the log. */
void gowa_cloth_changed(void);
void gowa_cloth_start(void);
/* The parts of the HUD that are shown: display.hud_* (hud.cpp). */
void gowa_hud_changed(void);
void gowa_frame_cap_changed(void);
void gowa_fov_changed(void);
void gowa_photo_changed(void);
/* The photo camera's share of the pad: not 0, the title gets it at rest. */
int gowa_photo_pad(const unsigned short* button);
/* The camera is out. */
int gowa_photo_on(void);
/* The cheats' settings again, and whether they are off for the session (cheats.cpp). */
void gowa_cheats_apply(void);
int gowa_cheats_locked(void);

#ifdef __cplusplus
}
#endif
