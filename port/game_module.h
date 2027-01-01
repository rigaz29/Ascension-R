/*
 * Ascension-R -- what the game's code needs from the program when it is a DLL of its own
 *
 * The Kit release (PORT_GAME_MODULE) builds the game's code into ascension_game.dll on the player's PC, against nothing:
 * no import library, no C runtime. The program fills one table with what the DLL calls (game_module_host.c), and the DLL
 * goes through it (game_module.c). The lists are every symbol the lifted code and the native routines take from outside
 * themselves; a new one is a link error of the DLL, and goes here.
 */
#pragma once
#include <stdint.h>

/* A DLL built for another number is refused. Change it when a list below or a structure they share changes.
 * 2: atol and calloc (native/spu_edge_memo.c). 3: the VRAM guards (port/vram_guard.cpp). 4: two more of them.
 * 5: gowa_vram_cut. 6: the vertex pass's second stride, in rsx_d3d12_vertex_pass_set's high half, and the
 * copy's first vertex in its table (native/spu_edge_gpulight.c). 7: gowa_edge_prop, a mod's proportions
 * (port/edge_prop.c). 8: the multiplayer's hooks (port/online.cpp). 9: the Unlock FPS and MLAA path guards in the
 * data. 10: gowa_vram_manager and gowa_vram_manager_works, the VRAM manager's frames counted (port/vram_guard.cpp).
 * 11: gowa_vram_budget and gowa_vram_budget_init, a reserve in the VRAM pool for the levels' loads (port/vram_guard.cpp).
 * 12: gowa_sound_stop (port/sound_fix.cpp). 13: gowa_cheat_orb_gain, the red orbs picked up (port/cheats.cpp).
 * 14: cellGcm_zpass_expect, a model's second copy (native/spu_edge_copy.c). 15: gowa_mp_tutorial (port/online.cpp).
 * 16: gowa_cheat_unlock (port/cheats.cpp). 17: gowa_photo_step and gowa_photo_place (port/photo_camera.cpp).
 * 18: gowa_ray_seen (port/god_rays.cpp). 19: cellGcm_zpass_hidden, the meshes not seen (native/spu_edge_copy.c).
 * 20: gowa_level_unload (port/level_unload.cpp). 21: gowa_boot_screens (port/boot_screens.cpp). 22: memset (#117).
 * 23: gowa_vram_loader, gowa_vram_hole and gowa_vram_pack, the VRAM pool packed when it runs short (port/vram_guard.cpp).
 * 24: gowa_mp_unlock_items (port/online.cpp). 25: gowa_camera_shake and gowa_shake_from (port/camera_shake.cpp).
 * 26: gowa_hud_show and gowa_hud_text (port/hud.cpp). 27: gowa_cloth_steps (port/cloth.cpp). */
#define GAME_MODULE_ABI 27

