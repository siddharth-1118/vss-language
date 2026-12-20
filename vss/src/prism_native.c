#include "prism_native.h"
#include "value.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/stb/stb_truetype.h"

#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static char *prism_strdup(const char *s) {
    size_t len = strlen(s);
    char *out = (char *)malloc(len + 1);
    if (out) memcpy(out, s, len + 1);
    return out;
}
#define safe_strdup prism_strdup

static uint8_t clamp_u8_d(double v) {
    if (v <= 0.0) return 0;
    if (v >= 255.0) return 255;
    return (uint8_t)(v + 0.5);
}

static int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static bool check_rgb_buf(VSS_Value v, int w, int h, bool *err, char **msg) {
    if (v.type != VSS_VAL_BUFFER || v.as.buffer->is_secret) {
        *err = true;
        *msg = safe_strdup("Expected non-secret Buffer for framebuffer.");
        return false;
    }
    if (w <= 0 || h <= 0 || v.as.buffer->size < (size_t)w * (size_t)h * 3) {
        *err = true;
        *msg = safe_strdup("Framebuffer dimensions exceed buffer size.");
        return false;
    }
    return true;
}

static inline void blend_pixel(uint8_t *p, uint8_t r, uint8_t g, uint8_t b, double a) {
    if (a <= 0.0) return;
    if (a >= 0.999) {
        p[0] = r; p[1] = g; p[2] = b;
        return;
    }
    double inv = 1.0 - a;
    p[0] = clamp_u8_d(p[0] * inv + r * a);
    p[1] = clamp_u8_d(p[1] * inv + g * a);
    p[2] = clamp_u8_d(p[2] * inv + b * a);
}

