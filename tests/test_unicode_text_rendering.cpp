#include "../framework.hpp"

#include <cstdio>
#include <string>

int main() {
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 680, 240);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) return 1;
    cairo_t* cr = cairo_create(surface);
    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) return 2;

    fw::Cairo renderer(cr);
    const std::string samples[] = {
        u8"فارسی: پنجرهٔ Xlight و شکل‌دهی حروف",
        u8"العربية: نافذة Xlight وتشكيل الحروف",
        u8"हिन्दी: Xlight विंडो और संयुक्त अक्षर",
        u8"עברית: חלון Xlight וטקסט דו־כיווני",
        u8"日本語: Xlight ウィンドウ — Ελληνικά"
    };

    double y = 6.0;
    for (const auto& sample : samples) {
        const auto metrics = renderer.measure_text_raw(sample, 16.0, false);
        if (metrics.width <= 0.0 || metrics.height <= 0.0) {
            std::fprintf(stderr, "PangoCairo returned empty metrics for multilingual text\n");
            cairo_destroy(cr);
            cairo_surface_destroy(surface);
            return 3;
        }
        renderer.text_ellipsized_raw(8, y, 240, 34, sample, 16,
                                     ui::Color::hex(0xFFFFFF), false);
        renderer.text_centered_raw({252, (int)y, 420, 34}, sample, 16,
                                   ui::Color::hex(0xFFFFFF), false);
        y += 44;
    }

    cairo_surface_flush(surface);
    const bool ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS &&
                    cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    if (!ok) std::fprintf(stderr, "Cairo error while rendering multilingual text\n");
    return ok ? 0 : 4;
}
