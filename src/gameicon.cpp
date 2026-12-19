// The game's icon, read from the imported YUKON.ICO: one 32x32, 16-colour image of a crossed pick and shovel.
#include "gameicon.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

bool loadGameIcon(const std::string& path, Icon& icon) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 6 + 16) return false;
    auto r16 = [&](size_t o) { return (uint32_t)(d[o] | (d[o + 1] << 8)); };
    auto r32 = [&](size_t o) { return r16(o) | (r16(o + 2) << 16); };
    uint32_t off = r32(6 + 12);
    if ((size_t)off + 40 > d.size()) return false;
    int w = (int)r32(off + 4), h = (int)r32(off + 8) / 2, bpp = (int)r16(off + 14);
    if (w <= 0 || h <= 0 || w > 256 || h > 256 || (bpp != 1 && bpp != 4 && bpp != 8)) return false;
    size_t pal = off + r32(off), xr = pal + 4 * ((size_t)1 << bpp);
    size_t xs = ((w * bpp + 31) / 32) * 4, as = ((w + 31) / 32) * 4;
    size_t an = xr + xs * h;
    if (an + as * h > d.size()) return false;
    icon.w = w;
    icon.h = h;
    icon.argb.assign((size_t)w * h, 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t sy = (size_t)(h - 1 - y);  // bottom-up
            int v = bpp == 4 ? ((d[xr + sy * xs + x / 2] >> ((x & 1) ? 0 : 4)) & 15)
                  : bpp == 8 ? d[xr + sy * xs + x]
                             : ((d[xr + sy * xs + x / 8] >> (7 - (x & 7))) & 1);
            bool transparent = (d[an + sy * as + x / 8] >> (7 - (x & 7))) & 1;
            size_t c = pal + 4 * (size_t)v;
            if (!transparent) icon.argb[(size_t)y * w + x] = 0xff000000u | (d[c + 2] << 16) | (d[c + 1] << 8) | d[c];
        }
    return true;
}

Icon scaleIcon(const Icon& src, int factor) {
    Icon o;
    o.w = src.w * factor;
    o.h = src.h * factor;
    o.argb.resize((size_t)o.w * o.h);
    for (int y = 0; y < o.h; y++)
        for (int x = 0; x < o.w; x++) o.argb[(size_t)y * o.w + x] = src.argb[(size_t)(y / factor) * src.w + x / factor];
    return o;
}

Icon macTile(const Icon& src) {
    const int pad = 2, canvas = 1024;
    int gw = src.w + 2 * pad, gh = src.h + 2 * pad;
    int factor = std::max(1, 824 / std::max(gw, gh));  // 23 for 36 px: an 828 px tile
    int tw = gw * factor, th = gh * factor, ox = (canvas - tw) / 2, oy = (canvas - th) / 2;
    double radius = tw * 185.0 / 824.0;  // Apple's corner radius for the 824 px grid
    uint32_t fill = src.argb.empty() ? 0 : src.argb[0];
    Icon o;
    o.w = o.h = canvas;
    o.argb.assign((size_t)canvas * canvas, 0);
    auto inside = [&](double x, double y) {  // inside the rounded rectangle (tile coordinates)
        double cx = std::min(std::max(x, radius), tw - radius), cy = std::min(std::max(y, radius), th - radius);
        return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= radius * radius;
    };
    for (int y = 0; y < th; y++)
        for (int x = 0; x < tw; x++) {
            int gx = x / factor - pad, gy = y / factor - pad;
            uint32_t c = (gx >= 0 && gy >= 0 && gx < src.w && gy < src.h) ? src.argb[(size_t)gy * src.w + gx] : fill;
            int cover = 16;  // edges are antialiased with 4x4 samples
            bool nearCorner = (x < radius || x >= tw - radius) && (y < radius || y >= th - radius);
            if (nearCorner) {
                cover = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++) cover += inside(x + (sx + 0.5) / 4, y + (sy + 0.5) / 4);
            }
            uint32_t a = ((c >> 24) * (uint32_t)cover) / 16;
            o.argb[(size_t)(y + oy) * canvas + x + ox] = (a << 24) | (c & 0xffffff);
        }
    return o;
}
