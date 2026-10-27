// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
// Facade checks. imc_decode and the measurement wrappers must give exactly what the libraries give called directly.
// The CR3 checks run on the file named by IMC_TEST_CR3 (skipped, not failed, when it is unset).
#include "crxfast/crxfast.h"
#include "imgcore/facade.h"
#include "sharp/core.h"
#include "sharp/measure.h"
#include "sharp/rawfeat.h"
#include "sharp/cr3.h"
#include "sharp/jpeg.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static int fails = 0;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                           \
            ++fails;                                                                                                   \
        }                                                                                                              \
    } while (0)

static void test_library()
{
    CHECK(imc_abi_version() == IMC_ABI_VERSION);
    CHECK(imc_crxfast_abi() == CRXFAST_ABI_VERSION);
    CHECK(imc_sharp_abi() == SHARP_ABI_VERSION);
    CHECK(imc_check() == IC_OK);
}

static void test_buf()
{
    imc_buf *b = nullptr;
    CHECK(imc_buf_new(7, 5, IC_U16, IC_CFA_RGGB, &b) == IC_OK && b);
    ic_image v{};
    CHECK(imc_buf_view(b, &v) == IC_OK);
    CHECK(v.width == 7 && v.height == 5 && v.stride == 7 && v.pixel == IC_U16);
    const uint16_t *p = static_cast<const uint16_t *>(v.data);
    bool zero = true;
    for (int i = 0; i < 35; ++i) zero = zero && p[i] == 0;
    CHECK(zero);
    imc_buf_retain(b);
    imc_buf_release(b);
    imc_buf_release(b);
    imc_buf *bad = reinterpret_cast<imc_buf *>(1);
    CHECK(imc_buf_new(0, 5, IC_U8, IC_GREY, &bad) == IC_E_ARG && bad == nullptr);
    CHECK(std::strlen(imc_last_error()) > 0);
    CHECK(imc_buf_new(4, 4, IC_RGB8 + 77, IC_GREY, &bad) == IC_E_ARG);
    imc_frame *f = reinterpret_cast<imc_frame *>(1);
    CHECK(imc_open("/nonexistent.cr3", &f) != IC_OK && f == nullptr);
}

/* Magpie's constants (rawfeat, rawgate, rawcrop, framenoise) as of 2026-10-26 */
static imc_raw_params magpie_params()
{
    imc_raw_params p{};
    p.version = IMC_RAW_PARAMS_VERSION;
    p.margin = 16, p.ob_row_pad = 16, p.band_top = 16, p.band_rows = 512, p.band_lead = 128;
    p.rb_margin = 32, p.rb_min = 32, p.pad = 2, p.shrink_margin = 16, p.exclude_px = 64;
    p.ob_inset[0] = 8, p.ob_inset[1] = 10, p.ob_min_w = 46, p.ob_guard = 8, p.ob_scan_past = 8;
    p.ob_ref[0] = 64, p.ob_ref[1] = 40, p.ob_black_min_w = 32, p.ob_block = 16, p.ob_band_min = 128;
    p.ob_settle_k = 4.0, p.ob_step_min = 6.0;
    return p;
}

static void test_args()
{
    imc_rate_request rq{};
    rq.version = IMC_RATE_REQUEST_VERSION;
    double v[64];
    CHECK(imc_rate(nullptr, &rq, v, 64) == IC_E_ARG);
    CHECK(imc_result_count() > 0 && imc_result_name(0) && !imc_result_name(imc_result_count()));
    CHECK(imc_linked_symbol(IMC_SYM_CRXFAST_OPEN) == reinterpret_cast<void *>(&crxfast_open));
    imc_raw_params p = magpie_params();
    CHECK(imc_set_raw_params(&p) == IC_OK);
}

