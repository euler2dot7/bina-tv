// TEST ONLY: QEMU's display cannot show ARGB framebuffers, so relabel them as XRGB. Also log mode-setting failures.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <drm_mode.h>
#include <drm.h>
int ioctl(int fd, unsigned long req, ...) {
    static int (*real)(int, unsigned long, void *); va_list a; va_start(a, req); void *p = va_arg(a, void *); va_end(a);
    if (!real) real = dlsym(RTLD_NEXT, "ioctl");
    if (req == DRM_IOCTL_MODE_ADDFB2) { struct drm_mode_fb_cmd2 *c = p; if (c->pixel_format == 0x34325241) c->pixel_format = 0x34325258; }
    int r = real(fd, req, p), e = errno;
    if (r && (req == DRM_IOCTL_MODE_SETCRTC || req == DRM_IOCTL_MODE_ADDFB2)) fprintf(stderr, "shim: mode ioctl %lx failed: %s\n", req, strerror(e));
    errno = e; return r;
}
