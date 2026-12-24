/*
 * o1gpu_win32_drm_shim.h - Minimal Win32 compatibility shim for Mesa 26.3.2 PanVK v13
 *                          (Immortalis-G925 MC16 on Windows 11 ARM64 via o1gpu.sys WDDM 2.5)
 *
 * Replaces <xf86drm.h> / DRM ioctl dispatch under _WIN32 with direct calls into
 * o1gpu_pan_kmod.c (backed by o1gpu_win_bridge.h D3DKMTSubmitCommand + O1GP Escape).
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef O1GPU_WIN32_DRM_SHIM_H
#define O1GPU_WIN32_DRM_SHIM_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <errno.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Minimal POSIX mmap constants expected by pan_kmod / panvk */
#ifndef PROT_NONE
#define PROT_NONE   0x0
#endif
#ifndef PROT_READ
#define PROT_READ   0x1
#endif
#ifndef PROT_WRITE
#define PROT_WRITE  0x2
#endif
#ifndef MAP_SHARED
#define MAP_SHARED  0x01
#endif
#ifndef MAP_PRIVATE
#define MAP_PRIVATE 0x02
#endif
#ifndef MAP_FIXED
#define MAP_FIXED   0x10
#endif
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x20
#endif
#ifndef MAP_FAILED
#define MAP_FAILED  ((void *)(intptr_t)-1)
#endif
static inline int mprotect(void *addr, size_t len, int prot) {
    (void)addr; (void)len; (void)prot; return 0;
}

/* Linux ioctl encoding macros required by Mesa include/drm-uapi/drm.h & panthor_drm.h */
#ifndef _IOC_NRBITS
#define _IOC_NRBITS     8
#define _IOC_TYPEBITS   8
#define _IOC_SIZEBITS   14
#define _IOC_DIRBITS    2
#define _IOC_NRSHIFT    0
#define _IOC_TYPESHIFT  (_IOC_NRSHIFT + _IOC_NRBITS)
#define _IOC_SIZESHIFT  (_IOC_TYPESHIFT + _IOC_TYPEBITS)
#define _IOC_DIRSHIFT   (_IOC_SIZESHIFT + _IOC_SIZEBITS)
#define _IOC_NONE       0U
#define _IOC_WRITE      1U
#define _IOC_READ       2U
#define _IOC(dir, type, nr, size) \
    (((unsigned long)(dir) << _IOC_DIRSHIFT) | \
     ((unsigned long)(type) << _IOC_TYPESHIFT) | \
     ((unsigned long)(nr) << _IOC_NRSHIFT) | \
     ((unsigned long)(size) << _IOC_SIZESHIFT))
#define _IO(type, nr)         _IOC(_IOC_NONE, (type), (nr), 0)
#define _IOR(type, nr, size)  _IOC(_IOC_READ, (type), (nr), sizeof(size))
#define _IOW(type, nr, size)  _IOC(_IOC_WRITE, (type), (nr), sizeof(size))
#define _IOWR(type, nr, size) _IOC(_IOC_READ | _IOC_WRITE, (type), (nr), sizeof(size))
#endif

/* Minimal libdrm types referenced by panvk_physical_device / panvk_wsi */
#ifndef DRM_NODE_PRIMARY
#define DRM_NODE_PRIMARY 0
#define DRM_NODE_CONTROL 1
#define DRM_NODE_RENDER  2
#define DRM_NODE_MAX     3
#endif
#ifndef DRM_BUS_PLATFORM
#define DRM_BUS_PLATFORM 2
#endif
/* Note: DRM_SYNCOBJ_* flags are provided by Mesa's include/drm-uapi/drm.h */

typedef struct _drmDevice {
    char **nodes;
    int    available_nodes;
    int    bustype;
} drmDevice, *drmDevicePtr;

typedef struct _drmVersion {
    int   version_major;
    int   version_minor;
    int   version_patchlevel;
    char *name;
} drmVersion, *drmVersionPtr;

/* Implemented in o1gpu_pan_kmod.c */
int  o1gpu_panthor_ioctl(int fd, unsigned long request, void *arg);
int  o1gpu_bo_munmap_addr(void *addr, size_t len);
struct util_sync_provider *o1gpu_get_sync_provider(int fd);

static inline int drmIoctl(int fd, unsigned long request, void *arg) {
    return o1gpu_panthor_ioctl(fd, request, arg);
}

static inline drmVersionPtr drmGetVersion(int fd) { (void)fd; return NULL; }
static inline void drmFreeVersion(drmVersionPtr v) { (void)v; }
static inline int  drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *dev) {
    (void)fd; (void)flags; if (dev) *dev = NULL; return -1;
}
static inline void drmFreeDevice(drmDevicePtr *dev) { (void)dev; }
static inline int  sched_yield(void) { return 0; }
static inline int  sync_merge(const char *name, int fd1, int fd2) {
    (void)name; (void)fd1; (void)fd2; return -1;
}

#ifdef __cplusplus
}
#endif

#endif /* O1GPU_WIN32_DRM_SHIM_H */
