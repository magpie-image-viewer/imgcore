// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
// Box and ImageView: typed, non-owning views over ic_image. Bounds are checked by assert in debug builds only.
#pragma once
#include "imgcore/error.hpp"
#include "imgcore/imgcore.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <type_traits>

namespace ic {

struct Box {
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    Box() = default;
    Box(int32_t a, int32_t b, int32_t c, int32_t d) : x0(a), y0(b), x1(c), y1(d) {}
    Box(const ic_box &b) : x0(b.x0), y0(b.y0), x1(b.x1), y1(b.y1) {}
    operator ic_box() const { return ic_box{x0, y0, x1, y1}; }
    int32_t width() const { return x1 > x0 ? x1 - x0 : 0; }
    int32_t height() const { return y1 > y0 ? y1 - y0 : 0; }
    bool empty() const { return width() == 0 || height() == 0; }
    Box clip(int32_t w, int32_t h) const { return intersect(Box{0, 0, w, h}); }
    Box intersect(const Box &o) const
    { return Box{std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)}; }
};

template <class T> struct pixel_of;
template <> struct pixel_of<uint8_t> {
    static constexpr ic_pixel value = IC_U8;
};
template <> struct pixel_of<uint16_t> {
    static constexpr ic_pixel value = IC_U16;
};
template <> struct pixel_of<float> {
    static constexpr ic_pixel value = IC_F32;
};

template <class T> struct ImageView {
    using elem = std::remove_const_t<T>;
    T *data = nullptr;
    int32_t width = 0, height = 0;
    ptrdiff_t stride = 0; // elements

    // Checks pointer, size, pixel type and layout; throws ic::error(IC_E_ARG) on a mismatch.
    static ImageView from(const ic_image *im, ic_layout layout)
    {
        require(im && im->data, "image is null");
        require(im->width > 0 && im->height > 0, "image size must be positive");
        require(im->pixel == pixel_of<elem>::value, "image has the wrong pixel type");
        require(im->layout == layout, "image has the wrong layout");
        const ptrdiff_t row = (ptrdiff_t)im->width * (layout == IC_RGB8 ? 3 : 1);
        require(im->stride >= row || im->stride <= -row, "image stride is smaller than a row");
        return ImageView{static_cast<T *>(im->data), im->width, im->height, im->stride};
    }
    T *row(int32_t y) const
    {
        assert(y >= 0 && y < height);
        return data + (ptrdiff_t)y * stride;
    }
    T &at(int32_t x, int32_t y) const
    {
        assert(x >= 0 && x < width);
        return row(y)[x];
    }
    ImageView crop(const Box &b) const
    {
        assert(b.x0 >= 0 && b.y0 >= 0 && b.x1 <= width && b.y1 <= height && !b.empty());
        return ImageView{row(b.y0) + b.x0, b.width(), b.height(), stride};
    }
};

} // namespace ic
