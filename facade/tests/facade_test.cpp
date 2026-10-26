// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
// Facade checks. imc_decode and the measurement wrappers must give exactly what the libraries give called directly.
// The CR3 checks run on the file named by IMC_TEST_CR3 (skipped, not failed, when it is unset).
#include "crxfast/crxfast.h"
#include "imgcore/facade.h"
#include "sharp/core.h"
#include "sharp/measure.h"
#include "sharp/rawfeat.h"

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
    CHECK(imc_result_count() == 0);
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

static void test_stubs()
{
    imc_rate_request rq{};
    CHECK(imc_rate(nullptr, &rq, nullptr, 0) == IMC_E_UNSUPPORTED);
    CHECK(imc_rerate(nullptr, &rq, nullptr, 0) == IMC_E_UNSUPPORTED);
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
    test_stubs();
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
