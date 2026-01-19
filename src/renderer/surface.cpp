// SPDX-License-Identifier: GPL-2.0-or-later
/**
 * @file
 * Contain multiple Cairo surfaces for rendering
 *//*
 * Authors:
 *  Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2026 Authors
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include <cairomm/surface.h>

#include "colors/spaces/components.h"
#include "pixel-filters/color-space.h"
#include "renderer/surface.h"


namespace Inkscape::Renderer {

/**
 * Create a rendering surface
 */
Surface::Surface(Geom::IntPoint const &dimensions, int device_scale, std::shared_ptr<Colors::Space::AnySpace> const &color_space)
    : _dimensions(dimensions)
    , _device_scale(device_scale)
    , _color_space(color_space)
{}

#ifdef UNIT_TEST
Surface::Surface(std::string const &filename)
        : _surfaces{Cairo::ImageSurface::create_from_png(filename)}
        , _dimensions{_surfaces.back()->get_width(), _surfaces.back()->get_height()}
        , _device_scale{1.0}
        , _color_space(Colors::Manager::get().find(Colors::Space::Type::RGB))
{
    // When loading 32bit PNGS, but not when loading 64bit PNGs

    auto format = cairo_image_surface_get_format(_surfaces[0]->cobj());
    if (format != CAIRO_FORMAT_RGBA128F) {
        auto surface = _surfaces.back();
        _surfaces.pop_back();
        auto pixels = PixelAccess<CAIRO_FORMAT_RGBA128F, 3>(getCairoSurfaces()[0]);

        if (format == CAIRO_FORMAT_ARGB32) { // 32bit PNG
            PixelAccess<CAIRO_FORMAT_ARGB32, 3>(surface).convertTypeInto(pixels);
        } else if (format ==  CAIRO_FORMAT_RGB24) { // 24bit PNG
            PixelAccess<CAIRO_FORMAT_RGB24, 3>(surface).convertTypeInto(pixels);
        } else {
            std::cerr << "Wrong format returned from opening PNG file: '" << get_cairo_format_name(format) << "'\n";
            throw std::exception();
        }
    }
}
#endif

Surface Surface::convertedToFloat() const
{
    assert(_in_use == 0);
    if (_color_space) return *this; // already float

    static auto rgb = Colors::Manager::get().find(Colors::Space::Type::RGB);
    auto ret = Surface(_dimensions, _device_scale, rgb);

    if (!_surfaces.empty()) {
        auto pa = PixelAccess<CAIRO_FORMAT_RGBA128F, 3>(ret.getCairoSurfaces()[0]);
        PixelAccess<CAIRO_FORMAT_ARGB32, 3>(_surfaces[0]).convertTypeInto(pa);
    }
    return ret;
}

inline std::pair<cairo_format_t, unsigned> Surface::getSurfaceFormat(std::shared_ptr<Colors::Space::AnySpace> const &space)
{
    // Backwards compatability for smaller memory footprint.
    auto format = CAIRO_FORMAT_ARGB32;
    unsigned count = 1;

    // Get enough surfaces to store all the channels in the format
    if (space) {
        auto size = space->getComponentCount();
        if (size == 0) { // Alpha channel, opacity only
            format = CAIRO_FORMAT_A8;
        } else {
            format = CAIRO_FORMAT_RGBA128F;
            count = std::ceil((double)size / 3);
        }
    }
    return {format, count};
}

/**
 * Create or return existing cairo surfaces.
 */
std::vector<Cairo::RefPtr<Cairo::ImageSurface>> const &Surface::getCairoSurfaces() const
{
    auto [format, count] = getSurfaceFormat(_color_space);

    // deferred allocation
    if (_surfaces.empty()) {
        for (unsigned i = 0; i < count; i++) {
            // Must be created in C as CairoMM doesn't support all the needed formats yet.
            auto cobj = cairo_image_surface_create(format,
                                                   _dimensions.x() * _device_scale,
                                                   _dimensions.y() * _device_scale);
            cairo_surface_set_device_scale(cobj, _device_scale, _device_scale);
            _surfaces.push_back(Cairo::RefPtr<Cairo::ImageSurface>(new Cairo::ImageSurface(cobj, true)));
        }
    }
    return _surfaces;
}

