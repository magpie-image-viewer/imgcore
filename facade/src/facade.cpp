// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
// imgcore facade: owned buffers, frames and the first coarse calls over crxfast and sharplib. See facade.h.
#include "imgcore/facade.h"

#include "crxfast/crxfast.h"
#include "imgcore/error.hpp"
#include "sharp/core.h"
#include "sharp/jpeg.h"
#include "sharp/measure.h"
#include "sharp/rawfeat.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>

struct imc_buf {
    std::atomic<int32_t> refs{1};
    ic_image img{};
    void *mem = nullptr;
};

struct imc_frame {
    crxfast_handle *h = nullptr;
    crxfast_info info{};
    bool owned = true;       /* imc_close closes h (false for imc_frame_adopt) */
    imc_buf *band = nullptr; /* the last decoded read (imc_raw_read), or NULL */
    ic_box band_rect{};      /* its sensor rectangle */
    imc_buf *jpeg = nullptr; /* the last decoded JPEG grey (imc_jpeg_read), or NULL */
    ic_box jpeg_rect{};      /* its image rectangle */
};

namespace {

// Maps a status of a linked library into the facade's slot: keeps the library's message.
ic_status lib_status(ic_status s, const char *msg)
{
    if (s != IC_OK) ic::set_error(msg);
    return s;
}

int32_t channels(int32_t layout) { return layout == IC_RGB8 ? 3 : 1; }

/* Python's floor division by 2 */
inline int32_t fdiv2(int32_t v) { return (v >= 0) ? v / 2 : -((-v + 1) / 2); }

/* a view of rows [y0, y1), columns [x0, x1) of a buffer (coordinates relative to the buffer) */
ic_image sub(const imc_buf *b, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    ic_image v = b->img;
    v.data = static_cast<uint16_t *>(b->img.data) + static_cast<ptrdiff_t>(y0) * b->img.stride + x0;
    v.width = x1 - x0;
    v.height = y1 - y0;
    return v;
}

/* the SHARP_CFA code of a mosaic whose top-left pixel is sensor (x, y): crxfast's cfa_layout is the code at (0, 0) */
inline int32_t cfa_at(int32_t layout, int32_t x, int32_t y) { return layout ^ ((y & 1) << 1) ^ (x & 1); }

inline double f32(double v) { return static_cast<double>(static_cast<float>(v)); }

double now_ms()
{ return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::mutex g_params_mu;
imc_raw_params g_params{};
bool g_params_set = false;

/* names of imc_rate's values (imc_result_name) */
const char *const RESULT_NAMES[] = {
    "why",     "win_x0",  "win_y0",         "win_x1",    "win_y1",   "ob_y0",    "ob_y1",   "band_y0",  "band_y1",
    "read_y0", "read_x1", "read_y1",        "band_x1",   "widened",  "ob_x0",    "ob_x1",   "ob_kind",  "ob_why",
    "ob_edge", "ob_skip", "black_measured", "black_r",   "black_g1", "black_g2", "black_b", "obv_r",    "obv_g1",
    "obv_g2",  "obv_b",   "nf_status",      "nf_tiles",  "nf_bins",  "nf_a",     "nf_a_se", "nf_resid", "nf_contam",
    "nf_b_g",  "nf_m_lo", "nf_m_hi",        "ms_decode", "ms_noise", "decoded"};
const int32_t N_RESULT = static_cast<int32_t>(sizeof RESULT_NAMES / sizeof RESULT_NAMES[0]);

void fill_values(const imc_raw_read_result &r, double *v)
{
    const double x[] = {double(r.why),
                        double(r.window[0]),
                        double(r.window[1]),
                        double(r.window[2]),
                        double(r.window[3]),
                        double(r.ob_rows[0]),
                        double(r.ob_rows[1]),
                        double(r.band[0]),
                        double(r.band[1]),
                        double(r.read[1]),
                        double(r.read[2]),
                        double(r.read[3]),
                        double(r.x1),
                        double(r.widened),
                        double(r.ob_cols[0]),
                        double(r.ob_cols[1]),
                        double(r.ob_kind),
                        double(r.ob_why),
                        double(r.ob_edge),
                        double(r.ob_skip),
                        double(r.black_measured),
                        r.black[0],
                        r.black[1],
                        r.black[2],
                        r.black[3],
                        r.obv[0],
                        r.obv[1],
                        r.obv[2],
                        r.obv[3],
                        double(r.nf_status),
                        double(r.nf_tiles),
                        double(r.nf_bins),
                        r.nf_a,
                        r.nf_a_se,
                        r.nf_resid,
                        r.nf_contam,
                        r.nf_b_g,
                        r.nf_m_lo,
                        r.nf_m_hi,
                        r.ms_decode,
                        r.ms_noise,
                        double(r.decoded)};
    static_assert(sizeof x / sizeof x[0] == sizeof RESULT_NAMES / sizeof RESULT_NAMES[0], "result names");
    std::memcpy(v, x, sizeof x);
}

} // namespace

extern "C" {

int32_t imc_abi_version(void) { return IMC_ABI_VERSION; }

const char *imc_version(void) { return IMC_VERSION_STRING; }

const char *imc_last_error(void) { return ic::last_error(); }

int32_t imc_crxfast_abi(void) { return crxfast_abi_version(); }

int32_t imc_sharp_abi(void) { return sharp_abi_version(); }

ic_status imc_check(void)
{
    return ic::api_guard([]() -> ic_status {
        if (crxfast_abi_version() != CRXFAST_ABI_VERSION) {
            ic::set_error("crxfast has another ABI version than this build expects");
            return IMC_E_LIBRARY;
        }
        if (sharp_abi_version() != SHARP_ABI_VERSION) {
            ic::set_error("sharp has another ABI version than this build expects");
            return IMC_E_LIBRARY;
        }
        const ic_status s = crxfast_check_cpu();
        return lib_status(s, crxfast_last_error());
    });
}

ic_status imc_buf_new(int32_t width, int32_t height, int32_t pixel, int32_t layout, imc_buf **out)
{
    if (out) *out = nullptr;
    return ic::api_guard([&]() -> ic_status {
        ic::require(out != nullptr, "imc_buf_new: out is NULL");
        ic::require(width > 0 && height > 0, "imc_buf_new: empty size");
        const size_t es = ic_pixel_size(static_cast<ic_pixel>(pixel));
        ic::require(es != 0, "imc_buf_new: unknown pixel type");
        ic::require(layout == IC_GREY || layout == IC_RGB8 || layout == IC_CFA_RGGB, "imc_buf_new: unknown layout");
        const size_t row = static_cast<size_t>(width) * static_cast<size_t>(channels(layout));
        const size_t bytes = row * static_cast<size_t>(height) * es;
        void *mem = std::calloc(1, bytes);
        if (!mem) throw std::bad_alloc();
        imc_buf *b = new (std::nothrow) imc_buf;
        if (!b) {
            std::free(mem);
            throw std::bad_alloc();
        }
        b->mem = mem;
        b->img.data = mem;
        b->img.width = width;
        b->img.height = height;
        b->img.stride = static_cast<ptrdiff_t>(row);
        b->img.pixel = pixel;
        b->img.layout = layout;
        *out = b;
        return IC_OK;
    });
}

void imc_buf_retain(imc_buf *b)
{
    if (b) b->refs.fetch_add(1, std::memory_order_relaxed);
}

void imc_buf_release(imc_buf *b)
{
    if (!b) return;
    if (b->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        std::free(b->mem);
        delete b;
    }
}

ic_status imc_buf_view(const imc_buf *b, ic_image *out)
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(b != nullptr && out != nullptr, "imc_buf_view: NULL argument");
        *out = b->img;
        return IC_OK;
    });
}

