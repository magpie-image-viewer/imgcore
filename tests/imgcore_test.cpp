// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
#include "imgcore/imgcore.hpp"
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                                    \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

static void test_guard()
{
    CHECK(ic::api_guard([] { return IC_OK; }) == IC_OK);
    CHECK(std::strcmp(ic::last_error(), "") == 0);
    CHECK(ic::api_guard([]() -> ic_status { throw ic::error(IC_E_ARG, "box is empty"); }) == IC_E_ARG);
    CHECK(std::strcmp(ic::last_error(), "box is empty") == 0);
    CHECK(ic::api_guard([]() -> ic_status { throw std::bad_alloc(); }) == IC_E_NOMEM);
    CHECK(ic::api_guard([]() -> ic_status { throw std::runtime_error("x"); }) == IC_E_INTERNAL);
    CHECK(ic::api_guard([]() -> ic_status { throw 3; }) == IC_E_INTERNAL);
    // the message is per thread
    ic::set_error("main");
    std::thread([] { CHECK(std::strcmp(ic::last_error(), "") == 0); }).join();
    CHECK(std::strcmp(ic::last_error(), "main") == 0);
}

static void test_box()
{
    ic::Box b{2, 3, 10, 7};
    CHECK(b.width() == 8 && b.height() == 4 && !b.empty());
    CHECK(b.clip(5, 5).x1 == 5 && b.clip(5, 5).y1 == 5);
    CHECK((ic::Box{4, 4, 4, 9}).empty());
    CHECK(b.intersect(ic::Box{0, 0, 3, 4}).width() == 1);
    ic_box c = b;
    CHECK(c.x0 == 2 && c.y1 == 7);
}

static void test_view()
{
    std::vector<float> px(6 * 4);
    for (size_t i = 0; i < px.size(); i++) px[i] = (float)i;
    ic_image im{px.data(), 5, 4, 6, IC_F32, IC_GREY}; // stride 6 > width 5
    auto v = ic::ImageView<const float>::from(&im, IC_GREY);
    CHECK(v.at(1, 2) == 13.f);
    auto c = v.crop(ic::Box{1, 1, 3, 3});
    CHECK(c.width == 2 && c.height == 2 && c.at(0, 0) == 7.f);
    ic_image bad = im;
    bad.pixel = IC_U8;
    bool threw = false;
    try {
        ic::ImageView<const float>::from(&bad, IC_GREY);
    } catch (const ic::error &e) {
        threw = e.status() == IC_E_ARG;
    }
    CHECK(threw);
    // negative stride: a bottom-up view of the same rows
    ic_image up{px.data() + 3 * 6, 5, 4, -6, IC_F32, IC_GREY};
    CHECK(ic::ImageView<const float>::from(&up, IC_GREY).at(0, 0) == 18.f);
}

int main()
{
    test_guard();
    test_box();
    test_view();
    std::printf(failures ? "imgcore_test: %d failures\n" : "imgcore_test: ok\n", failures);
    return failures ? 1 : 0;
}
