/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the magpie-image-viewer authors */
#include "imgcore/imgcore.h"

_Static_assert(sizeof(ic_box) == 16, "ic_box is four int32");
_Static_assert(IC_OK == 0 && IC_E_INTERNAL < 0, "status codes");

size_t ic_c_header_test(void)
{
    ic_image im = {0, 1, 1, 1, IC_U8, IC_GREY};
    return ic_pixel_size(im.pixel);
}
