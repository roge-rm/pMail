/* Built-in trust anchors; trust_anchors.c is made from third_party/trust/. */
#ifndef PM_TRUST_ANCHORS_H
#define PM_TRUST_ANCHORS_H

/* One root certificate as DER, with its name for logs and tests. */
typedef struct {
	const unsigned char *der;
	unsigned long len;
	const char *name;
} pm_trust_anchor;

/* The anchors. Sets *num to how many there are. */
const pm_trust_anchor *pm_trust_anchors(unsigned long *num);

#endif
