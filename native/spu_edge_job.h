/*
 * The EDGE geometry job as a whole (spu_edge_job.c): what the job's start tells about it.
 */
#ifndef SPU_EDGE_JOB_H
#define SPU_EDGE_JOB_H

#include "spu_context.h"
#include <stdint.h>

#define EJ_SLOTS 22

/* EJ_VEL: a velocity job (output piece 0x75F580), a lit job's arrays and the previous frame's
 * position, which the title's velocity draws read; slot 19 holds the previous frame's matrix, and a
 * skinned one's slots 8 and 9 the previous palette (slots 6 and 7 this frame's). */
enum { EJ_POS, EJ_POS_SKIN, EJ_LIT, EJ_LIT_SKIN, EJ_OTHER, EJ_VEL, EJ_VEL_SKIN, EJ_KINDS };
enum { EJ_BAD_LAYOUT = 1 };

/* A job's input set and descriptor, read from the local store at the job's entry. */
typedef struct {
    uint32_t base, end;                 /* the job's buffer set */
    uint32_t slot_lsa[EJ_SLOTS];        /* each filled slot's place in the set (0: empty) */
    uint32_t slot_size[EJ_SLOTS];
    uint32_t slot_ea[EJ_SLOTS];
    uint32_t desc[40];                  /* LS 0x0C00: words 14-39 are the job's */
    uint32_t out_piece, in_piece, meth_piece;   /* slots 1, 2, 3 (their EAs) */
    int skinned;                        /* slot 6 filled: the matrix palette */
    int kind;                           /* EJ_POS ... EJ_VEL_SKIN */
    uint16_t nverts, nidx;              /* the segment header's counts (slot 13) */
} ej_view;

/* 0, or EJ_BAD_LAYOUT when the input set does not look as described. base: the job's buffer set, or
 * 0 at its entry, where the previous job's set says which is its own (wrong after another module's
 * jobs). */
int ej_read(const spu_context* ctx, ej_view* v, uint32_t base);

/* A model's second copy (spu_edge_copy.c): its last counts, where the new one is still out. At the job's start. */
void edge_copy_job(const spu_context* ctx);
int cellGcm_zpass_expect(uint32_t report_ea, uint32_t key, uint32_t shape);
int cellGcm_zpass_hidden(uint32_t report_ea, uint32_t key);

/* A mod's proportions (spu_edge_prop.c): a skinned job's palette pieces made anew, at its start. */
void edge_prop_job(spu_context* ctx);
/* The program's side of it (port/edge_prop.c; in the Kit's DLL, a jump through game_module.h's table). */
int gowa_edge_prop(uint8_t* ls, const uint32_t* slot_lsa, const uint32_t* slot_size, const uint32_t* slot_ea);

#endif