ic_status imc_open(const char *path, imc_frame **out)
{
    if (out) *out = nullptr;
    return ic::api_guard([&]() -> ic_status {
        ic::require(path != nullptr && out != nullptr, "imc_open: NULL argument");
        imc_frame *f = new (std::nothrow) imc_frame;
        if (!f) throw std::bad_alloc();
        ic_status s = crxfast_open(path, &f->h);
        if (s == IC_OK) s = crxfast_get_info(f->h, &f->info);
        if (s != IC_OK) {
            ic::set_error(crxfast_last_error());
            if (f->h) crxfast_close(f->h);
            delete f;
            return s;
        }
        *out = f;
        return IC_OK;
    });
}

void imc_close(imc_frame *f)
{
    if (!f) return;
    imc_buf_release(f->band);
    imc_buf_release(f->jpeg);
    if (f->h && f->owned) crxfast_close(f->h);
    delete f;
}

ic_status imc_frame_adopt(void *handle, imc_frame **out)
{
    if (out) *out = nullptr;
    return ic::api_guard([&]() -> ic_status {
        ic::require(handle != nullptr && out != nullptr, "imc_frame_adopt: NULL argument");
        imc_frame *f = new (std::nothrow) imc_frame;
        if (!f) throw std::bad_alloc();
        f->h = static_cast<crxfast_handle *>(handle);
        f->owned = false;
        const ic_status s = crxfast_get_info(f->h, &f->info);
        if (s != IC_OK) {
            ic::set_error(crxfast_last_error());
            delete f;
            return s;
        }
        *out = f;
        return IC_OK;
    });
}