static void test_cr3(const char *path)
{
    imc_frame *f = nullptr;
    CHECK(imc_open(path, &f) == IC_OK && f);
    if (!f) return;
    imc_frame_info fi{};
    CHECK(imc_frame_get_info(f, &fi) == IC_OK);

    crxfast_handle *h = nullptr;
    CHECK(crxfast_open(path, &h) == IC_OK);
    crxfast_info ci{};
    CHECK(crxfast_get_info(h, &ci) == IC_OK);
    CHECK(fi.raw_width == ci.raw_width && fi.raw_height == ci.raw_height && fi.nbits == ci.nbits);
    CHECK(fi.iso == ci.iso && fi.canon_white == ci.canon_white);
    CHECK(std::memcmp(fi.canon_black, ci.canon_black, sizeof fi.canon_black) == 0);

    ic_box win{ci.left_margin + 64, ci.top_margin + 96, ci.left_margin + 64 + 640, ci.top_margin + 96 + 480};
    imc_buf *b = nullptr;
    CHECK(imc_decode(f, &win, 15, 1, 0, &b) == IC_OK && b);
    std::vector<uint16_t> ref(static_cast<size_t>(640) * 480);
    ic_image out{ref.data(), 640, 480, 640, IC_U16, IC_CFA_RGGB};
    CHECK(crxfast_decode_window(h, &win, 15, 1, 0, &out) == IC_OK);
    ic_image v{};
    CHECK(imc_buf_view(b, &v) == IC_OK);
    CHECK(v.width == 640 && v.height == 480);
    CHECK(std::memcmp(v.data, ref.data(), ref.size() * 2) == 0);

    // dark strip: the 32 left columns of the margin, 128 rows
    imc_buf *ob = nullptr;
    ic_box ow{0, ci.top_margin + 8, 32, ci.top_margin + 8 + 128};
    CHECK(imc_decode(f, &ow, 15, 1, 0, &ob) == IC_OK && ob);
    double va[4], vb[4];
    ic_box all{0, 0, 32, 128};
    CHECK(imc_ob_variance(ob, &all, SHARP_CFA_RGGB, va) == IC_OK);
    ic_image ov{};
    CHECK(imc_buf_view(ob, &ov) == IC_OK);
    CHECK(sharp_raw_ob_variance(&ov, SHARP_CFA_RGGB, vb) == IC_OK);
    CHECK(std::memcmp(va, vb, sizeof va) == 0);

    // tiles on a grey buffer made from the decoded window (pixel values reduced to u8)
    imc_buf *g = nullptr;
    CHECK(imc_buf_new(640, 480, IC_U8, IC_GREY, &g) == IC_OK && g);
    ic_image gv{};
    CHECK(imc_buf_view(g, &gv) == IC_OK);
    uint8_t *gp = static_cast<uint8_t *>(gv.data);
    for (size_t i = 0; i < ref.size(); ++i) gp[i] = static_cast<uint8_t>(ref[i] >> 6);
    const int32_t tiles[2] = {120, 240};
    ic_box gb{100, 100, 500, 400};
    std::vector<unsigned char> fa(sharp_struct_size(SHARP_STRUCT_FEATURES)), fb(fa.size());
    float ea[2], eb[2];
    CHECK(imc_measure_tiles(g, &gb, 400.0f, tiles, 2, fa.data(), fa.size(), ea) == IC_OK);
    CHECK(sharp_measure_tiles(&gv, &gb, 400.0f, tiles, 2, reinterpret_cast<sharp_features *>(fb.data()), eb) == IC_OK);
    reinterpret_cast<sharp_features *>(fa.data())->ms = 0; // wall time, differs between runs
    reinterpret_cast<sharp_features *>(fb.data())->ms = 0;
    CHECK(std::memcmp(fa.data(), fb.data(), fa.size()) == 0);
    CHECK(std::memcmp(ea, eb, sizeof ea) == 0 || (std::isnan(ea[0]) && std::isnan(eb[0])));
    CHECK(imc_measure_tiles(g, &gb, 400.0f, tiles, 2, fa.data(), fa.size() - 1, ea) == IC_E_ARG);

    // the RAW read composite: a box in the image centre, then a box inside it (no decode), the same numbers as fresh
    imc_raw_params p = magpie_params();
    ic_box bx{ci.cwidth / 2 - 200, ci.cheight / 2 - 150, ci.cwidth / 2 + 200, ci.cheight / 2 + 150};
    ic_box in{bx.x0 + 100, bx.y0 + 75, bx.x1 - 100, bx.y1}; /* same bottom row: the band above it stays inside */
    imc_raw_read_result r1{}, r2{}, r3{};
    CHECK(imc_raw_read(f, &p, &bx, IMC_RAW_WIDEN, 1, &r1) == IC_OK && r1.decoded == 1 && r1.why == IMC_RAW_OK);
    CHECK(r1.window[0] < r1.window[2] && r1.nf_status >= 0 && r1.obv[1] > 0);
    CHECK(imc_raw_read(f, &p, &in, IMC_RAW_WIDEN, 1, &r2) == IC_OK && r2.decoded == 0);
    imc_frame_drop_band(f);
    CHECK(imc_raw_read(f, &p, &in, IMC_RAW_WIDEN, 1, &r3) == IC_OK && r3.decoded == 1);
    r2.ms_decode = r3.ms_decode = r2.ms_noise = r3.ms_noise = r2.nf_ms = r3.nf_ms = 0;
    r2.decoded = r3.decoded = 0;
    CHECK(std::memcmp(&r2, &r3, sizeof r2) == 0 || (std::isnan(r2.nf_a) && std::isnan(r3.nf_a)));
    imc_buf *kept = nullptr;
    ic_box kr{};
    CHECK(imc_frame_band(f, &kept, &kr) == IC_OK && kept && kr.y0 == r3.read[1]);
    imc_buf_release(kept);
    ic_box far{-5000, -5000, -4000, -4000};
    CHECK(imc_raw_read(f, &p, &far, 0, 1, &r1) == IC_OK && r1.why == IMC_RAW_OUTSIDE);
    imc_frame *ad = nullptr;
    CHECK(imc_frame_adopt(h, &ad) == IC_OK && ad);
    CHECK(imc_raw_read(ad, &p, &in, IMC_RAW_WIDEN, 1, &r1) == IC_OK && r1.decoded == 1 && r1.why == IMC_RAW_OK);
    imc_close(ad); /* does not close h */
    CHECK(crxfast_get_info(h, &ci) == IC_OK);

    // the JPEG composite: decode + Box Edges + percentiles equal the separate calls; a box inside the kept grey decodes nothing
    sharp_blob *jb = nullptr;
    CHECK(sharp_cr3_jpeg(path, &jb) == IC_OK && jb);
    if (jb) {
        const ic_box rg{1000, 800, 1800, 1400}, jbx{200, 150, 600, 450};
        const double qs[3] = {1, 50, 99};
        std::vector<unsigned char> j1(sharp_struct_size(SHARP_STRUCT_FEATURES)), j2(j1.size()), j3(j1.size());
        imc_jpeg_result jr{}, jr2{};
        CHECK(imc_jpeg_read(f, jb->data, jb->size, &rg, &jbx, 400.0f, tiles, 2, qs, 3, j1.data(), j1.size(), &jr) ==
                  IC_OK &&
              jr.decoded == 1);
        std::vector<uint8_t> grey(800 * 600);
        ic_image gi{grey.data(), 800, 600, 800, IC_U8, IC_GREY};
        CHECK(sharp_jpeg_decode(jb->data, jb->size, &rg, 1, &gi) == IC_OK);
        float q2[2];
        double p2[3];
        CHECK(sharp_measure_tiles(&gi, &jbx, 400.0f, tiles, 2, reinterpret_cast<sharp_features *>(j2.data()), q2) ==
              jr.rc);
        CHECK(sharp_u8_percentiles(&gi, &jbx, qs, 3, p2) == IC_OK);
        reinterpret_cast<sharp_features *>(j1.data())->ms = 0;
        reinterpret_cast<sharp_features *>(j2.data())->ms = 0;
        CHECK(std::memcmp(j1.data(), j2.data(), j1.size()) == 0);
        CHECK(std::memcmp(p2, jr.pct, sizeof p2) == 0);
        const ic_box inner{1100, 900, 1700, 1300}, ibx{100, 50, 500, 350};
        CHECK(imc_jpeg_read(f, jb->data, jb->size, &inner, &ibx, 400.0f, tiles, 2, qs, 3, j3.data(), j3.size(), &jr2) ==
                  IC_OK &&
              jr2.decoded == 0);
        imc_buf *kj = nullptr;
        ic_box kr2{};
        CHECK(imc_frame_jpeg(f, &kj, &kr2) == IC_OK && kj && kr2.x0 == rg.x0);
        imc_buf_release(kj);
        sharp_free_blob(jb);
    }

    imc_buf_release(g);
    imc_buf_release(ob);
    imc_buf_release(b);
    crxfast_close(h);
    imc_close(f);
}

int main()
{
    test_library();
    test_buf();
    test_args();
    const char *cr3 = std::getenv("IMC_TEST_CR3");
    if (cr3 && *cr3) test_cr3(cr3);
    else std::printf("IMC_TEST_CR3 unset: CR3 checks skipped\n");
    if (fails) {
        std::fprintf(stderr, "%d check(s) failed\n", fails);
        return 1;
    }
    std::printf("facade_test OK\n");
    return 0;
}
