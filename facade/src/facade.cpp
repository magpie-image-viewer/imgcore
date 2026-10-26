// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
// imgcore facade: owned buffers, frames and the first coarse calls over crxfast and sharplib. See facade.h.
#include "imgcore/facade.h"

#include "crxfast/crxfast.h"
#include "imgcore/error.hpp"
#include "sharp/core.h"
#include "sharp/measure.h"
#include "sharp/rawfeat.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>

struct imc_buf {
    std::atomic<int32_t> refs{1};
    ic_image img{};
    void *mem = nullptr;
};

struct imc_frame {
    crxfast_handle *h = nullptr;
    crxfast_info info{};
};

namespace {

// Maps a status of a linked library into the facade's slot: keeps the library's message.
ic_status lib_status(ic_status s, const char *msg)
{
    if (s != IC_OK) ic::set_error(msg);
    return s;
}

int32_t channels(int32_t layout) { return layout == IC_RGB8 ? 3 : 1; }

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
    if (f->h) crxfast_close(f->h);
    delete f;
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

int32_t imc_result_count(void) { return 0; }

const char *imc_result_name(int32_t) { return nullptr; }

ic_status imc_rate(imc_frame *, const imc_rate_request *, double *, int32_t)
{
    ic::set_error("imc_rate: not implemented yet (planned, see facade.h)");
    return IMC_E_UNSUPPORTED;
}

ic_status imc_rerate(imc_frame *, const imc_rate_request *, double *, int32_t)
{
    ic::set_error("imc_rerate: not implemented yet (planned, see facade.h)");
    return IMC_E_UNSUPPORTED;
}

} // extern "C"