void *imc_linked_symbol(int32_t which)
{
    switch (which) {
    case IMC_SYM_CRXFAST_OPEN: return reinterpret_cast<void *>(&crxfast_open);
    case IMC_SYM_SHARP_ABI: return reinterpret_cast<void *>(&sharp_abi_version);
    default: return nullptr;
    }
}

ic_status imc_frame_band(imc_frame *f, imc_buf **out, ic_box *rect)
{
    if (out) *out = nullptr;
    return ic::api_guard([&]() -> ic_status {
        ic::require(f != nullptr && out != nullptr, "imc_frame_band: NULL argument");
        if (f->band) {
            imc_buf_retain(f->band);
            *out = f->band;
            if (rect) *rect = f->band_rect;
        }
        return IC_OK;
    });
}

void imc_frame_drop_band(imc_frame *f)
{
    if (!f) return;
    imc_buf_release(f->band);
    f->band = nullptr;
    f->band_rect = ic_box{};
}

ic_status imc_frame_get_info(const imc_frame *f, imc_frame_info *out)
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(f != nullptr && out != nullptr, "imc_frame_get_info: NULL argument");
        const crxfast_info &i = f->info;
        imc_frame_info r{};
        r.raw_width = i.raw_width;
        r.raw_height = i.raw_height;
        r.cleft = i.cleft;
        r.ctop = i.ctop;
        r.cwidth = i.cwidth;
        r.cheight = i.cheight;
        r.left_margin = i.left_margin;
        r.top_margin = i.top_margin;
        r.nbits = i.nbits;
        r.cfa_layout = i.cfa_layout;
        r.iso = i.iso;
        std::memcpy(r.canon_black, i.canon_black, sizeof r.canon_black);
        r.canon_white = i.canon_white;
        std::memcpy(r.cam_mul, i.cam_mul, sizeof r.cam_mul);
        std::memcpy(r.rgb_cam, i.rgb_cam, sizeof r.rgb_cam);
        r.shutter = i.shutter;
        r.aperture = i.aperture;
        r.focal_len = i.focal_len;
        *out = r;
        return IC_OK;
    });
}

