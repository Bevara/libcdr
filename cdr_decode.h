/*
 *  CorelDRAW page decoder: the GPAC-free half of the libcdr filter.
 *
 *  This file is part of the Bevara filters, LGPL-2.1-or-later.
 */
#ifndef CDR_DECODE_H
#define CDR_DECODE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
	CDR_OK = 0,
	/* neither a CorelDRAW file nor a Corel Presentation Exchange one */
	CDR_NOT_SUPPORTED,
	/* damaged, or without any page */
	CDR_CORRUPT,
	CDR_NO_MEMORY
} CDRStatus;

typedef struct
{
	/* width x height x 3 bytes, to be released with free() */
	unsigned char *rgb;
	int width, height;
	/* pages in the document */
	int pages;
} CDRPicture;

/* draws one page (0: the first) of a CDR, CDT or CMX file on white */
CDRStatus cdr_decode(const unsigned char *data, size_t size, int page, CDRPicture *out);

#ifdef __cplusplus
}
#endif
#endif