int Surface::components() const
{
    return _color_space ? _color_space->getComponentCount() : 3;
}

std::shared_ptr<Surface> Surface::similar(std::optional<Geom::IntPoint> dimensions) const
{
    return std::make_shared<Surface>(dimensions ? *dimensions : _dimensions, _device_scale, _color_space);
}

std::shared_ptr<Surface> Surface::similar(std::optional<Geom::IntPoint> dimensions, std::shared_ptr<Colors::Space::AnySpace> const &color_space) const
{
    return std::make_shared<Surface>(dimensions ? *dimensions : _dimensions, _device_scale, color_space);
}

void Surface::convertToColorSpace(std::shared_ptr<Colors::Space::AnySpace> const &color_space)
{
    if (_in_use) {
        std::cerr << "Refusing to convert to in use surface, destroy all Contexts first.\n";
        assert(false);
        return;
    }
    if (color_space->getType() == Colors::Space::Type::Alpha) {
        std::cerr << "Refusing to convert to alpha in-place, make a copy instead\n";
        return;
    }
    if (!color_space || !_color_space) {
        std::cerr << "Refusing to convert to or from a legacy color space sRGB:RGBA32\n";
        return;
    }
    if (ready() && color_space != _color_space) {
        // This assumes the second space exists when moving from RGB to CMYK... TODO: Write a test
        // so that this fails as it's very likely to.
        run_pixel_filter(PixelFilter::ColorSpaceTransform(_color_space, color_space), *this);
    }
    sanityCheckSurface(color_space);
    _color_space = color_space;
}

std::shared_ptr<Surface> Surface::convertedToColorSpace(std::shared_ptr<Colors::Space::AnySpace> const &color_space) const
{
    auto dest = similar(_dimensions, color_space);
    if (ready()) {
        if (color_space && color_space->getType() == Colors::Space::Type::Alpha) {
            dest->run_pixel_filter(PixelFilter::AlphaSpaceExtraction(), *this);
        } else {
            dest->run_pixel_filter(PixelFilter::ColorSpaceTransform(_color_space, color_space), *this);
        }
    }
    return dest;
}

static std::string csp_to_str(std::shared_ptr<Colors::Space::AnySpace> const &space)
{
    return space ? space->getName() : "{INTRGB}";
}

void Surface::sanityCheckSurface(std::shared_ptr<Colors::Space::AnySpace> const &space) const
{

    if (_surfaces.empty()) {
        // Generate cairo surfaces as this point.
        getCairoSurfaces();
    }

    assert(sanityCheckColorSpace(space, _color_space));

    auto [fmt, count] = getSurfaceFormat(space);

    if (_surfaces.size() != count) {
        std::cerr << "Wrong number of surfaces '" << _surfaces.size() << " for color space " << csp_to_str(space) << ", expected '" << count << "'\n";
        assert(false);
    }

    if (format() != fmt) {
        std::cerr << "Wrong surface memory format '" << get_cairo_format_name(format()) << "' expected '" << get_cairo_format_name(fmt) << "'\n";
        assert(false);
    }
}

bool Surface::sanityCheckColorSpace(std::shared_ptr<Colors::Space::AnySpace> const &space,
                                    std::shared_ptr<Colors::Space::AnySpace> const &other)
{
    if (space != other) {
        std::cerr << "Wrong target color space '" << csp_to_str(space) << "' for surface in '" << csp_to_str(other) << "'\n";
        throw std::exception();
        return false;
    }
    return true;
}

} // namespace Inkscape::Renderer

/*
  Local Variables:
  mode:c++
  c-file-style:"stroustrup"
  c-file-offsets:((innamespace . 0)(inline-open . 0)(case-label . +))
  indent-tabs-mode:nil
  fill-column:99
  End:
*/
// vim: filetype=cpp:expandtab:shiftwidth=4:tabstop=8:softtabstop=4:fileencoding=utf-8:textwidth=99 :