ic_status imc_decode(imc_frame *f, const ic_box *win, int32_t plane_mask, int32_t threads, int32_t guard, imc_buf **out)
{
    if (out) *out = nullptr;
    return ic::api_guard([&]() -> ic_status {
        ic::require(f != nullptr && win != nullptr && out != nullptr, "imc_decode: NULL argument");
        ic::require(win->x1 > win->x0 && win->y1 > win->y0, "imc_decode: empty window");
        imc_buf *b = nullptr;
        ic_status s = imc_buf_new(win->x1 - win->x0, win->y1 - win->y0, IC_U16, IC_CFA_RGGB, &b);
        if (s != IC_OK) return s;
        s = crxfast_decode_window(f->h, win, plane_mask, threads, guard, &b->img);
        if (s != IC_OK) {
            ic::set_error(crxfast_last_error());
            imc_buf_release(b);
            return s;
        }
        *out = b;
        return IC_OK;
    });
}

ic_status imc_frame_jpeg(imc_frame *f, imc_buf **out, ic_box *rect)
{
    if (out) *out = nullptr;
    return ic::api_guard([&]() -> ic_status {
        ic::require(f != nullptr && out != nullptr, "imc_frame_jpeg: NULL argument");
        if (f->jpeg) {
            imc_buf_retain(f->jpeg);
            *out = f->jpeg;
            if (rect) *rect = f->jpeg_rect;
        }
        return IC_OK;
    });
}

ic_status imc_jpeg_read(imc_frame *f, const void *jpeg, size_t size, const ic_box *region, const ic_box *box, float iso,
                        const int32_t *tiles, int32_t n_tiles, const double *q, int32_t n_q, void *features,
                        size_t features_size, imc_jpeg_result *out)
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(jpeg != nullptr && region != nullptr && box != nullptr && out != nullptr && features != nullptr,
                    "imc_jpeg_read: NULL argument");
        ic::require(features_size == static_cast<size_t>(sharp_struct_size(SHARP_STRUCT_FEATURES)),
                    "imc_jpeg_read: features_size is not sizeof(sharp_features)");
        ic::require(n_tiles >= 0 && n_tiles <= 8 && n_q >= 0 && n_q <= 16 && (n_q == 0 || q != nullptr),
                    "imc_jpeg_read: bad tiles or percentiles");
        ic::require(region->x1 > region->x0 && region->y1 > region->y0, "imc_jpeg_read: empty region");
        imc_jpeg_result r{};
        r.version = IMC_JPEG_READ_VERSION;
        r.n_q = n_q;
        for (float &v : r.es_q75) v = NAN;
        for (double &v : r.pct) v = NAN;
        const double t0 = now_ms();
        /* the grey of region: the frame's kept decode when it covers region at an even offset, else one decode */
        imc_buf *buf = nullptr;
        ic_box at{0, 0, 0, 0}; /* region in the buffer's pixels */
        const ic_box &k = f ? f->jpeg_rect : at;
        if (f && f->jpeg && k.x0 <= region->x0 && k.y0 <= region->y0 && k.x1 >= region->x1 && k.y1 >= region->y1 &&
            ((region->x0 - k.x0) % 2) == 0 && ((region->y0 - k.y0) % 2) == 0) {
            buf = f->jpeg;
            imc_buf_retain(buf);
            at = ic_box{region->x0 - k.x0, region->y0 - k.y0, region->x1 - k.x0, region->y1 - k.y0};
        } else {
            ic_status s = imc_buf_new(region->x1 - region->x0, region->y1 - region->y0, IC_U8, IC_GREY, &buf);
            if (s != IC_OK) return s;
            s = sharp_jpeg_decode(jpeg, size, region, 1, &buf->img);
            if (s != IC_OK) {
                ic::set_error(sharp_last_error());
                imc_buf_release(buf);
                return s;
            }
            if (f) {
                imc_buf_release(f->jpeg);
                f->jpeg = buf;
                f->jpeg_rect = *region;
                imc_buf_retain(buf);
            }
            at = ic_box{0, 0, region->x1 - region->x0, region->y1 - region->y0};
            r.decoded = 1;
        }
        struct Release {
            imc_buf *b;
            ~Release() { imc_buf_release(b); }
        } hold{buf};
        ic_image v = buf->img;
        v.data = static_cast<uint8_t *>(buf->img.data) + static_cast<ptrdiff_t>(at.y0) * buf->img.stride + at.x0;
        v.width = at.x1 - at.x0;
        v.height = at.y1 - at.y0;
        const double t1 = now_ms();
        r.ms_decode = t1 - t0;
        r.rc = sharp_measure_tiles(&v, box, iso, tiles, n_tiles, static_cast<sharp_features *>(features), r.es_q75);
        if (n_q > 0) {
            const ic_status s = sharp_u8_percentiles(&v, box, q, n_q, r.pct);
            if (s != IC_OK) return lib_status(s, sharp_last_error());
        }
        r.ms_measure = now_ms() - t1;
        *out = r;
        return IC_OK;
    });
}

