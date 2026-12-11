/* SPDX-License-Identifier: GPL-3.0-or-later
 * Capture conversion shells out to a Windows FFmpeg beside the executable; not available on Linux. */
#include "media_convert.h"
const char *convert_capture(const wchar_t *input, const wchar_t *output, const char **format)
{ (void)input; (void)output; (void)format; return "capture conversion is not available on Linux"; }
