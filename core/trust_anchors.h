/* Built-in trust anchors; trust_anchors.c is made by tools/make_trust_anchors.py. */
#ifndef PM_TRUST_ANCHORS_H
#define PM_TRUST_ANCHORS_H

#include "bearssl.h"

/*
 * The anchors, filled in on first call (no union initialisers in
 * C89). Sets *num to how many there are.
 */
const br_x509_trust_anchor *pm_trust_anchors(size_t *num);

#endif