ic_status imc_ob_variance(const imc_buf *buf, const ic_box *strip, int32_t cfa, double var[4])
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(buf != nullptr && strip != nullptr && var != nullptr, "imc_ob_variance: NULL argument");
        ic::require(strip->x0 >= 0 && strip->y0 >= 0 && strip->x1 <= buf->img.width && strip->y1 <= buf->img.height &&
                        strip->x1 > strip->x0 && strip->y1 > strip->y0,
                    "imc_ob_variance: strip outside the buffer");
        ic_image v = buf->img;
        v.data = static_cast<uint16_t *>(buf->img.data) + strip->y0 * buf->img.stride + strip->x0;
        v.width = strip->x1 - strip->x0;
        v.height = strip->y1 - strip->y0;
        const ic_status s = sharp_raw_ob_variance(&v, cfa, var);
        return lib_status(s, sharp_last_error());
    });
}

ic_status imc_measure_tiles(const imc_buf *grey, const ic_box *box, float iso, const int32_t *tiles, int32_t n_tiles,
                            void *features, size_t features_size, float *es_q75)
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(grey != nullptr && box != nullptr && features != nullptr, "imc_measure_tiles: NULL argument");
        ic::require(features_size == static_cast<size_t>(sharp_struct_size(SHARP_STRUCT_FEATURES)),
                    "imc_measure_tiles: features_size is not sizeof(sharp_features)");
        const ic_status s =
            sharp_measure_tiles(&grey->img, box, iso, tiles, n_tiles, static_cast<sharp_features *>(features), es_q75);
        return lib_status(s, sharp_last_error());
    });
}


