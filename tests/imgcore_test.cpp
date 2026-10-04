// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
#include "imgcore/imgcore.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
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

static_assert(sizeof(ic_box) == 16, "ic_box is four int32");
#if INTPTR_MAX == INT64_MAX
static_assert(sizeof(ic_image) == 32, "ic_image layout");
static_assert(offsetof(ic_image, data) == 0 && offsetof(ic_image, width) == 8 && offsetof(ic_image, height) == 12 &&
                  offsetof(ic_image, stride) == 16 && offsetof(ic_image, pixel) == 24 &&
                  offsetof(ic_image, layout) == 28,
              "ic_image field offsets");
#endif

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

static void test_pool()
{
    CHECK(ic::resolve_threads(1, 0) == 1);
    CHECK(ic::resolve_threads(3, 2) == 2);
    CHECK(ic::resolve_threads(0, 4) >= 1 && ic::resolve_threads(0, 4) <= 4);
    for (int threads : {0, 1, 2, 3, 8}) {
        std::vector<int> out(1000, -1), worker_ok(1000, 0);
        const int n = ic::resolve_threads(threads, 0);
        ic::parallel_for(threads, 1000, [&](int t, int w) {
            out[t] = t * 2;
            worker_ok[t] = w >= 0 && w < n;
        });
        for (int t = 0; t < 1000; t++) CHECK(out[t] == t * 2 && worker_ok[t]);
    }
    // nested calls run serially instead of deadlocking
    std::vector<std::atomic<int>> sum(8); // atomic: a nested call on the caller thread may use a temporary pool
    for (auto &x : sum) x = 0;
    ic::parallel_for(4, 8, [&](int t, int) { ic::parallel_for(4, 10, [&](int, int) { sum[t]++; }); });
    for (auto &s : sum) CHECK(s.load() == 10);
    // a nested call runs every inner task with worker == 0, on every outer worker including the caller
    std::atomic<int> bad_worker{0}, inner_total{0};
    ic::parallel_for(4, 64, [&](int, int) {
        ic::parallel_for(4, 10, [&](int, int w) {
            if (w != 0) bad_worker++;
            inner_total++;
        });
    });
    CHECK(bad_worker.load() == 0 && inner_total.load() == 640);
    CHECK(!ic::detail::in_worker());
    // two callers at once both finish
    std::vector<int> a(500, 0), b(500, 0);
    std::thread th([&] { ic::parallel_for(4, 500, [&](int t, int) { a[t] = 1; }); });
    ic::parallel_for(4, 500, [&](int t, int) { b[t] = 1; });
    th.join();
    for (int t = 0; t < 500; t++) CHECK(a[t] == 1 && b[t] == 1);
    // an exception from a task reaches the caller after all tasks stop
    bool caught = false;
    try {
        ic::parallel_for(4, 100, [&](int t, int) {
            if (t == 37) throw ic::error(IC_E_ARG, "task 37");
        });
    } catch (const ic::error &e) {
        caught = e.status() == IC_E_ARG;
    }
    CHECK(caught);
    CHECK(!ic::detail::in_worker());
}

static void test_isa()
{
    CHECK(ic::isa_available(ic::Isa::scalar));
    CHECK(ic::isa_available(ic::best_isa()));
    CHECK(std::strcmp(ic::isa_name(ic::Isa::scalar), "scalar") == 0);
}

int main()
{
    test_guard();
    test_box();
    test_view();
    test_pool();
    test_isa();
    std::printf("best isa: %s\n", ic::isa_name(ic::best_isa()));
    std::printf(failures ? "imgcore_test: %d failures\n" : "imgcore_test: ok\n", failures);
    return failures ? 1 : 0;
}
