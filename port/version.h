/*
 * Ascension-R -- the version. `gowa.py package` reads it as well, and packages each version once.
 */
#ifndef ASCENSION_R_VERSION_H
#define ASCENSION_R_VERSION_H

#define AR_VERSION    "0.6.2"
#define AR_VERSION_RC 0,6,2,0  /* for the file's properties: major, minor, patch, and the alpha's number (0: none) */

/* What the shaders were built ahead for, the first line of <cache>.precompiled and <cache>.dxil.prebuilt.done and the
 * start of <cache>.warmed: this version, and a number that goes up when a build of the same version finds more of them
 * or makes others, so that the next start builds them. */
#define AR_SHADERS_FOR "Ascension-R " AR_VERSION " shaders 1"

#endif