ic_status imc_raw_read(imc_frame *f, const imc_raw_params *p, const ic_box *box, uint32_t flags, int32_t threads,
                       imc_raw_read_result *out)
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(f != nullptr && p != nullptr && box != nullptr && out != nullptr, "imc_raw_read: NULL argument");
        ic::require(p->version == IMC_RAW_PARAMS_VERSION, "imc_raw_read: unknown params version");
        const double t0 = now_ms();
        const crxfast_info &I = f->info;
        imc_raw_read_result r{};
        r.version = IMC_RAW_READ_VERSION;
        r.nf_status = -1;
        r.ob_edge = -1;
        for (int k = 0; k < 4; k++) r.black[k] = r.ob_black[k] = r.obv[k] = NAN;
        r.nf_a = r.nf_a_se = r.nf_resid = r.nf_contam = r.nf_b_g = r.nf_m_lo = r.nf_m_hi = r.nf_ms = NAN;
        const int32_t W = I.raw_width, H = I.raw_height, cl = I.cleft, ct = I.ctop, cw = I.cwidth, ch = I.cheight;
        const int32_t x0 = box->x0, y0 = box->y0, x1 = box->x1, y1 = box->y1;
        const int32_t M = p->margin, R = p->ob_row_pad;
        /* rawfeat.box_window */
        const int32_t cy0 = std::max(0, (y0 - M - R + ct) & ~1), cy1 = std::min(H, (y1 + M + R + ct + 1) & ~1);
        const int32_t cx0 = std::max(0, (x0 - M - R + cl) & ~1), cx1 = std::min(W, (x1 + M + R + cl + 1) & ~1);
        int32_t sx0 = std::max(cx0, (x0 - M + cl) & ~1), sy0 = std::max(cy0, (y0 - M + ct) & ~1);
        const int32_t sx1 = std::min(cx1, (x1 + M + cl + 1) & ~1), sy1 = std::min(cy1, (y1 + M + ct + 1) & ~1);
        int32_t oy0 = cy0;
        const int32_t oy1 = cy1;
        auto finish = [&](int32_t why) {
            r.why = why;
            r.window[0] = sx0, r.window[1] = sy0, r.window[2] = sx1, r.window[3] = sy1;
            r.ob_rows[0] = oy0, r.ob_rows[1] = oy1;
            *out = r;
            return IC_OK;
        };
        if (sx1 - sx0 < 2 || sy1 - sy0 < 2) return finish(IMC_RAW_OUTSIDE);
        const int32_t tm = I.top_margin, lm = I.left_margin;
        const int32_t ymin = (tm + p->band_top + 1) & ~1;
        oy0 = std::max(oy0, ymin), sy0 = std::max(sy0, ymin);
        if (sx1 - sx0 < 2 || sy1 - sy0 < 2) return finish(IMC_RAW_OUTSIDE);
        /* rawfeat.band_rows */
        const int32_t need = p->band_rows + p->band_lead;
        const int32_t by0 = std::max(ymin, std::min(oy0, oy1 - need)) & ~1;
        const int32_t by1 = std::max(oy1, std::min(by0 + need, H)) & ~1;
        const int32_t X1 = (std::max(sx1, lm + p->ob_scan_past + 1) + 1) & ~1;
        int32_t ey0 = by0, eX1 = X1, ey1 = by1;
        if (flags & IMC_RAW_WIDEN) { /* rawgate.box_region + rawcrop.shrink_box */
            const int32_t ib0 = std::max(0, x0), ib1 = std::max(0, y0), ib2 = std::min(cw, x1), ib3 = std::min(ch, y1);
            if (ib2 - ib0 >= p->rb_min && ib3 - ib1 >= p->rb_min) {
                const int32_t rb = p->rb_margin;
                const int32_t d1 =
                    std::max(0, ib1 - rb) & ~1; /* the column origin does not move the read: it starts at 0 */
                const int32_t d2 = std::min(cw, ib2 + rb), d3 = std::min(ch, ib3 + rb);
                const int32_t m = p->pad + p->shrink_margin;
                const int32_t bx1 = std::min(W & ~1, (d2 + cl + m + 1) & ~1);
                const int32_t bby0 = std::max(0, d1 + ct - m) & ~3, bby1 = std::min(H & ~1, (d3 + ct + m + 1) & ~1);
                ey0 = std::min(by0, bby0) & ~3, eX1 = std::max(X1, bx1), ey1 = std::max(by1, bby1);
            }
        }
        r.band[0] = by0, r.band[1] = by1, r.x1 = X1;
        r.read[0] = 0, r.read[1] = ey0, r.read[2] = eX1, r.read[3] = ey1;
        r.widened = (ey0 != by0 || eX1 != X1 || ey1 != by1) ? 1 : 0;
        ic::require(ey0 >= 0 && ey1 <= H && eX1 <= W && ey1 > ey0 && eX1 > 0,
                    "imc_raw_read: the read lies outside the sensor");
        /* one decode, or the frame's read when it covers this one */
        const ic_box want{0, ey0, eX1, ey1};
        const ic_box &have = f->band_rect;
        imc_buf *buf = nullptr;
        if (f->band && have.x0 <= 0 && have.y0 <= ey0 && have.x1 >= eX1 && have.y1 >= ey1) {
            buf = f->band;
            imc_buf_retain(buf);
        } else {
            imc_frame_drop_band(f);
            ic_status s = imc_buf_new(eX1, ey1 - ey0, IC_U16, IC_CFA_RGGB, &buf);
            if (s != IC_OK) return s;
            s = crxfast_decode_window(f->h, &want, 15, threads, 0, &buf->img);
            if (s != IC_OK) {
                ic::set_error(crxfast_last_error());
                imc_buf_release(buf);
                return s;
            }
            f->band = buf;
            f->band_rect = want;
            imc_buf_retain(buf); /* the frame's reference; buf keeps ours */
            r.decoded = 1;
        }
        struct Release {
            imc_buf *b;
            ~Release() { imc_buf_release(b); }
        } hold{buf};
        const int32_t ry = f->band_rect.y0; /* the buffer starts at sensor column 0, row band_rect.y0 */
        /* the Dark Strip on the band rows, columns [0, X1) (rawfeat_cpp.measure_rows) */
        const int32_t layout = I.cfa_layout;
        sharp_ob_measure om{};
        bool ob_ok = false;
        if (lm <= 0) {
            r.ob_kind = SHARP_OB_KIND_UNMEASURABLE, r.ob_why = 6; /* the file has no left margin to measure */
        } else {
            const ic_image band = sub(buf, 0, by0 - ry, X1, by1 - ry);
            sharp_ob_params op{};
            op.inset0 = p->ob_inset[0], op.inset1 = p->ob_inset[1], op.min_w = p->ob_min_w, op.guard = p->ob_guard;
            op.scan_past = p->ob_scan_past, op.ref0 = p->ob_ref[0], op.ref1 = p->ob_ref[1];
            op.black_min_w = p->ob_black_min_w, op.block = p->ob_block, op.band_min = p->ob_band_min;
            op.settle_k = p->ob_settle_k, op.step_min = p->ob_step_min;
            if (sharp_raw_ob_measure(&band, cfa_at(layout, 0, by0), lm, &op, &om) == IC_OK) {
                ob_ok = true;
                r.ob_kind = om.kind, r.ob_why = om.why, r.ob_edge = om.edge, r.ob_skip = om.skip;
                r.ob_has_black = om.has_black, r.ob_black_cols[0] = om.black_cols[0],
                r.ob_black_cols[1] = om.black_cols[1];
            } else {
                r.ob_kind = SHARP_OB_KIND_UNMEASURABLE, r.ob_why = 7; /* the margin could not be measured */
            }
        }
        /* rawfeat._digest: the measured black (float32, as Magpie stores it) or the tags; the strip or ob_cols(lm) */
        bool have_strip = false;
        if (ob_ok && om.has_black) {
            r.black_measured = 1;
            for (int k = 0; k < 4; k++) r.ob_black[k] = om.black[k], r.black[k] = f32(om.black[k]);
            if (om.has_cols) have_strip = true, r.ob_cols[0] = om.cols[0], r.ob_cols[1] = om.cols[1];
        } else {
            const int32_t *t = I.canon_black; /* R, G(red rows), B, G(blue rows) */
            r.black[0] = f32(t[0]), r.black[1] = f32(t[1]), r.black[2] = f32(t[3]), r.black[3] = f32(t[2]);
            if (r.ob_kind != SHARP_OB_KIND_NARROW) {
                const int32_t o0 = p->ob_inset[0], o1 = (lm - p->ob_inset[1]) & ~1;
                if (o1 - o0 >= p->ob_min_w) have_strip = true, r.ob_cols[0] = o0, r.ob_cols[1] = o1;
            }
        }
        const double t1 = now_ms();
        r.ms_decode = t1 - t0;
        if (!have_strip) return finish(IMC_RAW_NO_STRIP);
        /* read-noise variances of the strip on the window's rows (+ pad) */
        const ic_image strip = sub(buf, r.ob_cols[0], oy0 - ry, r.ob_cols[1], oy1 - ry);
        ic_status s = sharp_raw_ob_variance(&strip, cfa_at(layout, r.ob_cols[0], oy0), r.obv);
        if (s != IC_OK) return lib_status(s, sharp_last_error());
        /* Frame Noise on the band's lit columns, the window plus exclude_px left out */
        const int32_t xa = (lm + 2) & ~1, e = p->exclude_px;
        const ic_image nb = sub(buf, xa, by0 - ry, X1, by1 - ry);
        r.band_cfa = cfa_at(layout, xa, by0);
        const int32_t ex[4] = {fdiv2(sx0 - e - xa), fdiv2(sy0 - e - by0), fdiv2(sx1 + e - xa), fdiv2(sy1 + e - by0)};
        sharp_noise_frame nf{};
        s = sharp_raw_noise_frame(&nb, r.band_cfa, r.black, static_cast<double>(I.maximum), r.obv, ex, &nf);
        if (s != IC_OK && s != IC_E_SMALL) return lib_status(s, sharp_last_error());
        r.nf_status = nf.status, r.nf_tiles = nf.n_tiles, r.nf_bins = nf.n_bins;
        r.nf_a = nf.a, r.nf_a_se = nf.a_se, r.nf_resid = nf.resid, r.nf_contam = nf.contam, r.nf_b_g = nf.b_g;
        r.nf_m_lo = nf.m_lo, r.nf_m_hi = nf.m_hi, r.nf_ms = nf.total_ms;
        r.ms_noise = now_ms() - t1;
        return finish(IMC_RAW_OK);
    });
}