static VSS_Value builtin_prism_clear(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 6 || args[1].type != VSS_VAL_NUMBER || args[2].type != VSS_VAL_NUMBER ||
        args[3].type != VSS_VAL_NUMBER || args[4].type != VSS_VAL_NUMBER || args[5].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__prism_clear expects (buf, w, h, r, g, b).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    uint8_t r = clamp_u8_d(args[3].as.number);
    uint8_t g = clamp_u8_d(args[4].as.number);
    uint8_t b = clamp_u8_d(args[5].as.number);
    uint8_t *d = args[0].as.buffer->data;
    size_t total = (size_t)w * (size_t)h;
    if (r == g && g == b) {
        memset(d, r, total * 3);
    } else {
        for (size_t i = 0; i < total; i++) {
            d[i * 3 + 0] = r;
            d[i * 3 + 1] = g;
            d[i * 3 + 2] = b;
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_copy_buf(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 2 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_BUFFER ||
        args[0].as.buffer->is_secret || args[1].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__prism_copy_buf expects (dst_buf, src_buf).");
        return vss_value_new_empty();
    }
    size_t n = args[0].as.buffer->size;
    if (args[1].as.buffer->size < n) n = args[1].as.buffer->size;
    memcpy(args[0].as.buffer->data, args[1].as.buffer->data, n);
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_draw_gradient(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 10) {
        *err = true; *msg = safe_strdup("__prism_draw_gradient expects (buf, w, h, r1, g1, b1, r2, g2, b2, vertical).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    double r1 = args[3].as.number, g1 = args[4].as.number, b1 = args[5].as.number;
    double r2 = args[6].as.number, g2 = args[7].as.number, b2 = args[8].as.number;
    bool vertical = (args[9].type == VSS_VAL_BOOL) ? args[9].as.boolean : (args[9].as.number != 0.0);
    uint8_t *d = args[0].as.buffer->data;
    if (vertical) {
        for (int y = 0; y < h; y++) {
            double t = (h > 1) ? (double)y / (double)(h - 1) : 0.0;
            uint8_t r = clamp_u8_d(r1 + (r2 - r1) * t);
            uint8_t g = clamp_u8_d(g1 + (g2 - g1) * t);
            uint8_t b = clamp_u8_d(b1 + (b2 - b1) * t);
            uint8_t *row = d + (size_t)y * (size_t)w * 3;
            for (int x = 0; x < w; x++) {
                row[x * 3 + 0] = r;
                row[x * 3 + 1] = g;
                row[x * 3 + 2] = b;
            }
        }
    } else {
        for (int x = 0; x < w; x++) {
            double t = (w > 1) ? (double)x / (double)(w - 1) : 0.0;
            uint8_t r = clamp_u8_d(r1 + (r2 - r1) * t);
            uint8_t g = clamp_u8_d(g1 + (g2 - g1) * t);
            uint8_t b = clamp_u8_d(b1 + (b2 - b1) * t);
            for (int y = 0; y < h; y++) {
                uint8_t *p = d + ((size_t)y * (size_t)w + (size_t)x) * 3;
                p[0] = r; p[1] = g; p[2] = b;
            }
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_fill_rect(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 11) {
        *err = true; *msg = safe_strdup("__prism_fill_rect expects (buf, w, h, x, y, rw, rh, r, g, b, alpha).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    int x0 = clamp_i((int)floor(args[3].as.number), 0, w);
    int y0 = clamp_i((int)floor(args[4].as.number), 0, h);
    int x1 = clamp_i((int)ceil(args[3].as.number + args[5].as.number), 0, w);
    int y1 = clamp_i((int)ceil(args[4].as.number + args[6].as.number), 0, h);
    uint8_t r = clamp_u8_d(args[7].as.number);
    uint8_t g = clamp_u8_d(args[8].as.number);
    uint8_t b = clamp_u8_d(args[9].as.number);
    double alpha = args[10].as.number;
    if (alpha <= 0.0 || x0 >= x1 || y0 >= y1) return vss_value_new_bool(true);
    if (alpha > 1.0) alpha = 1.0;
    uint8_t *d = args[0].as.buffer->data;
    for (int y = y0; y < y1; y++) {
        uint8_t *row = d + (size_t)y * (size_t)w * 3;
        for (int x = x0; x < x1; x++) {
            blend_pixel(row + x * 3, r, g, b, alpha);
        }
    }
    return vss_value_new_bool(true);
}

static double sd_rounded_box(double px, double py, double bx, double by, double r) {
    double qx = fabs(px) - bx + r;
    double qy = fabs(py) - by + r;
    double ox = qx > 0.0 ? qx : 0.0;
    double oy = qy > 0.0 ? qy : 0.0;
    double inside = (qx > qy ? qx : qy);
    if (inside > 0.0) inside = 0.0;
    return sqrt(ox * ox + oy * oy) + inside - r;
}

static VSS_Value builtin_prism_fill_rounded_rect(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 12) {
        *err = true; *msg = safe_strdup("__prism_fill_rounded_rect expects (buf, w, h, x, y, rw, rh, rad, r, g, b, alpha).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    double rx = args[3].as.number, ry = args[4].as.number;
    double rw = args[5].as.number, rh = args[6].as.number;
    double rad = args[7].as.number;
    if (rw <= 0.0 || rh <= 0.0) return vss_value_new_bool(true);
    if (rad > rw * 0.5) rad = rw * 0.5;
    if (rad > rh * 0.5) rad = rh * 0.5;
    uint8_t r = clamp_u8_d(args[8].as.number);
    uint8_t g = clamp_u8_d(args[9].as.number);
    uint8_t b = clamp_u8_d(args[10].as.number);
    double alpha = args[11].as.number;
    if (alpha <= 0.0) return vss_value_new_bool(true);
    if (alpha > 1.0) alpha = 1.0;

    double cx = rx + rw * 0.5, cy = ry + rh * 0.5;
    double hx = rw * 0.5, hy = rh * 0.5;
    int x0 = clamp_i((int)floor(rx - 1.5), 0, w);
    int y0 = clamp_i((int)floor(ry - 1.5), 0, h);
    int x1 = clamp_i((int)ceil(rx + rw + 1.5), 0, w);
    int y1 = clamp_i((int)ceil(ry + rh + 1.5), 0, h);
    uint8_t *d = args[0].as.buffer->data;
    for (int y = y0; y < y1; y++) {
        uint8_t *row = d + (size_t)y * (size_t)w * 3;
        double py = (double)y + 0.5 - cy;
        for (int x = x0; x < x1; x++) {
            double px = (double)x + 0.5 - cx;
            double dist = sd_rounded_box(px, py, hx, hy, rad);
            if (dist < 0.75) {
                double cov = 0.75 - dist;
                if (cov > 1.0) cov = 1.0;
                blend_pixel(row + x * 3, r, g, b, alpha * cov);
            }
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_stroke_rounded_rect(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 13) {
        *err = true; *msg = safe_strdup("__prism_stroke_rounded_rect expects (buf, w, h, x, y, rw, rh, rad, thick, r, g, b, alpha).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    double rx = args[3].as.number, ry = args[4].as.number;
    double rw = args[5].as.number, rh = args[6].as.number;
    double rad = args[7].as.number;
    double thick = args[8].as.number;
    if (rw <= 0.0 || rh <= 0.0 || thick <= 0.0) return vss_value_new_bool(true);
    if (rad > rw * 0.5) rad = rw * 0.5;
    if (rad > rh * 0.5) rad = rh * 0.5;
    uint8_t r = clamp_u8_d(args[9].as.number);
    uint8_t g = clamp_u8_d(args[10].as.number);
    uint8_t b = clamp_u8_d(args[11].as.number);
    double alpha = args[12].as.number;
    if (alpha <= 0.0) return vss_value_new_bool(true);
    if (alpha > 1.0) alpha = 1.0;

    double cx = rx + rw * 0.5, cy = ry + rh * 0.5;
    double hx = rw * 0.5, hy = rh * 0.5;
    double half_t = thick * 0.5;
    int x0 = clamp_i((int)floor(rx - thick - 2.0), 0, w);
    int y0 = clamp_i((int)floor(ry - thick - 2.0), 0, h);
    int x1 = clamp_i((int)ceil(rx + rw + thick + 2.0), 0, w);
    int y1 = clamp_i((int)ceil(ry + rh + thick + 2.0), 0, h);
    uint8_t *d = args[0].as.buffer->data;
    for (int y = y0; y < y1; y++) {
        uint8_t *row = d + (size_t)y * (size_t)w * 3;
        double py = (double)y + 0.5 - cy;
        for (int x = x0; x < x1; x++) {
            double px = (double)x + 0.5 - cx;
            double dist = fabs(sd_rounded_box(px, py, hx, hy, rad)) - half_t;
            if (dist < 0.75) {
                double cov = 0.75 - dist;
                if (cov > 1.0) cov = 1.0;
                blend_pixel(row + x * 3, r, g, b, alpha * cov);
            }
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_fill_circle(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 10) {
        *err = true; *msg = safe_strdup("__prism_fill_circle expects (buf, w, h, cx, cy, rad, r, g, b, alpha).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    double cx = args[3].as.number, cy = args[4].as.number, rad = args[5].as.number;
    uint8_t r = clamp_u8_d(args[6].as.number);
    uint8_t g = clamp_u8_d(args[7].as.number);
    uint8_t b = clamp_u8_d(args[8].as.number);
    double alpha = args[9].as.number;
    if (alpha <= 0.0 || rad <= 0.0) return vss_value_new_bool(true);
    if (alpha > 1.0) alpha = 1.0;

    int x0 = clamp_i((int)floor(cx - rad - 1.5), 0, w);
    int y0 = clamp_i((int)floor(cy - rad - 1.5), 0, h);
    int x1 = clamp_i((int)ceil(cx + rad + 1.5), 0, w);
    int y1 = clamp_i((int)ceil(cy + rad + 1.5), 0, h);
    uint8_t *d = args[0].as.buffer->data;
    for (int y = y0; y < y1; y++) {
        uint8_t *row = d + (size_t)y * (size_t)w * 3;
        double dy = (double)y + 0.5 - cy;
        for (int x = x0; x < x1; x++) {
            double dx = (double)x + 0.5 - cx;
            double dist = sqrt(dx * dx + dy * dy) - rad;
            if (dist < 0.75) {
                double cov = 0.75 - dist;
                if (cov > 1.0) cov = 1.0;
                blend_pixel(row + x * 3, r, g, b, alpha * cov);
            }
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_draw_line(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 12) {
        *err = true; *msg = safe_strdup("__prism_draw_line expects (buf, w, h, x0, y0, x1, y1, thick, r, g, b, alpha).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    double ax = args[3].as.number, ay = args[4].as.number;
    double bx = args[5].as.number, by = args[6].as.number;
    double half_t = args[7].as.number * 0.5;
    if (half_t < 0.35) half_t = 0.35;
    uint8_t r = clamp_u8_d(args[8].as.number);
    uint8_t g = clamp_u8_d(args[9].as.number);
    uint8_t b = clamp_u8_d(args[10].as.number);
    double alpha = args[11].as.number;
    if (alpha <= 0.0) return vss_value_new_bool(true);
    if (alpha > 1.0) alpha = 1.0;

    double minx = (ax < bx ? ax : bx) - half_t - 1.5;
    double miny = (ay < by ? ay : by) - half_t - 1.5;
    double maxx = (ax > bx ? ax : bx) + half_t + 1.5;
    double maxy = (ay > by ? ay : by) + half_t + 1.5;
    int x0 = clamp_i((int)floor(minx), 0, w);
    int y0 = clamp_i((int)floor(miny), 0, h);
    int x1 = clamp_i((int)ceil(maxx), 0, w);
    int y1 = clamp_i((int)ceil(maxy), 0, h);
    double abx = bx - ax, aby = by - ay;
    double len2 = abx * abx + aby * aby;
    uint8_t *d = args[0].as.buffer->data;
    for (int y = y0; y < y1; y++) {
        uint8_t *row = d + (size_t)y * (size_t)w * 3;
        double py = (double)y + 0.5 - ay;
        for (int x = x0; x < x1; x++) {
            double px = (double)x + 0.5 - ax;
            double t = (len2 > 1e-9) ? ((px * abx + py * aby) / len2) : 0.0;
            if (t < 0.0) t = 0.0;
            if (t > 1.0) t = 1.0;
            double dx = px - abx * t;
            double dy = py - aby * t;
            double dist = sqrt(dx * dx + dy * dy) - half_t;
            if (dist < 0.75) {
                double cov = 0.75 - dist;
                if (cov > 1.0) cov = 1.0;
                blend_pixel(row + x * 3, r, g, b, alpha * cov);
            }
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_radial_glow(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 10) {
        *err = true; *msg = safe_strdup("__prism_radial_glow expects (buf, w, h, cx, cy, rad, r, g, b, intensity).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    double cx = args[3].as.number, cy = args[4].as.number, rad = args[5].as.number;
    double r = args[6].as.number, g = args[7].as.number, b = args[8].as.number;
    double intensity = args[9].as.number;
    if (rad <= 0.0 || intensity <= 0.0) return vss_value_new_bool(true);

    double rad2 = rad * rad;
    int x0 = clamp_i((int)floor(cx - rad), 0, w);
    int y0 = clamp_i((int)floor(cy - rad), 0, h);
    int x1 = clamp_i((int)ceil(cx + rad), 0, w);
    int y1 = clamp_i((int)ceil(cy + rad), 0, h);
    uint8_t *d = args[0].as.buffer->data;
    for (int y = y0; y < y1; y++) {
        uint8_t *row = d + (size_t)y * (size_t)w * 3;
        double dy = (double)y + 0.5 - cy;
        double dy2 = dy * dy;
        for (int x = x0; x < x1; x++) {
            double dx = (double)x + 0.5 - cx;
            double d2 = dx * dx + dy2;
            if (d2 < rad2) {
                double norm = 1.0 - sqrt(d2) / rad;
                double falloff = norm * norm * intensity;
                uint8_t *p = row + x * 3;
                p[0] = clamp_u8_d(p[0] + r * falloff);
                p[1] = clamp_u8_d(p[1] + g * falloff);
                p[2] = clamp_u8_d(p[2] + b * falloff);
            }
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_blit_rgb(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 9) {
        *err = true; *msg = safe_strdup("__prism_blit_rgb expects (dst, dw, dh, src, sw, sh, ox, oy, alpha).");
        return vss_value_new_empty();
    }
    int dw = (int)args[1].as.number, dh = (int)args[2].as.number;
    int sw = (int)args[4].as.number, sh = (int)args[5].as.number;
    if (!check_rgb_buf(args[0], dw, dh, err, msg)) return vss_value_new_empty();
    if (!check_rgb_buf(args[3], sw, sh, err, msg)) return vss_value_new_empty();
    int ox = (int)floor(args[6].as.number), oy = (int)floor(args[7].as.number);
    double alpha = args[8].as.number;
    if (alpha <= 0.0) return vss_value_new_bool(true);
    if (alpha > 1.0) alpha = 1.0;

    uint8_t *dst = args[0].as.buffer->data;
    const uint8_t *src = args[3].as.buffer->data;
    for (int sy = 0; sy < sh; sy++) {
        int dy = oy + sy;
        if (dy < 0 || dy >= dh) continue;
        for (int sx = 0; sx < sw; sx++) {
            int dx = ox + sx;
            if (dx < 0 || dx >= dw) continue;
            const uint8_t *sp = src + ((size_t)sy * sw + sx) * 3;
            uint8_t *dp = dst + ((size_t)dy * dw + dx) * 3;
            blend_pixel(dp, sp[0], sp[1], sp[2], alpha);
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_resize_rgb(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 5) {
        *err = true; *msg = safe_strdup("__prism_resize_rgb expects (src, sw, sh, dw, dh).");
        return vss_value_new_empty();
    }
    int sw = (int)args[1].as.number, sh = (int)args[2].as.number;
    int dw = (int)args[3].as.number, dh = (int)args[4].as.number;
    if (!check_rgb_buf(args[0], sw, sh, err, msg)) return vss_value_new_empty();
    if (dw <= 0 || dh <= 0) {
        *err = true; *msg = safe_strdup("Invalid target dimensions.");
        return vss_value_new_empty();
    }
    VSS_Value out = vss_value_new_buffer((size_t)dw * (size_t)dh * 3);
    const uint8_t *src = args[0].as.buffer->data;
    uint8_t *dst = out.as.buffer->data;
    for (int y = 0; y < dh; y++) {
        double fy = ((double)y + 0.5) * (double)sh / (double)dh - 0.5;
        int y0 = clamp_i((int)floor(fy), 0, sh - 1);
        int y1 = clamp_i(y0 + 1, 0, sh - 1);
        double wy = fy - y0;
        if (wy < 0.0) wy = 0.0;
        for (int x = 0; x < dw; x++) {
            double fx = ((double)x + 0.5) * (double)sw / (double)dw - 0.5;
            int x0 = clamp_i((int)floor(fx), 0, sw - 1);
            int x1 = clamp_i(x0 + 1, 0, sw - 1);
            double wx = fx - x0;
            if (wx < 0.0) wx = 0.0;
            const uint8_t *p00 = src + ((size_t)y0 * sw + x0) * 3;
            const uint8_t *p10 = src + ((size_t)y0 * sw + x1) * 3;
            const uint8_t *p01 = src + ((size_t)y1 * sw + x0) * 3;
            const uint8_t *p11 = src + ((size_t)y1 * sw + x1) * 3;
            uint8_t *dp = dst + ((size_t)y * dw + x) * 3;
            for (int c = 0; c < 3; c++) {
                double top = p00[c] * (1.0 - wx) + p10[c] * wx;
                double bot = p01[c] * (1.0 - wx) + p11[c] * wx;
                dp[c] = clamp_u8_d(top * (1.0 - wy) + bot * wy);
            }
        }
    }
    return out;
}

static VSS_Value builtin_prism_load_image(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__prism_load_image expects a file path string.");
        return vss_value_new_empty();
    }
    int w = 0, h = 0, comp = 0;
    unsigned char *img = stbi_load(args[0].as.string->chars, &w, &h, &comp, 3);
    if (!img) {
        *err = true; *msg = safe_strdup("Failed to load image file.");
        return vss_value_new_empty();
    }
    VSS_Value buf = vss_value_new_buffer_from_data(img, (size_t)w * (size_t)h * 3);
    stbi_image_free(img);
    VSS_Value list = vss_value_new_list();
    vss_val_list_append(list.as.list, vss_value_new_number((double)w));
    vss_val_list_append(list.as.list, vss_value_new_number((double)h));
    vss_val_list_append(list.as.list, buf);
    return list;
}

static VSS_Value builtin_prism_encode_bmp(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 4 || args[3].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__prism_encode_bmp expects (buf, w, h, path).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    int row_pad = (4 - ((w * 3) % 4)) % 4;
    int stride = w * 3 + row_pad;
    uint32_t pixel_bytes = (uint32_t)stride * (uint32_t)h;
    uint32_t file_size = 54 + pixel_bytes;

    FILE *f = fopen(args[3].as.string->chars, "wb");
    if (!f) {
        *err = true; *msg = safe_strdup("Failed to open BMP output path.");
        return vss_value_new_empty();
    }
    uint8_t hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    memcpy(hdr + 2, &file_size, 4);
    uint32_t off = 54, dib = 40;
    uint16_t planes = 1, bpp = 24;
    memcpy(hdr + 10, &off, 4);
    memcpy(hdr + 14, &dib, 4);
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    memcpy(hdr + 26, &planes, 2);
    memcpy(hdr + 28, &bpp, 2);
    memcpy(hdr + 34, &pixel_bytes, 4);
    fwrite(hdr, 1, 54, f);

    uint8_t *row_buf = (uint8_t *)malloc((size_t)stride);
    const uint8_t *src = args[0].as.buffer->data;
    for (int y = h - 1; y >= 0; y--) {
        const uint8_t *srow = src + (size_t)y * (size_t)w * 3;
        for (int x = 0; x < w; x++) {
            row_buf[x * 3 + 0] = srow[x * 3 + 2];
            row_buf[x * 3 + 1] = srow[x * 3 + 1];
            row_buf[x * 3 + 2] = srow[x * 3 + 0];
        }
        for (int p = 0; p < row_pad; p++) row_buf[w * 3 + p] = 0;
        fwrite(row_buf, 1, (size_t)stride, f);
    }
    free(row_buf);
    fclose(f);
    return vss_value_new_number((double)file_size);
}

static uint32_t crc32_compute(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc & 1) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

static void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static VSS_Value builtin_prism_encode_png(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 4 || args[3].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__prism_encode_png expects (buf, w, h, path).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    size_t raw_row = 1 + (size_t)w * 3;
    size_t raw_len = raw_row * (size_t)h;
    size_t max_blk = 65535;
    size_t num_blocks = (raw_len + max_blk - 1) / max_blk;
    if (num_blocks < 1) num_blocks = 1;
    size_t zlib_len = 2 + num_blocks * 5 + raw_len + 4;
    size_t total_len = 8 + (12 + 13) + (12 + zlib_len) + 12;
    uint8_t *out = (uint8_t *)malloc(total_len);
    if (!out) {
        *err = true; *msg = safe_strdup("Out of memory encoding PNG.");
        return vss_value_new_empty();
    }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    memcpy(out, sig, 8);
    write_be32(out + 8, 13);
    memcpy(out + 12, "IHDR", 4);
    write_be32(out + 16, (uint32_t)w);
    write_be32(out + 20, (uint32_t)h);
    out[24] = 8; out[25] = 2; out[26] = 0; out[27] = 0; out[28] = 0;
    write_be32(out + 29, crc32_compute(out + 12, 17));

    size_t idat_off = 33;
    write_be32(out + idat_off, (uint32_t)zlib_len);
    memcpy(out + idat_off + 4, "IDAT", 4);
    size_t zoff = idat_off + 8;
    out[zoff++] = 120;
    out[zoff++] = 1;

    uint32_t a1 = 1, a2 = 0;
    const uint8_t *src = args[0].as.buffer->data;
    size_t rem = raw_len;
    size_t rpos = 0;
    while (rem > 0) {
        size_t blk = rem > max_blk ? max_blk : rem;
        out[zoff++] = (blk == rem) ? 1 : 0;
        out[zoff++] = (uint8_t)(blk & 0xFF);
        out[zoff++] = (uint8_t)((blk >> 8) & 0xFF);
        uint16_t nblk = (uint16_t)(65535 - blk);
        out[zoff++] = (uint8_t)(nblk & 0xFF);
        out[zoff++] = (uint8_t)((nblk >> 8) & 0xFF);
        for (size_t i = 0; i < blk; i++) {
            size_t pos = rpos + i;
            size_t y = pos / raw_row;
            size_t xoff = pos % raw_row;
            uint8_t val = (xoff == 0) ? 0 : src[(y * (size_t)w * 3) + (xoff - 1)];
            out[zoff++] = val;
            a1 = (a1 + val) % 65521u;
            a2 = (a2 + a1) % 65521u;
        }
        rpos += blk;
        rem -= blk;
    }
    write_be32(out + zoff, (a2 << 16) | a1);
    write_be32(out + idat_off + 8 + zlib_len, crc32_compute(out + idat_off + 4, 4 + zlib_len));
    size_t iend_off = idat_off + 12 + zlib_len;
    write_be32(out + iend_off, 0);
    memcpy(out + iend_off + 4, "IEND", 4);
    write_be32(out + iend_off + 8, crc32_compute(out + iend_off + 4, 4));

    FILE *f = fopen(args[3].as.string->chars, "wb");
    if (!f) {
        free(out);
        *err = true; *msg = safe_strdup("Failed to open PNG output path.");
        return vss_value_new_empty();
    }
    fwrite(out, 1, total_len, f);
    fclose(f);
    free(out);
    return vss_value_new_number((double)total_len);
}

// ── TrueType Font Registry + Glyph Cache ──────────────────────────────────────
#define MAX_PRISM_FONTS 16
#define GLYPH_CACHE_SIZE 1024

typedef struct {
    bool active;
    uint8_t *ttf_data;
    stbtt_fontinfo info;
} PrismFontSlot;

typedef struct {
    bool used;
    int font_id;
    int codepoint;
    int px_key;
    int gw, gh;
    int xoff, yoff;
    double advance;
    uint8_t *bitmap;
} CachedGlyph;

static PrismFontSlot g_fonts[MAX_PRISM_FONTS] = {0};
static CachedGlyph g_glyph_cache[GLYPH_CACHE_SIZE] = {0};

static int utf8_next(const char **p) {
    const unsigned char *s = (const unsigned char *)(*p);
    if (!*s) return 0;
    unsigned char c = *s++;
    if (c < 0x80) { *p = (const char *)s; return c; }
    int cp = 0;
    if ((c & 0xE0) == 0xC0 && s[0]) {
        cp = ((c & 0x1F) << 6) | (s[0] & 0x3F);
        *p = (const char *)(s + 1);
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && s[0] && s[1]) {
        cp = ((c & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F);
        *p = (const char *)(s + 2);
        return cp;
    }
    if ((c & 0xF8) == 0xF0 && s[0] && s[1] && s[2]) {
        cp = ((c & 0x07) << 18) | ((s[0] & 0x3F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *p = (const char *)(s + 3);
        return cp;
    }
    *p = (const char *)s;
    return '?';
}

static const CachedGlyph *get_cached_glyph(int font_id, int cp, double px_height) {
    int px_key = (int)floor(px_height * 4.0 + 0.5);
    uint32_t h = (uint32_t)(font_id * 73856093 ^ cp * 19349663 ^ px_key * 83492791) % GLYPH_CACHE_SIZE;
    for (int probe = 0; probe < 8; probe++) {
        uint32_t idx = (h + (uint32_t)probe) % GLYPH_CACHE_SIZE;
        CachedGlyph *cg = &g_glyph_cache[idx];
        if (cg->used && cg->font_id == font_id && cg->codepoint == cp && cg->px_key == px_key) {
            return cg;
        }
        if (!cg->used) {
            float scale = stbtt_ScaleForPixelHeight(&g_fonts[font_id].info, (float)px_height);
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&g_fonts[font_id].info, cp, &adv, &lsb);
            int gw = 0, gh = 0, xoff = 0, yoff = 0;
            unsigned char *bm = stbtt_GetCodepointBitmap(&g_fonts[font_id].info, 0, scale, cp, &gw, &gh, &xoff, &yoff);
            cg->used = true;
            cg->font_id = font_id;
            cg->codepoint = cp;
            cg->px_key = px_key;
            cg->gw = gw; cg->gh = gh;
            cg->xoff = xoff; cg->yoff = yoff;
            cg->advance = (double)adv * (double)scale;
            cg->bitmap = bm;
            return cg;
        }
    }
    // Evict slot h
    CachedGlyph *cg = &g_glyph_cache[h];
    if (cg->bitmap) { stbtt_FreeBitmap(cg->bitmap, NULL); cg->bitmap = NULL; }
    float scale = stbtt_ScaleForPixelHeight(&g_fonts[font_id].info, (float)px_height);
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&g_fonts[font_id].info, cp, &adv, &lsb);
    int gw = 0, gh = 0, xoff = 0, yoff = 0;
    unsigned char *bm = stbtt_GetCodepointBitmap(&g_fonts[font_id].info, 0, scale, cp, &gw, &gh, &xoff, &yoff);
    cg->used = true;
    cg->font_id = font_id;
    cg->codepoint = cp;
    cg->px_key = px_key;
    cg->gw = gw; cg->gh = gh;
    cg->xoff = xoff; cg->yoff = yoff;
    cg->advance = (double)adv * (double)scale;
    cg->bitmap = bm;
    return cg;
}

static VSS_Value builtin_prism_font_load(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__prism_font_load expects a TTF file path.");
        return vss_value_new_empty();
    }
    int slot = -1;
    for (int i = 0; i < MAX_PRISM_FONTS; i++) {
        if (!g_fonts[i].active) { slot = i; break; }
    }
    if (slot < 0) {
        *err = true; *msg = safe_strdup("Maximum loaded Prism fonts reached.");
        return vss_value_new_empty();
    }
    FILE *f = fopen(args[0].as.string->chars, "rb");
    if (!f) {
        *err = true; *msg = safe_strdup("Failed to open font file.");
        return vss_value_new_empty();
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        *err = true; *msg = safe_strdup("Empty font file.");
        return vss_value_new_empty();
    }
    uint8_t *data = (uint8_t *)malloc((size_t)sz);
    if (!data) {
        fclose(f);
        *err = true; *msg = safe_strdup("Out of memory loading font.");
        return vss_value_new_empty();
    }
    size_t nr = fread(data, 1, (size_t)sz, f);
    fclose(f);
    if (nr != (size_t)sz) {
        free(data);
        *err = true; *msg = safe_strdup("Failed to read TrueType font file.");
        return vss_value_new_empty();
    }
    if (!stbtt_InitFont(&g_fonts[slot].info, data, 0)) {
        free(data);
        *err = true; *msg = safe_strdup("Invalid TrueType font file.");
        return vss_value_new_empty();
    }
    g_fonts[slot].ttf_data = data;
    g_fonts[slot].active = true;
    return vss_value_new_number((double)slot);
}

static VSS_Value builtin_prism_text_measure(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 4 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING ||
        args[2].type != VSS_VAL_NUMBER || args[3].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__prism_text_measure expects (font_id, text, px_height, letter_spacing).");
        return vss_value_new_empty();
    }
    int fid = (int)args[0].as.number;
    if (fid < 0 || fid >= MAX_PRISM_FONTS || !g_fonts[fid].active) {
        *err = true; *msg = safe_strdup("Invalid font_id.");
        return vss_value_new_empty();
    }
    double px_h = args[2].as.number;
    double spacing = args[3].as.number;
    float scale = stbtt_ScaleForPixelHeight(&g_fonts[fid].info, (float)px_h);
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(&g_fonts[fid].info, &asc, &desc, &gap);

    const char *p = args[1].as.string->chars;
    double width = 0.0;
    int prev_cp = 0;
    while (*p) {
        int cp = utf8_next(&p);
        if (prev_cp) {
            width += stbtt_GetCodepointKernAdvance(&g_fonts[fid].info, prev_cp, cp) * scale;
            width += spacing;
        }
        const CachedGlyph *cg = get_cached_glyph(fid, cp, px_h);
        width += cg->advance;
        prev_cp = cp;
    }
    VSS_Value list = vss_value_new_list();
    vss_val_list_append(list.as.list, vss_value_new_number(width));
    vss_val_list_append(list.as.list, vss_value_new_number((double)asc * scale));
    vss_val_list_append(list.as.list, vss_value_new_number((double)(-desc) * scale));
    return list;
}

static VSS_Value builtin_prism_draw_text(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 13) {
        *err = true; *msg = safe_strdup("__prism_draw_text expects (buf, w, h, font_id, text, x, y, px_height, r, g, b, alpha, spacing).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    int fid = (int)args[3].as.number;
    if (fid < 0 || fid >= MAX_PRISM_FONTS || !g_fonts[fid].active || args[4].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("Invalid font_id or text.");
        return vss_value_new_empty();
    }
    double pen_x = args[5].as.number;
    double baseline_y = args[6].as.number;
    double px_h = args[7].as.number;
    uint8_t r = clamp_u8_d(args[8].as.number);
    uint8_t g = clamp_u8_d(args[9].as.number);
    uint8_t b = clamp_u8_d(args[10].as.number);
    double alpha = args[11].as.number;
    double spacing = args[12].as.number;
    if (alpha <= 0.0 || px_h <= 0.0) return vss_value_new_bool(true);
    if (alpha > 1.0) alpha = 1.0;

    float scale = stbtt_ScaleForPixelHeight(&g_fonts[fid].info, (float)px_h);
    uint8_t *dst = args[0].as.buffer->data;
    const char *p = args[4].as.string->chars;
    int prev_cp = 0;
    while (*p) {
        int cp = utf8_next(&p);
        if (prev_cp) {
            pen_x += stbtt_GetCodepointKernAdvance(&g_fonts[fid].info, prev_cp, cp) * scale;
            pen_x += spacing;
        }
        const CachedGlyph *cg = get_cached_glyph(fid, cp, px_h);
        if (cg->bitmap && cg->gw > 0 && cg->gh > 0) {
            int gx0 = (int)floor(pen_x + 0.5) + cg->xoff;
            int gy0 = (int)floor(baseline_y + 0.5) + cg->yoff;
            for (int gy = 0; gy < cg->gh; gy++) {
                int dy = gy0 + gy;
                if (dy < 0 || dy >= h) continue;
                uint8_t *drow = dst + (size_t)dy * (size_t)w * 3;
                const uint8_t *brow = cg->bitmap + (size_t)gy * (size_t)cg->gw;
                for (int gx = 0; gx < cg->gw; gx++) {
                    int dx = gx0 + gx;
                    if (dx < 0 || dx >= w) continue;
                    uint8_t cov = brow[gx];
                    if (cov > 0) {
                        blend_pixel(drow + dx * 3, r, g, b, alpha * ((double)cov / 255.0));
                    }
                }
            }
        }
        pen_x += cg->advance;
        prev_cp = cp;
    }
    return vss_value_new_bool(true);
}

// ── Fast VFX ──────────────────────────────────────────────────────────────────
static VSS_Value builtin_prism_fx_vignette(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 4) {
        *err = true; *msg = safe_strdup("__prism_fx_vignette expects (buf, w, h, strength).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    double strength = args[3].as.number;
    double cx = w * 0.5, cy = h * 0.5;
    double max_d2 = cx * cx + cy * cy;
    uint8_t *d = args[0].as.buffer->data;
    for (int y = 0; y < h; y++) {
        double dy = y - cy;
        double dy2 = dy * dy;
        uint8_t *row = d + (size_t)y * (size_t)w * 3;
        for (int x = 0; x < w; x++) {
            double dx = x - cx;
            double factor = 1.0 - strength * ((dx * dx + dy2) / max_d2);
            if (factor < 0.1) factor = 0.1;
            row[x * 3 + 0] = clamp_u8_d(row[x * 3 + 0] * factor);
            row[x * 3 + 1] = clamp_u8_d(row[x * 3 + 1] * factor);
            row[x * 3 + 2] = clamp_u8_d(row[x * 3 + 2] * factor);
        }
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_fx_glitch(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 5) {
        *err = true; *msg = safe_strdup("__prism_fx_glitch expects (buf, w, h, seed, intensity).");
        return vss_value_new_empty();
    }
    int w = (int)args[1].as.number, h = (int)args[2].as.number;
    if (!check_rgb_buf(args[0], w, h, err, msg)) return vss_value_new_empty();
    int seed = (int)args[3].as.number;
    int intensity = (int)args[4].as.number;
    if (intensity <= 0) return vss_value_new_bool(true);
    size_t sz = (size_t)w * (size_t)h * 3;
    uint8_t *d = args[0].as.buffer->data;
    uint8_t *src = (uint8_t *)malloc(sz);
    memcpy(src, d, sz);
    for (int y = 0; y < h; y++) {
        int band = y / 6;
        if (((band + seed) % 5) != 0) continue;
        int offset = (((band * 37) + (seed * 13)) % (intensity * 2 + 1)) - intensity;
        if (offset == 0) continue;
        uint8_t *drow = d + (size_t)y * (size_t)w * 3;
        const uint8_t *srow = src + (size_t)y * (size_t)w * 3;
        for (int x = 0; x < w; x++) {
            int sx = (x + offset + w * 4) % w;
            drow[x * 3 + 0] = srow[sx * 3 + 0];
            drow[x * 3 + 1] = srow[sx * 3 + 1];
            drow[x * 3 + 2] = srow[sx * 3 + 2];
        }
    }
    free(src);
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_fx_crossfade(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 4 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_BUFFER ||
        args[2].type != VSS_VAL_BUFFER || args[3].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__prism_fx_crossfade expects (dst, buf_a, buf_b, t).");
        return vss_value_new_empty();
    }
    size_t n = args[0].as.buffer->size;
    if (args[1].as.buffer->size < n || args[2].as.buffer->size < n) {
        *err = true; *msg = safe_strdup("Crossfade buffers must match size.");
        return vss_value_new_empty();
    }
    double t = args[3].as.number;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    double inv = 1.0 - t;
    uint8_t *dst = args[0].as.buffer->data;
    const uint8_t *a = args[1].as.buffer->data;
    const uint8_t *b = args[2].as.buffer->data;
    for (size_t i = 0; i < n; i++) {
        dst[i] = clamp_u8_d(a[i] * inv + b[i] * t);
    }
    return vss_value_new_bool(true);
}

// ── Fast Stereo Float Audio Synthesis & WAV Export ────────────────────────────
static VSS_Value builtin_prism_audio_alloc(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__prism_audio_alloc expects num_frames.");
        return vss_value_new_empty();
    }
    size_t frames = (size_t)args[0].as.number;
    return vss_value_new_buffer(frames * 2 * sizeof(float));
}

static VSS_Value builtin_prism_audio_add_tone(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 11 || args[0].type != VSS_VAL_BUFFER || args[0].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__prism_audio_add_tone expects (buf, sr, start_s, dur_s, f0, f1, amp_l, amp_r, wave, atk_s, rel_s).");
        return vss_value_new_empty();
    }
    size_t total_frames = args[0].as.buffer->size / (2 * sizeof(float));
    float *out = (float *)args[0].as.buffer->data;
    double sr = args[1].as.number;
    double start_s = args[2].as.number;
    double dur_s = args[3].as.number;
    double f0 = args[4].as.number;
    double f1 = args[5].as.number;
    double amp_l = args[6].as.number;
    double amp_r = args[7].as.number;
    int wave = (int)args[8].as.number;
    double atk_s = args[9].as.number;
    double rel_s = args[10].as.number;

    size_t i0 = (size_t)floor(start_s * sr);
    size_t n = (size_t)floor(dur_s * sr);
    if (i0 >= total_frames || n == 0) return vss_value_new_bool(true);
    if (i0 + n > total_frames) n = total_frames - i0;
    size_t atk_n = (size_t)floor(atk_s * sr);
    size_t rel_n = (size_t)floor(rel_s * sr);

    double phase = 0.0;
    uint32_t rng = (uint32_t)(i0 * 2654435761u + 17u);
    for (size_t k = 0; k < n; k++) {
        double frac = (double)k / (double)n;
        double freq = f0 + (f1 - f0) * frac;
        phase += freq / sr;
        phase -= floor(phase);

        double s = 0.0;
        if (wave == 0) {
            s = sin(phase * 2.0 * M_PI);
        } else if (wave == 1) {
            s = 1.0 - 4.0 * fabs(phase - 0.5);
        } else if (wave == 2) {
            s = 2.0 * phase - 1.0;
        } else {
            rng = rng * 1664525u + 1013904223u;
            s = ((double)(rng >> 8) / 8388608.0) - 1.0;
        }

        double env = 1.0;
        if (atk_n > 0 && k < atk_n) env *= (double)k / (double)atk_n;
        if (rel_n > 0 && k > n - rel_n) env *= (double)(n - k) / (double)rel_n;

        size_t idx = (i0 + k) * 2;
        out[idx + 0] += (float)(s * env * amp_l);
        out[idx + 1] += (float)(s * env * amp_r);
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_audio_echo(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 4 || args[0].type != VSS_VAL_BUFFER || args[0].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__prism_audio_echo expects (buf, sr, delay_s, decay).");
        return vss_value_new_empty();
    }
    size_t total_frames = args[0].as.buffer->size / (2 * sizeof(float));
    float *out = (float *)args[0].as.buffer->data;
    size_t delay = (size_t)floor(args[2].as.number * args[1].as.number);
    float decay = (float)args[3].as.number;
    if (delay == 0 || delay >= total_frames) return vss_value_new_bool(true);
    for (size_t i = delay; i < total_frames; i++) {
        out[i * 2 + 0] += out[(i - delay) * 2 + 0] * decay;
        out[i * 2 + 1] += out[(i - delay) * 2 + 1] * decay;
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_prism_audio_export_wav(size_t argc, VSS_Value *args, bool *err, char **msg) {
    if (argc < 4 || args[0].type != VSS_VAL_BUFFER || args[0].as.buffer->is_secret || args[3].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__prism_audio_export_wav expects (buf, sr, target_peak, out_path).");
        return vss_value_new_empty();
    }
    size_t total_frames = args[0].as.buffer->size / (2 * sizeof(float));
    const float *in = (const float *)args[0].as.buffer->data;
    uint32_t sr = (uint32_t)args[1].as.number;
    double target_peak = args[2].as.number;

    double max_abs = 0.0;
    for (size_t i = 0; i < total_frames * 2; i++) {
        double a = fabs((double)in[i]);
        if (a > max_abs) max_abs = a;
    }
    double gain = (max_abs > target_peak && max_abs > 1e-9) ? (target_peak / max_abs) : 1.0;

    uint32_t data_bytes = (uint32_t)(total_frames * 4);
    FILE *f = fopen(args[3].as.string->chars, "wb");
    if (!f) {
        *err = true; *msg = safe_strdup("Failed to open WAV output path.");
        return vss_value_new_empty();
    }
    uint8_t hdr[44] = {0};
    memcpy(hdr + 0, "RIFF", 4);
    uint32_t riff_sz = 36 + data_bytes;
    memcpy(hdr + 4, &riff_sz, 4);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    uint32_t fmt_sz = 16; uint16_t pcm = 1, ch = 2, align = 4, bps = 16;
    uint32_t byte_rate = sr * 4;
    memcpy(hdr + 16, &fmt_sz, 4);
    memcpy(hdr + 20, &pcm, 2);
    memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &sr, 4);
    memcpy(hdr + 28, &byte_rate, 4);
    memcpy(hdr + 32, &align, 2);
    memcpy(hdr + 34, &bps, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &data_bytes, 4);
    fwrite(hdr, 1, 44, f);

    int16_t *pcm_buf = (int16_t *)malloc(total_frames * 4);
    for (size_t i = 0; i < total_frames * 2; i++) {
        double v = (double)in[i] * gain;
        if (v > 0.999) v = 0.999;
        if (v < -0.999) v = -0.999;
        pcm_buf[i] = (int16_t)(v * 32767.0);
    }
    fwrite(pcm_buf, 1, data_bytes, f);
    free(pcm_buf);
    fclose(f);
    return vss_value_new_number((double)(44 + data_bytes));
}

void vss_register_prism_native_builtins(VSS_Env *env) {
    vss_env_define(env, "__prism_clear", vss_value_new_native(builtin_prism_clear));
    vss_env_define(env, "__prism_copy_buf", vss_value_new_native(builtin_prism_copy_buf));
    vss_env_define(env, "__prism_draw_gradient", vss_value_new_native(builtin_prism_draw_gradient));
    vss_env_define(env, "__prism_fill_rect", vss_value_new_native(builtin_prism_fill_rect));
    vss_env_define(env, "__prism_fill_rounded_rect", vss_value_new_native(builtin_prism_fill_rounded_rect));
    vss_env_define(env, "__prism_stroke_rounded_rect", vss_value_new_native(builtin_prism_stroke_rounded_rect));
    vss_env_define(env, "__prism_fill_circle", vss_value_new_native(builtin_prism_fill_circle));
    vss_env_define(env, "__prism_draw_line", vss_value_new_native(builtin_prism_draw_line));
    vss_env_define(env, "__prism_radial_glow", vss_value_new_native(builtin_prism_radial_glow));
    vss_env_define(env, "__prism_blit_rgb", vss_value_new_native(builtin_prism_blit_rgb));
    vss_env_define(env, "__prism_resize_rgb", vss_value_new_native(builtin_prism_resize_rgb));
    vss_env_define(env, "__prism_load_image", vss_value_new_native(builtin_prism_load_image));
    vss_env_define(env, "__prism_encode_bmp", vss_value_new_native(builtin_prism_encode_bmp));
    vss_env_define(env, "__prism_encode_png", vss_value_new_native(builtin_prism_encode_png));
    vss_env_define(env, "__prism_font_load", vss_value_new_native(builtin_prism_font_load));
    vss_env_define(env, "__prism_text_measure", vss_value_new_native(builtin_prism_text_measure));
    vss_env_define(env, "__prism_draw_text", vss_value_new_native(builtin_prism_draw_text));
    vss_env_define(env, "__prism_fx_vignette", vss_value_new_native(builtin_prism_fx_vignette));
    vss_env_define(env, "__prism_fx_glitch", vss_value_new_native(builtin_prism_fx_glitch));
    vss_env_define(env, "__prism_fx_crossfade", vss_value_new_native(builtin_prism_fx_crossfade));
    vss_env_define(env, "__prism_audio_alloc", vss_value_new_native(builtin_prism_audio_alloc));
    vss_env_define(env, "__prism_audio_add_tone", vss_value_new_native(builtin_prism_audio_add_tone));
    vss_env_define(env, "__prism_audio_echo", vss_value_new_native(builtin_prism_audio_echo));
    vss_env_define(env, "__prism_audio_export_wav", vss_value_new_native(builtin_prism_audio_export_wav));
}
