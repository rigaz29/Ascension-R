/*
 * Ascension-R -- what a session leaves behind when something goes wrong (report.cpp)
 */
#ifndef GOWA_REPORT_H
#define GOWA_REPORT_H

#include <stddef.h>

/* How a session's log says it ended. */
enum SessionEnd {
    SESSION_NONE,       /* no log, or only the launcher was open in it */
    SESSION_NO_START,   /* the game was to start, and did not */
    SESSION_CLEAN,      /* the window closed, or the game quit */
    SESSION_SUDDEN,     /* the log just stops */
    SESSION_FROZE,      /* frames stopped, and the log stops there */
    SESSION_GPU_LOST,   /* the graphics device was lost */
    SESSION_CRASH       /* an exception nothing handled */
};

/* The session writes its log to path: its system lines go there now. */
void gowa_report_session_start(const char* log_path);

/* An address as module+offset, the game's own read against its map. */
void gowa_where(const void* addr, char* out, size_t n);

/* Watches for frames that stop, in a session with a log or with GOWA_FREEZE_WATCH set. */
void gowa_freeze_watch_start(void);

/* How the session before this one ended, and in *fg_stuck whether its last freeze was the GPU stopped behind frame
 * generation's swap chain. */
SessionEnd gowa_last_session(int* fg_stuck = NULL);

/* 1 if one of the last five sessions lost the graphics device. */
int gowa_gpu_lost_lately(void);

/* Makes the zip of the last sessions beside the logs, and puts its path in out. 0 = made. */
int gowa_report_create(int with_saves, char* out, size_t n);

/* Packs the directory `dir` into `zip_path` (`files_out`, if given, receives the file count).
 * also: a second directory, into the zip's folder also_as. 0 = made, -1 = failed with message in why. */
int gowa_zip_folder(const wchar_t* dir, const wchar_t* zip_path, char* why = 0, size_t why_len = 0, int* files_out = 0,
                    const wchar_t* also = 0, const wchar_t* also_as = 0);

/* The AMD FSR upscalers the last sessions' logs name, newest first: the version the FSR API gave ("4.1.2"), and what it
 * was asked for ("" the newest the GPU takes, else the start of a version, "3.1"). Their number, at most n. */
struct GowaFsrSeen { char version[32]; char asked[16]; };
int gowa_fsr_seen(GowaFsrSeen* out, int n);

#endif
