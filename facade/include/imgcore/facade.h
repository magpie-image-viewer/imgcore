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

/* Wraps a crxfast handle the caller already opened (it stays the caller's: imc_close does not close it). The handle must
 * come from the crxfast instance this library is linked with: a binding that loaded crxfast itself compares
 * imc_linked_symbol(IMC_SYM_CRXFAST_OPEN) with the address of its own crxfast_open first (on Linux and macOS the dynamic
 * loader shares a library already loaded under the same soname). The caller serialises decodes of one handle. */
IMC_API ic_status imc_frame_adopt(void *handle, imc_frame **out);
#define IMC_SYM_CRXFAST_OPEN 0 /* crxfast_open */
#define IMC_SYM_SHARP_ABI 1 /* sharp_abi_version */
/* Address of a linked library function as this library resolved it (NULL for an unknown id). */
IMC_API void *imc_linked_symbol(int32_t which);

/* ---------------------------------------------------------------------------------------------- RAW read composite
 * imc_raw_read: Magpie's rawgate._noise_read in one call. From the AF box (image px) it derives the analysis window
 * (box plus margin, even corners), the Dark Strip rows and the band above them (band_rows), the columns from 0 past the
 * left margin, and, with IMC_RAW_WIDEN, the window of the RAW Box shrink (box plus rb_margin, the demosaic pad and
 * shrink_margin, origin on a multiple of 4), so one decode serves all of them. Then: one full decode of that read
 * (planes 15) from sensor column 0, the Dark Strip (sharp_raw_ob_measure, the tags standing in when it fails), the
 * read-noise variances of the strip (sharp_raw_ob_variance) and Frame Noise on the band's lit columns with the window
 * plus exclude_px left out (sharp_raw_noise_frame). The decoded read stays with the frame (imc_frame_band): a later call
 * whose read lies inside it decodes nothing (imc_rerate, the AF box -> subject box switch). The constants are the
 * caller's (imc_raw_params, Magpie's names). Every number equals the Python path's. */
typedef struct imc_raw_params {
    int32_t version; /* IMC_RAW_PARAMS_VERSION */
    int32_t margin; /* rawfeat.MARGIN: sensor px around the box (analysis window) */
    int32_t ob_row_pad; /* rawfeat.OB_ROW_PAD */
    int32_t band_top; /* rawfeat.OB_BAND_TOP */
    int32_t band_rows; /* rawfeat.OB_BAND_ROWS */
    int32_t band_lead; /* rawfeat.OB_BAND_LEAD */
    int32_t rb_margin; /* rawgate.RB_MARGIN */
    int32_t rb_min; /* the RAW Box needs this many px a side after clipping (32) */
    int32_t pad; /* rawcrop.PAD: demosaic margin */
    int32_t shrink_margin; /* rawcrop.SHRINK_MARGIN */
    int32_t exclude_px; /* framenoise.EXCLUDE_PX */
    int32_t ob_inset[2], ob_min_w, ob_guard, ob_scan_past, ob_ref[2], ob_black_min_w, ob_block, ob_band_min;
    double ob_settle_k, ob_step_min; /* rawfeat.OB_* (the Dark Strip, as sharp_ob_params) */
    int32_t reserved[8];
} imc_raw_params;
#define IMC_RAW_PARAMS_VERSION 1
#define IMC_RAW_WIDEN 1u /* widen the read to the RAW Box shrink window */

typedef struct imc_raw_read_result {
    int32_t version; /* IMC_RAW_READ_VERSION */
    int32_t why; /* IMC_RAW_OK or IMC_RAW_* below (no reading; the status is still IC_OK) */
    int32_t window[4]; /* analysis window sx0, sy0, sx1, sy1 (sensor px) */
    int32_t ob_rows[2]; /* oy0, oy1: the window's rows plus ob_row_pad */
    int32_t band[2]; /* by0, by1: the rows of the Dark Strip and Frame Noise band */
    int32_t read[4]; /* the decoded read: 0, ey0, eX1, ey1 (sensor px) */
    int32_t x1; /* X1: the band's columns [0, X1) */
    int32_t widened; /* the read is wider than the band (the RAW Box window) */
    int32_t ob_cols[2]; /* the read-noise strip [o0, o1), or 0 0 */
    int32_t ob_kind, ob_why, ob_has_black, ob_edge, ob_skip, ob_black_cols[2]; /* sharp_ob_measure */
    int32_t black_measured; /* black is the Dark Strip's (else the tags') */
    double black[4]; /* R, G1, G2, B as Magpie stores it (float32-rounded), DN */
    double ob_black[4]; /* the Dark Strip's own R, G1, G2, B means (double), DN */
    double obv[4]; /* read-noise variance R, G1, G2, B, DN^2 */
    int32_t band_cfa; /* SHARP_CFA_* of the band's first lit column (Frame Noise) */
    int32_t nf_status; /* sharp_noise_frame.status (-1: not run) */
    int32_t nf_tiles, nf_bins;
    double nf_a, nf_a_se, nf_resid, nf_contam, nf_b_g, nf_m_lo, nf_m_hi, nf_ms; /* sharp_noise_frame */
    double ms_decode, ms_noise; /* wall time of the decode with the Dark Strip, and of the rest */
    int32_t decoded; /* 1 when this call decoded, 0 when it reused the frame's read */
    int32_t reserved[7];
} imc_raw_read_result;
#define IMC_RAW_READ_VERSION 1
#define IMC_RAW_OK 0
#define IMC_RAW_OUTSIDE 1 /* the AF box lies outside the sensor crop */
#define IMC_RAW_NO_STRIP 2 /* no optical-black strip (ob_why says why) */

