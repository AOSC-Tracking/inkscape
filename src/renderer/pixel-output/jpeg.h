// SPDX-License-Identifier: GPL-2.0-or-later
 /*
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2026 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#ifndef INKSCAPE_RENDERER_PIXEL_OUTPUT_JPEG_H
#define INKSCAPE_RENDERER_PIXEL_OUTPUT_JPEG_H
  
#include <setjmp.h> // error handling
#include <stdio.h>

#include "jpeglib.h"
#include "renderer/pixel-access.h"

namespace Inkscape::Renderer::PixelFilter {

static void jpeg_error_exit(j_common_ptr cinfo) 
{
    longjmp(*(jmp_buf*)cinfo->client_data, 1);
}

struct JpegOutput
{
    // We expect to get transfer functions in the correct order for the input color space
    JpegOutput(std::string filename, int quality)
        : _filename(std::move(filename))
        , _quality(quality)
      {}
  
    std::string _filename;
    int _quality;

    template <class Access>
    void filter(Access const &src) const
    {
        struct jpeg_compress_struct cinfo;
        struct jpeg_error_mgr jerr;
        jerr.error_exit = &jpeg_error_exit;

        cinfo.err = jpeg_std_error(&jerr);
        jpeg_create_compress(&cinfo);

        auto outfile = fopen(_filename.c_str(), "wb");
        if (!outfile) {
            throw PixelAccessError("can't open " + _filename);
        }
        jpeg_stdio_dest(&cinfo, outfile);

        // TODO: icc profile data once we know how that works
        if constexpr (Access::channel_total == 1) {
            cinfo.in_color_space = JCS_GRAYSCALE;
            jpeg_set_defaults(&cinfo);
            cinfo.input_components = 1;
        } else if constexpr (Access::channel_total == 4) {
            cinfo.in_color_space = JCS_RGB;
            jpeg_set_defaults(&cinfo);
            cinfo.input_components = 3;
        } else if constexpr (Access::channel_total == 5) {
            cinfo.in_color_space = JCS_CMYK;
            jpeg_set_defaults(&cinfo);
            cinfo.input_components = 4;
            jpeg_set_colorspace(&cinfo, JCS_YCCK);
            cinfo.write_JFIF_header = true;
        }
        cinfo.image_width = src.width();
        cinfo.image_height = src.height();
        cinfo.density_unit = 1; // dots per inch
        cinfo.X_density = 96; // SVG default
        cinfo.Y_density = 96; // SVG default

        jpeg_set_quality(&cinfo, _quality, true);
        jpeg_simple_progression(&cinfo);

        jpeg_start_compress(&cinfo, true);

        auto access = src.template getLineAccess<false, -2, unsigned char>(-1);
        while (cinfo.next_scanline < cinfo.image_height) {
            access.gotoLine(cinfo.next_scanline);
            jpeg_write_scanlines(&cinfo, (unsigned char**)&access.pixels, 1);
        }

        jpeg_finish_compress(&cinfo);
        fclose(outfile);
        jpeg_destroy_compress(&cinfo);
    }
};

} // end namespace Inkscape

#endif

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
