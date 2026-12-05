// Grab whatever is on the S-4's display (any process's framebuffer) to a PPM, rotated to landscape.
//   drmgrab out.ppm
// Needs root (DRM GETFB2 handles need CAP_SYS_ADMIN). Handles linear XRGB/ARGB8888 buffers only.
// Build: toolchain/dbuild sh -c 'g++ -O2 -o build/drmgrab tools/drmgrab.cpp $(pkg-config --cflags --libs libdrm)'
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <drm_fourcc.h>

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    // Blends every active plane on the display, lowest first (overlays are premultiplied ARGB), into one landscape PPM.
    const char* out = argc > 1 ? argv[1] : "/tmp/drmgrab.ppm";
    for (int card = 0; card < 4; ++card) {
        char path[32];
        snprintf(path, sizeof path, "/dev/dri/card%d", card);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
        drmModePlaneRes* pr = drmModeGetPlaneResources(fd);
        if (!pr) { close(fd); continue; }
        static uint32_t img[640 * 960];
        bool any = false;
        for (uint32_t i = 0; i < pr->count_planes; ++i) {
            drmModePlane* p = drmModeGetPlane(fd, pr->planes[i]);
            if (!p || !p->fb_id) { drmModeFreePlane(p); continue; }
            drmModeFB2* fb = drmModeGetFB2(fd, p->fb_id);
            if (!fb || !fb->handles[0] || fb->width != 640 || fb->height != 960) { drmModeFreeFB2(fb); drmModeFreePlane(p); continue; }
            fprintf(stderr, "plane %u fb %u fourcc %.4s\n", p->plane_id, p->fb_id, (char*)&fb->pixel_format);
            int dmabuf = -1;
            if (drmPrimeHandleToFD(fd, fb->handles[0], O_RDONLY, &dmabuf) == 0) {
                size_t size = size_t(fb->pitches[0]) * fb->height + fb->offsets[0];
                auto* m = (uint8_t*)mmap(nullptr, size, PROT_READ, MAP_SHARED, dmabuf, 0);
                if (m != MAP_FAILED) {
                    const bool alpha = fb->pixel_format == DRM_FORMAT_ARGB8888 && any;
                    for (int y = 0; y < 960; ++y)
                        for (int x = 0; x < 640; ++x) {
                            uint32_t s = *(const uint32_t*)(m + fb->offsets[0] + size_t(y) * fb->pitches[0] + x * 4);
                            uint32_t& d = img[y * 640 + x];
                            if (!alpha) { d = s; continue; }
                            const uint32_t a = s >> 24;  // premultiplied "over"
                            auto ch = [&](int sh) { return ((s >> sh) & 255) + ((d >> sh) & 255) * (255 - a) / 255; };
                            d = ch(16) << 16 | ch(8) << 8 | ch(0);
                        }
                    any = true;
                    munmap(m, size);
                }
                close(dmabuf);
            }
            drmModeFreeFB2(fb);
            drmModeFreePlane(p);
        }
        close(fd);
        if (!any) continue;
        FILE* f = fopen(out, "wb");
        fprintf(f, "P6\n960 640\n255\n");
        for (int ly = 0; ly < 640; ++ly)
            for (int lx = 0; lx < 960; ++lx) {
                const uint32_t px = img[lx * 640 + (639 - ly)];  // landscape (lx, ly) = physical column 639 - ly, row lx
                uint8_t rgb[3] = {uint8_t(px >> 16), uint8_t(px >> 8), uint8_t(px)};
                fwrite(rgb, 1, 3, f);
            }
        fclose(f);
        fprintf(stderr, "wrote %s\n", out);
        return 0;
    }
    fprintf(stderr, "no 640x960 framebuffer found\n");
    return 1;
}
