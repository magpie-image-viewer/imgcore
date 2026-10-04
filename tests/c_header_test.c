/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the magpie-image-viewer authors */
#include "imgcore/imgcore.h"

_Static_assert(sizeof(ic_box) == 16, "ic_box is four int32");
#include <stddef.h>
#if INTPTR_MAX == INT64_MAX
_Static_assert(sizeof(ic_image) == 32, "ic_image layout");
_Static_assert(offsetof(ic_image, data) == 0 && offsetof(ic_image, width) == 8 && offsetof(ic_image, height) == 12 &&
                   offsetof(ic_image, stride) == 16 && offsetof(ic_image, pixel) == 24 &&
                   offsetof(ic_image, layout) == 28,
               "ic_image field offsets");
#endif
_Static_assert(IC_OK == 0 && IC_E_INTERNAL < 0, "status codes");

size_t ic_c_header_test(void)
{
    ic_image im = {0, 1, 1, 1, IC_U8, IC_GREY};
    return ic_pixel_size((ic_pixel)im.pixel);
}