/* The program's functions. In the DLL each is one jump through the table. */
#define GAME_MODULE_FUNCS(X)                                                                                                  \
    X(gowa_cheat_damage) X(gowa_cheat_hit) X(gowa_cheat_jump) X(gowa_cheat_magic) X(gowa_cheat_orb_gain) X(gowa_cheat_orbs)   \
    X(gowa_cheat_rage) X(gowa_cheat_unlock)                                                                                   \
    X(gowa_camera_shake) X(gowa_cloth_steps) X(gowa_shake_from) X(gowa_hud_show) X(gowa_hud_text) X(gowa_photo_place) X(gowa_photo_step) X(gowa_poll_wait) X(gowa_ray_seen) X(gowa_wide_aspect) X(gowa_wide_fov) X(gowa_wide_framing) \
    X(lv2_syscall) X(ppu_stdcx64) X(ppu_stwcx32) X(ppu_timebase_now) X(ps3_hle_call) X(ps3_indirect_call)                     \
    X(rsx_d3d12_kept_publish) X(rsx_d3d12_register_vertex_ring) X(rsx_d3d12_vertex_pass_publish) X(rsx_d3d12_vertex_pass_set) \
    X(spu_begin_image) X(spu_drain_call) X(spu_halt) X(spu_ijmp_shadow) X(spu_img_restore) X(spu_indirect_branch)             \
    X(spu_overlay_register_pic_region) X(spu_overlay_register_verified_region) X(spu_rchcnt) X(spu_rdch)                      \
    X(spu_register_function) X(spu_stop) X(spu_workload_register_img) X(spu_wrch)                                             \
    X(vm_read8) X(vm_read16) X(vm_read32) X(vm_read64) X(vm_write8) X(vm_write16) X(vm_write32) X(vm_write64)                 \
    X(gowa_vram_alloc) X(gowa_vram_cut) X(gowa_vram_move) X(gowa_vram_runs) X(gowa_vram_stream) X(gowa_vram_texture)    \
    X(gowa_vram_manager) X(gowa_vram_manager_works) X(gowa_vram_budget) X(gowa_vram_budget_init) X(gowa_vram_loader) X(gowa_vram_hole)      \
    X(gowa_vram_pack) \
    X(cellGcm_zpass_expect) X(cellGcm_zpass_hidden) X(gowa_edge_prop) X(gowa_game_log) X(gowa_mp_tutorial) X(gowa_mp_unlock_items) X(gowa_online_pass) X(gowa_sam_ssl) X(gowa_tss_seen) X(gowa_sound_stop) \
    X(gowa_level_unload) X(gowa_boot_screens)

/* The C runtime's, called by name. The compiler calls memcpy, memmove, memset and memcmp on its own too, and which it
 * calls hangs on the profile of "Optimise for this PC": a part the training never ran is compiled for size (#117). */
#define GAME_MODULE_CRT(X) X(atexit) X(fputc) X(fwrite) X(memcmp) X(memcpy) X(memmove) X(memset) X(sqrt) X(sqrtf)

/* The C runtime's, called through an import. */
#define GAME_MODULE_IMPORTS(X)                                                                                                \
    X(__acrt_iob_func) X(__stdio_common_vfprintf) X(_aligned_malloc) X(abort) X(atoi) X(atol) X(calloc) X(clock) X(fflush)   \
    X(free) X(getenv) X(ldexp) X(log2f) X(malloc) X(strtoul)

/* The program's data that is settled before the guest runs: the DLL keeps a copy, so reading it costs what it did. */
typedef struct { uint8_t* vb; const unsigned char* coh; } GameModuleMm;
#define GAME_MODULE_DATA(X)                                                                                                   \
    X(uint8_t*, vm_base) X(GameModuleMm, g_ppu_mm) X(volatile int, g_spu_direct) X(volatile int, g_spu_ijmp_local)            \
    X(int, g_gowa_patch_disable_depth_of_field) X(int, g_gowa_patch_disable_mesh_trimming) X(int, g_gowa_patch_disable_mlaa)  \
    X(int, g_gowa_patch_disable_motion_blur) X(int, g_gowa_patch_disable_shadows) X(int, g_gowa_patch_mlaa_path_off)        \
    X(int, g_gowa_patch_unlock_fps)

typedef struct GameModuleHost {
    uint32_t abi, size;
#define X(n) void* f_##n;
    GAME_MODULE_FUNCS(X) GAME_MODULE_CRT(X)
#undef X
#define X(n) void* i_##n;
    GAME_MODULE_IMPORTS(X)
#undef X
#define X(t, n) t* d_##n;
    GAME_MODULE_DATA(X)
#undef X
    uint8_t* stack_reset_hint;   /* written while the guest runs, so the DLL reads the program's own */
    uint64_t tls_index;          /* where the program's thread-local block is, and in it the SPU's pending transfer */
    uint64_t tramp_offset;
} GameModuleHost;

typedef struct GameModuleOut {
    const void* functions;       /* the lifted function table */
    uint64_t function_count;
    void* resolver;              /* spu_indirect_branch as the DLL names it */
    void (*sync)(const GameModuleHost*);
    unsigned long tls_index;     /* the loader's, for the DLL's own thread-locals */
    unsigned long thread_id;
} GameModuleOut;

typedef int (*GameModuleInit)(const GameModuleHost*, GameModuleOut*);
