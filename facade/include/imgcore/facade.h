/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the magpie-image-viewer authors */
/* imgcore facade: the one library the Python runners load. It links crxfast (CR3 container, CRX decode) and sharplib
 * (measurements) and exposes their work as a few coarse calls on owned handles, so a caller does not shuttle pixel
 * arrays between libraries.
 *
 * Status: ABI 0 = unstable (development stage). Sections marked PLANNED are declared so the shape can be reviewed;
 * they return IMC_E_UNSUPPORTED until their phase lands (notes/2026-10-26-imgcore-facade.md in the magpie checkout).
 * The ABI is frozen at 1 at the first release.
 *
 * Conventions (those of imgcore.h): every export returns an ic_status (0 = ok, negative = failure) and keeps the
 * message for imc_last_error() on the calling thread; images are ic_image views, boxes are half-open ic_box in the
 * coordinates named by each call; threads: 0 = all cores, 1 = the calling thread only, n = up to n.
 *
 * Ownership: an imc_buf owns its pixels and is reference counted (atomically); an ic_image obtained from
 * imc_buf_view is valid while the caller holds a reference. An imc_frame is used by one thread at a time; separate
 * frames may be used from separate threads. All calls release nothing to Python: a ctypes binding (CDLL) drops the
 * GIL for the whole call, which is the point of making the calls coarse. */
#ifndef IMGCORE_FACADE_H
#define IMGCORE_FACADE_H

#include "imgcore/imgcore.h"

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#if defined(IMC_BUILD_DLL)
#define IMC_API __declspec(dllexport)
#else
#define IMC_API __declspec(dllimport)
#endif
#else
#define IMC_API __attribute__((visibility("default")))
#endif

#define IMC_ABI_VERSION 0

/* Status codes beyond ic_status. */
#define IMC_E_UNSUPPORTED (-200) /* a PLANNED call, or a build without the part it needs */
#define IMC_E_LIBRARY (-201)     /* a linked library reports another ABI than the one this build expects */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct imc_buf imc_buf;     /* an owned, reference-counted 2-D pixel buffer */
typedef struct imc_frame imc_frame; /* an open CR3 frame (owns the crxfast handle and its info) */

/* ---------------------------------------------------------------------------------------------- library */
IMC_API int32_t imc_abi_version(void);
IMC_API const char *imc_version(void);
/* Message of the last failed call on this thread (empty after a success). */
IMC_API const char *imc_last_error(void);
/* ABI numbers of the libraries this build is linked with (what imc_check compares with what it was built for). */
IMC_API int32_t imc_crxfast_abi(void);
IMC_API int32_t imc_sharp_abi(void);
/* IC_OK when both libraries have the expected ABI and the CPU can run them, else IMC_E_LIBRARY or the library's
 * own status, with the message in imc_last_error(). A binding calls it once after loading. */
IMC_API ic_status imc_check(void);

/* ---------------------------------------------------------------------------------------------- buffers */
/* A new buffer of width x height pixels (stride = width, or 3 * width for IC_RGB8), zero-filled, with one reference.
 * *out is NULL on failure. */
IMC_API ic_status imc_buf_new(int32_t width, int32_t height, int32_t pixel, int32_t layout, imc_buf **out);
IMC_API void imc_buf_retain(imc_buf *b);
IMC_API void imc_buf_release(imc_buf *b); /* drops one reference; the pixels go with the last one */
/* The buffer as an ic_image view (valid while a reference is held). */
IMC_API ic_status imc_buf_view(const imc_buf *b, ic_image *out);

/* ---------------------------------------------------------------------------------------------- frames */
/* What the rating needs of the file, copied out of crxfast_info (the facade does not expose crxfast's struct). */
typedef struct imc_frame_info {
    int32_t raw_width, raw_height;      /* sensor mosaic */
    int32_t cleft, ctop, cwidth, cheight; /* the visible image within the sensor */
    int32_t left_margin, top_margin;    /* decoder margins (dark strip side and top) */
    int32_t nbits;                      /* bit depth of the coded samples */
    int32_t cfa_layout;                 /* crxfast_info.cfa_layout */
    int32_t iso;
    int32_t canon_black[4]; /* maker-note ChannelBlackLevel, colour order R, G(red rows), B, G(blue rows) */
    int32_t canon_white;
    float cam_mul[4];
    float rgb_cam[3][4];
    float shutter, aperture, focal_len;
} imc_frame_info;