ic_status imc_set_raw_params(const imc_raw_params *p)
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(p != nullptr && p->version == IMC_RAW_PARAMS_VERSION, "imc_set_raw_params: bad params");
        std::lock_guard<std::mutex> g(g_params_mu);
        g_params = *p;
        g_params_set = true;
        return IC_OK;
    });
}

int32_t imc_result_count(void) { return N_RESULT; }

const char *imc_result_name(int32_t i) { return (i >= 0 && i < N_RESULT) ? RESULT_NAMES[i] : nullptr; }

namespace {
ic_status rate(imc_frame *f, const imc_rate_request *req, double *values, int32_t n_values, bool keep)
{
    return ic::api_guard([&]() -> ic_status {
        ic::require(f != nullptr && req != nullptr && values != nullptr, "imc_rate: NULL argument");
        ic::require(req->version == IMC_RATE_REQUEST_VERSION, "imc_rate: unknown request version");
        ic::require(n_values >= N_RESULT, "imc_rate: values holds fewer than imc_result_count() doubles");
        if (req->flags & (IMC_RATE_JPEG | IMC_RATE_BLUR)) {
            ic::set_error("imc_rate: the JPEG side and the blur meter are not in the facade yet");
            return IMC_E_UNSUPPORTED;
        }
        imc_raw_params p;
        {
            std::lock_guard<std::mutex> g(g_params_mu);
            ic::require(g_params_set, "imc_rate: imc_set_raw_params was not called");
            p = g_params;
        }
        if (!keep) imc_frame_drop_band(f);
        imc_raw_read_result r{};
        const uint32_t fl = (req->flags & IMC_RATE_WIDEN) ? IMC_RAW_WIDEN : 0u;
        const ic_status s = imc_raw_read(f, &p, &req->box, fl, req->threads, &r);
        if (s != IC_OK) return s;
        fill_values(r, values);
        return IC_OK;
    });
}
} // namespace

ic_status imc_rate(imc_frame *f, const imc_rate_request *req, double *values, int32_t n_values)
{ return rate(f, req, values, n_values, false); }

ic_status imc_rerate(imc_frame *f, const imc_rate_request *req, double *values, int32_t n_values)
{ return rate(f, req, values, n_values, true); }

} // extern "C"