IMC_API ic_status imc_raw_read(imc_frame *f, const imc_raw_params *p, const ic_box *box, uint32_t flags,
                               int32_t threads, imc_raw_read_result *out);
/* The frame's decoded read (one more reference for the caller, who releases it) and its sensor rectangle; *out is NULL
 * when the frame holds none. */
IMC_API ic_status imc_frame_band(imc_frame *f, imc_buf **out, ic_box *rect);
/* Drops the frame's decoded read. */
IMC_API void imc_frame_drop_band(imc_frame *f);

/* ---------------------------------------------------------------------------------------------- JPEG read composite
 * imc_jpeg_read: the JPEG side of Magpie's first pass (fastframe.analyse with boxbackend.cpp_box_measure) in one call: the
 * grey decode of region (sharp_jpeg_decode, full-resolution image px, scale 1), Box Edges on box (sharp_measure_tiles with
 * the tile sizes tiles[0..n_tiles), box in region px) and the percentiles q of box clipped to the region
 * (sharp_u8_percentiles). The decoded grey stays with the frame (imc_frame_jpeg): a later call whose region lies inside it,
 * with an even offset (the library rounds its box region's origin down to an even pixel), decodes nothing (a re-rate on
 * another box). f may be NULL (a plain JPEG file: nothing is kept); f's JPEG must be the bytes given, which the caller
 * keeps the same for one frame. Every number equals the separate library calls'. */
typedef struct imc_jpeg_result {
    int32_t version; /* IMC_JPEG_READ_VERSION */
    int32_t rc; /* sharp_measure_tiles status (0 measured, IC_E_SMALL for a box under 32 px, ...) */
    int32_t decoded; /* 1 when this call decoded, 0 when it reused the frame's grey */
    int32_t n_q;
    float es_q75[8]; /* per tile size, NaN when the pass has no qualifying tile */
    double pct[16]; /* the percentiles, NaN for an empty clipped box */
    double ms_decode, ms_measure;
    int32_t reserved[8];
} imc_jpeg_result;
#define IMC_JPEG_READ_VERSION 1
/*   features: the sharp_features struct of sharp.h (features_size = sharp_struct_size(SHARP_STRUCT_FEATURES)). */
IMC_API ic_status imc_jpeg_read(imc_frame *f, const void *jpeg, size_t size, const ic_box *region, const ic_box *box,
                                float iso, const int32_t *tiles, int32_t n_tiles, const double *q, int32_t n_q,
                                void *features, size_t features_size, imc_jpeg_result *out);
/* The frame's decoded JPEG grey (one more reference for the caller) and its image rectangle; *out NULL when none. */
IMC_API ic_status imc_frame_jpeg(imc_frame *f, imc_buf **out, ic_box *rect);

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

/* ---------------------------------------------------------------------------------------------- rating
 * The coarse calls the runners use. imc_rate decodes and rates one frame on a box; imc_rerate rates it again on other
 * coordinates (a subject mask's bounding box in req->box) reusing what the frame kept, so an AF box -> subject mask
 * switch does not decode again when the new read lies inside the old one. Implemented: IMC_RATE_RAW, the RAW read
 * composite (imc_raw_read with the parameters of imc_set_raw_params; values named by imc_result_name). IMC_RATE_JPEG
 * and IMC_RATE_BLUR return IMC_E_UNSUPPORTED (the JPEG side stays in the caller). The mask bytes are not read yet: the
 * RAW read depends on the box only; the masked readings run on imc_frame_band.
 *
 * The result is a list of named doubles, not a struct: the cache row of a frame holds ~100 columns that grow with
 * the model, and a flat list with a name table adds a column without an ABI change. imc_result_count() and
 * imc_result_name(i) are fixed for a library build; a binding builds its dict from them once. NaN = no value. */
#define IMC_RATE_JPEG 1u /* the JPEG preview side (box edges, tone, blur) */
#define IMC_RATE_RAW 2u /* the RAW side (noise, features, RAW box edges, cutoff, edge width) */
#define IMC_RATE_BLUR 4u /* the blur meter on the JPEG crop */
#define IMC_RATE_WIDEN 8u /* RAW side: widen the read to the RAW Box shrink window (IMC_RAW_WIDEN) */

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

/* The parameters imc_rate and imc_rerate use (process-wide; until set, both return IC_E_ARG). */
IMC_API ic_status imc_set_raw_params(const imc_raw_params *p);
IMC_API int32_t imc_result_count(void);
IMC_API const char *imc_result_name(int32_t i);
IMC_API ic_status imc_rate(imc_frame *f, const imc_rate_request *req, double *values, int32_t n_values);
IMC_API ic_status imc_rerate(imc_frame *f, const imc_rate_request *req, double *values, int32_t n_values);

#ifdef __cplusplus
}
#endif
#endif
