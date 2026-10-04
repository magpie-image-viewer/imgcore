/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the magpie-image-viewer authors */
/* imgcore: the image types shared by sharplib and crxfast at their C ABI.
 * An ic_image is a view: it never owns its pixels. Strides are in elements (not bytes) and may be negative for
 * bottom-up images. Boxes are half-open: [x0, x1) x [y0, y1). Every export of a library built on imgcore returns an
 * ic_status (0 on success, a negative code on failure) and keeps a per-thread message for <lib>_last_error(). */
#ifndef IMGCORE_H
#define IMGCORE_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IC_HEADER_VERSION 1

typedef int32_t ic_status;
enum {
    IC_OK = 0,
    IC_E_ARG = -1,      /* an argument is invalid (null pointer, bad size, box outside the image, wrong pixel type) */
    IC_E_NOMEM = -2,    /* an allocation failed */
    IC_E_SMALL = -3,    /* the input is too small for the measurement */
    IC_E_IO = -4,       /* a file could not be opened or read */
    IC_E_FORMAT = -5,   /* the input is not in the expected format (container, header) */
    IC_E_DECODE = -6,   /* the coded data could not be decoded (JPEG, HEVC, CRX) */
    IC_E_INTERNAL = -7  /* a bug or an unexpected exception */
};

typedef enum ic_pixel { IC_U8 = 1, IC_U16 = 2, IC_F32 = 3 } ic_pixel;

typedef enum ic_layout {
    IC_GREY = 1,     /* one channel */
    IC_RGB8 = 2, /* three interleaved channels, pixel must be IC_U8; width counts pixels, stride counts elements (u8
                      values, so bytes) */
    IC_CFA_RGGB = 3 /* one Bayer mosaic channel; the phase is described by the producing library */
} ic_layout;

typedef struct ic_image {
    void *data;
    int32_t width, height;
    ptrdiff_t stride; /* elements between the starts of two rows */
    int32_t pixel; /* an ic_pixel value; fixed width, since the size of an enum type is implementation-defined in C */
    int32_t layout; /* an ic_layout value */
} ic_image;

typedef struct ic_box {
    int32_t x0, y0, x1, y1; /* half-open */
} ic_box;

/* Size in bytes of one element of the pixel type, 0 for an unknown type. */
static inline size_t ic_pixel_size(ic_pixel p) { return p == IC_U8 ? 1u : p == IC_U16 ? 2u : p == IC_F32 ? 4u : 0u; }

#ifdef __cplusplus
}
#endif
#endif