/* Opens a CR3 file (read only). *out is NULL on failure. */
IMC_API ic_status imc_open(const char *path, imc_frame **out);
IMC_API void imc_close(imc_frame *f);
IMC_API ic_status imc_frame_get_info(const imc_frame *f, imc_frame_info *out);

/* Decodes the Bayer window *win (half-open, sensor coordinates, all even) into a NEW IC_U16 IC_CFA_RGGB buffer of
 * exactly the window's size, the window pixel (x0, y0) at (0, 0). plane_mask and guard as crxfast_decode_window (15 =
 * all planes, CRXFAST_PRUNE_HF 0x80 prunes; guard <= 0 = 32). The result is bit-identical to crxfast_decode_window
 * into a caller buffer; the caller releases *out. */
IMC_API ic_status imc_decode(imc_frame *f, const ic_box *win, int32_t plane_mask, int32_t threads, int32_t guard,
                             imc_buf **out);

/* ---------------------------------------------------------------------------------------------- measurements
 * Thin wrappers over sharplib that take buffers, so a binding passes handles. Values are exactly sharplib's. */

/* Read-noise variance of the R, G1, G2, B planes of the dark strip: columns [x0, x1) of rows [y0, y1) of buf (an
 * IC_U16 IC_CFA_RGGB buffer), the strip's top-left pixel having CFA phase cfa (SHARP_CFA_*). sharp_raw_ob_variance. */
IMC_API ic_status imc_ob_variance(const imc_buf *buf, const ic_box *strip, int32_t cfa, double var[4]);

/* Box Edges on a grey u8 buffer: sharp_measure_tiles with the tile sizes tiles[0..n_tiles) (0..8). Writes the
 * sharp_features struct of sharp.h into features (sizeof = sharp_struct_size(SHARP_STRUCT_FEATURES), opaque here)
 * and es_q75[i] per tile size. */
IMC_API ic_status imc_measure_tiles(const imc_buf *grey, const ic_box *box, float iso, const int32_t *tiles,
                                    int32_t n_tiles, void *features, size_t features_size, float *es_q75);

/* ---------------------------------------------------------------------------------------------- PLANNED: rating
 * The coarse calls the runners will use. imc_rate decodes and rates one frame on a box (and optionally a subject
 * mask); imc_rerate rates it again on other coordinates reusing what the frame kept (the decoded band, the noise
 * model, the JPEG), so an AF box -> subject mask switch does not decode again.
 *
 * The result is a list of named doubles, not a struct: the cache row of a frame holds ~100 columns that grow with
 * the model, and a flat list with a name table adds a column without an ABI change. imc_result_count() and
 * imc_result_name(i) are fixed for a library build; a binding builds its dict from them once. NaN = no value. */
#define IMC_RATE_JPEG 1u /* the JPEG preview side (box edges, tone, blur) */
#define IMC_RATE_RAW 2u /* the RAW side (noise, features, RAW box edges, cutoff, edge width) */
#define IMC_RATE_BLUR 4u /* the blur meter on the JPEG crop */

typedef struct imc_rate_request {
    int32_t version; /* IMC_RATE_REQUEST_VERSION */
    uint32_t flags; /* IMC_RATE_* */
    ic_box box; /* AF box or subject bounding box, full-resolution image pixels */
    const uint8_t *mask; /* NULL, or width x height bytes (stride = width) of a subject mask over mask_roi */
    ic_box mask_roi; /* the image region the mask covers */
    float iso;
    int32_t threads;
    int32_t reserved[8]; /* 0 */
} imc_rate_request;
#define IMC_RATE_REQUEST_VERSION 1

IMC_API int32_t imc_result_count(void);
IMC_API const char *imc_result_name(int32_t i);
IMC_API ic_status imc_rate(imc_frame *f, const imc_rate_request *req, double *values, int32_t n_values);
IMC_API ic_status imc_rerate(imc_frame *f, const imc_rate_request *req, double *values, int32_t n_values);

#ifdef __cplusplus
}
#endif
#endif
