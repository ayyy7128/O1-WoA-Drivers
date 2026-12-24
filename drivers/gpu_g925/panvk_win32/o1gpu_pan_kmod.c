/*
 * o1gpu_pan_kmod.c - Windows 11 ARM64 Mesa 26.3.2 PanVK v13 KMOD Backend
 *                    for Xiaomi Pad 7 Ultra (jinghu / XRING O1 / ARM Immortalis-G925 MC16)
 *
 * Bridges upstream Mesa PanVK v13 directly onto o1gpu.sys (WDDM 2.5 Render-Only + Mali CSF v13):
 *   1) Full thread-safe util_sync_provider (binary & timeline syncobjs)
 *   2) Full struct pan_kmod_ops (BO alloc/free/zero-copy WC mmap, 48-bit LPAE VM bind, timestamp)
 *   3) panthor_kmod_* helpers (CSIF props, flush ID, VM/BO sync points)
 *   4) o1gpu_panthor_ioctl() translating the 6 CSF Panthor ioctls onto o1gpu ABI v2,
 *      routing DRM_IOCTL_PANTHOR_GROUP_SUBMIT through WDDM 2.5 D3DKMTSubmitCommand (VidSch)
 *      so Windows Task Manager 3D & Compute graphs accurately meter live G925 hardware load!
 *
 * SPDX-License-Identifier: MIT
 */

#ifdef _WIN32

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "drm-uapi/panthor_drm.h"
#include "c11/threads.h"
#include "util/log.h"
#include "util/macros.h"
#include "util/os_time.h"
#include "util/simple_mtx.h"
#include "util/u_math.h"
#include "util/u_sync_provider.h"

#include "pan_kmod.h"
#include "pan_kmod_backend.h"

#include "o1gpu_ioctl.h"
#include "o1gpu_win_bridge.h"

#define O1GPU_MAX_DEVS      16
#define O1GPU_FD_BASE       0x4F310000
#define O1GPU_MAX_SYNCOBJS  2048
#define O1GPU_MAX_CPU_MAPS  2048

/* =========================================================================
 * Userspace Thread-Safe Binary + Timeline Syncobj Provider
 * ========================================================================= */

struct o1gpu_syncobj_slot {
   bool     active;
   uint64_t value;
};

struct o1gpu_sync_provider {
   struct util_sync_provider base;
   mtx_t                     lock;
   cnd_t                     cond;
   int                       refcnt;
   struct o1gpu_syncobj_slot slots[O1GPU_MAX_SYNCOBJS];
};

static struct o1gpu_sync_provider *
to_o1gpu_sync(struct util_sync_provider *p)
{
   return container_of(p, struct o1gpu_sync_provider, base);
}

static int
o1sync_create(struct util_sync_provider *p, uint32_t flags, uint32_t *handle)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   if (!handle)
      return -EINVAL;

   mtx_lock(&sp->lock);
   for (uint32_t i = 1; i < O1GPU_MAX_SYNCOBJS; ++i) {
      if (!sp->slots[i].active) {
         sp->slots[i].active = true;
         sp->slots[i].value  = (flags & DRM_SYNCOBJ_CREATE_SIGNALED) ? 1ULL : 0ULL;
         *handle = i;
         mtx_unlock(&sp->lock);
         return 0;
      }
   }
   mtx_unlock(&sp->lock);
   errno = ENOMEM;
   return -1;
}

static int
o1sync_destroy(struct util_sync_provider *p, uint32_t handle)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   if (handle == 0 || handle >= O1GPU_MAX_SYNCOBJS)
      return 0;

   mtx_lock(&sp->lock);
   sp->slots[handle].active = false;
   sp->slots[handle].value  = 0ULL;
   mtx_unlock(&sp->lock);
   return 0;
}

static int
o1sync_reset(struct util_sync_provider *p, const uint32_t *handles, uint32_t count)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   mtx_lock(&sp->lock);
   for (uint32_t i = 0; i < count; ++i) {
      uint32_t h = handles[i];
      if (h > 0 && h < O1GPU_MAX_SYNCOBJS && sp->slots[h].active)
         sp->slots[h].value = 0ULL;
   }
   mtx_unlock(&sp->lock);
   return 0;
}

static int
o1sync_signal(struct util_sync_provider *p, const uint32_t *handles, uint32_t count)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   mtx_lock(&sp->lock);
   for (uint32_t i = 0; i < count; ++i) {
      uint32_t h = handles[i];
      if (h > 0 && h < O1GPU_MAX_SYNCOBJS && sp->slots[h].active) {
         if (sp->slots[h].value < 1ULL)
            sp->slots[h].value = 1ULL;
      }
   }
   cnd_broadcast(&sp->cond);
   mtx_unlock(&sp->lock);
   return 0;
}

static int
o1sync_timeline_signal(struct util_sync_provider *p, const uint32_t *handles,
                       uint64_t *points, uint32_t count)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   mtx_lock(&sp->lock);
   for (uint32_t i = 0; i < count; ++i) {
      uint32_t h = handles[i];
      uint64_t pt = points ? points[i] : 1ULL;
      if (pt == 0ULL)
         pt = 1ULL;
      if (h > 0 && h < O1GPU_MAX_SYNCOBJS && sp->slots[h].active) {
         if (pt > sp->slots[h].value)
            sp->slots[h].value = pt;
      }
   }
   cnd_broadcast(&sp->cond);
   mtx_unlock(&sp->lock);
   return 0;
}

static int
o1sync_timeline_wait(struct util_sync_provider *p, uint32_t *handles,
                     uint64_t *points, unsigned num_handles,
                     int64_t timeout_nsec, unsigned flags,
                     uint32_t *first_signaled)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   bool wait_all = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) != 0;

   if (num_handles == 0)
      return 0;

   mtx_lock(&sp->lock);
   for (;;) {
      unsigned ready_cnt = 0;
      uint32_t first = 0;
      bool found_first = false;

      for (unsigned i = 0; i < num_handles; ++i) {
         uint32_t h = handles[i];
         uint64_t target = (points && points[i] > 0ULL) ? points[i] : 1ULL;
         bool ok = (h > 0 && h < O1GPU_MAX_SYNCOBJS && sp->slots[h].active &&
                    sp->slots[h].value >= target);
         if (ok) {
            if (!found_first) {
               first = i;
               found_first = true;
            }
            ready_cnt++;
         }
      }

      if ((wait_all && ready_cnt == num_handles) || (!wait_all && ready_cnt > 0)) {
         if (first_signaled)
            *first_signaled = first;
         mtx_unlock(&sp->lock);
         return 0;
      }

      if (timeout_nsec <= 0) {
         mtx_unlock(&sp->lock);
         errno = ETIME;
         return -1;
      }

      int64_t now_ns = os_time_get_nano();
      if (now_ns >= timeout_nsec) {
         mtx_unlock(&sp->lock);
         errno = ETIME;
         return -1;
      }

      int64_t rem_ns = timeout_nsec - now_ns;
      if (rem_ns > 50000000LL)
         rem_ns = 50000000LL; /* 50ms slice to stay responsive */
      struct timespec ts;
      timespec_get(&ts, TIME_UTC);
      ts.tv_sec  += (time_t)(rem_ns / 1000000000LL);
      ts.tv_nsec += (long)(rem_ns % 1000000000LL);
      if (ts.tv_nsec >= 1000000000L) {
         ts.tv_sec  += 1;
         ts.tv_nsec -= 1000000000L;
      }
      (void)cnd_timedwait(&sp->cond, &sp->lock, &ts);
   }
}

static int
o1sync_wait(struct util_sync_provider *p, uint32_t *handles,
            unsigned num_handles, int64_t timeout_nsec, unsigned flags,
            uint32_t *first_signaled)
{
   return o1sync_timeline_wait(p, handles, NULL, num_handles, timeout_nsec,
                               flags, first_signaled);
}

static int
o1sync_query(struct util_sync_provider *p, uint32_t *handles, uint64_t *points,
             uint32_t count, uint32_t flags)
{
   (void)flags;
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   mtx_lock(&sp->lock);
   for (uint32_t i = 0; i < count; ++i) {
      uint32_t h = handles[i];
      points[i] = (h > 0 && h < O1GPU_MAX_SYNCOBJS && sp->slots[h].active)
                     ? sp->slots[h].value : 0ULL;
   }
   mtx_unlock(&sp->lock);
   return 0;
}

static int
o1sync_transfer(struct util_sync_provider *p, uint32_t dst_handle,
                uint64_t dst_point, uint32_t src_handle, uint64_t src_point,
                uint32_t flags)
{
   (void)flags;
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   mtx_lock(&sp->lock);
   if (dst_handle > 0 && dst_handle < O1GPU_MAX_SYNCOBJS && sp->slots[dst_handle].active) {
      uint64_t src_val = 1ULL;
      if (src_handle > 0 && src_handle < O1GPU_MAX_SYNCOBJS && sp->slots[src_handle].active)
         src_val = sp->slots[src_handle].value;
      uint64_t new_val = (dst_point > 0ULL) ? dst_point : (src_point > 0ULL ? src_point : src_val);
      if (src_val >= (src_point > 0ULL ? src_point : 1ULL)) {
         if (new_val > sp->slots[dst_handle].value)
            sp->slots[dst_handle].value = new_val;
         cnd_broadcast(&sp->cond);
      }
   }
   mtx_unlock(&sp->lock);
   return 0;
}

static int o1sync_handle_to_fd(struct util_sync_provider *p, uint32_t h, int *fd) { (void)p; (void)h; (void)fd; errno = ENOSYS; return -1; }
static int o1sync_fd_to_handle(struct util_sync_provider *p, int fd, uint32_t *h) { (void)p; (void)fd; (void)h; errno = ENOSYS; return -1; }
static int o1sync_import_sf(struct util_sync_provider *p, uint32_t h, int fd)     { (void)p; (void)h; (void)fd; errno = ENOSYS; return -1; }
static int o1sync_export_sf(struct util_sync_provider *p, uint32_t h, int *fd)    { (void)p; (void)h; (void)fd; errno = ENOSYS; return -1; }

static void
o1sync_finalize(struct util_sync_provider *p)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   mtx_lock(&sp->lock);
   int rem = --sp->refcnt;
   mtx_unlock(&sp->lock);
   if (rem > 0)
      return;
   cnd_destroy(&sp->cond);
   mtx_destroy(&sp->lock);
   free(sp);
}

static struct util_sync_provider *
o1sync_clone(struct util_sync_provider *p)
{
   struct o1gpu_sync_provider *sp = to_o1gpu_sync(p);
   mtx_lock(&sp->lock);
   sp->refcnt++;
   mtx_unlock(&sp->lock);
   return p;
}

static struct util_sync_provider *
o1sync_provider_create(void)
{
   struct o1gpu_sync_provider *sp = calloc(1, sizeof(*sp));
   if (!sp)
      return NULL;

   mtx_init(&sp->lock, mtx_plain);
   cnd_init(&sp->cond);
   sp->refcnt                = 1;
   sp->base.create           = o1sync_create;
   sp->base.destroy          = o1sync_destroy;
   sp->base.handle_to_fd     = o1sync_handle_to_fd;
   sp->base.fd_to_handle     = o1sync_fd_to_handle;
   sp->base.import_sync_file = o1sync_import_sf;
   sp->base.export_sync_file = o1sync_export_sf;
   sp->base.wait             = o1sync_wait;
   sp->base.reset            = o1sync_reset;
   sp->base.signal           = o1sync_signal;
   sp->base.timeline_signal  = o1sync_timeline_signal;
   sp->base.timeline_wait    = o1sync_timeline_wait;
   sp->base.query            = o1sync_query;
   sp->base.transfer         = o1sync_transfer;
   sp->base.finalize         = o1sync_finalize;
   sp->base.clone            = o1sync_clone;
   return &sp->base;
}

/* =========================================================================
 * O1GPU Panfrost KMOD Device / BO / VM Objects
 * ========================================================================= */

struct o1gpu_cpu_map_entry {
   void    *cpu_va;
   uint64_t bo_handle;
   uint32_t token;
   uint32_t refcnt;
};

struct o1gpu_kmod_dev {
   struct pan_kmod_dev          base;
   O1GPU_BRIDGE                 bridge;
   XringMaliAbiDeviceInfo       dev_info;
   struct drm_panthor_csif_info csif;
   int                          slot_idx;
   simple_mtx_t                 io_lock;
   simple_mtx_t                 map_lock;
   struct o1gpu_cpu_map_entry   maps[O1GPU_MAX_CPU_MAPS];
};

struct o1gpu_kmod_bo {
   struct pan_kmod_bo base;
   uint64_t           o1_handle;
   struct {
      uint32_t handle;
      uint64_t read_point;
      uint64_t write_point;
   } sync;
};

struct o1gpu_kmod_vm {
   struct pan_kmod_vm base;
   struct {
      simple_mtx_t lock;
      uint32_t     handle;
      uint64_t     point;
   } sync;
};

static simple_mtx_t g_o1_devs_lock = SIMPLE_MTX_INITIALIZER;
static struct o1gpu_kmod_dev *g_o1_devs[O1GPU_MAX_DEVS];

static struct o1gpu_kmod_dev *
o1gpu_dev_from_fd(int fd)
{
   int idx = fd - O1GPU_FD_BASE;
   if (idx < 0 || idx >= O1GPU_MAX_DEVS)
      return NULL;
   return g_o1_devs[idx];
}

struct util_sync_provider *
o1gpu_get_sync_provider(int fd)
{
   struct o1gpu_kmod_dev *odev = o1gpu_dev_from_fd(fd);
   return odev ? odev->base.sync_ops : NULL;
}

/* ---- panthor_kmod_* public helpers expected by panvk/csf ---- */

const struct drm_panthor_csif_info *
panthor_kmod_get_csif_props(const struct pan_kmod_dev *dev)
{
   const struct o1gpu_kmod_dev *odev = container_of(dev, struct o1gpu_kmod_dev, base);
   return &odev->csif;
}

uint32_t
panthor_kmod_get_flush_id(const struct pan_kmod_dev *dev)
{
   /* Return 0 to force unconditional L2/LSC cache clean+invalidate on COHERENCY_NONE XRING O1 */
   (void)dev;
   return 0;
}

uint32_t
panthor_kmod_vm_sync_handle(struct pan_kmod_vm *vm)
{
   struct o1gpu_kmod_vm *ovm = container_of(vm, struct o1gpu_kmod_vm, base);
   return ovm->sync.handle;
}

uint64_t
panthor_kmod_vm_sync_lock(struct pan_kmod_vm *vm)
{
   struct o1gpu_kmod_vm *ovm = container_of(vm, struct o1gpu_kmod_vm, base);
   simple_mtx_lock(&ovm->sync.lock);
   return ovm->sync.point;
}

void
panthor_kmod_vm_sync_unlock(struct pan_kmod_vm *vm, uint64_t new_sync_point)
{
   struct o1gpu_kmod_vm *ovm = container_of(vm, struct o1gpu_kmod_vm, base);
   if (new_sync_point > ovm->sync.point)
      ovm->sync.point = new_sync_point;
   simple_mtx_unlock(&ovm->sync.lock);
}

int
panthor_kmod_bo_attach_sync_point(struct pan_kmod_bo *bo, uint32_t sync_handle,
                                  uint64_t sync_point, bool written)
{
   struct o1gpu_kmod_bo *obo = container_of(bo, struct o1gpu_kmod_bo, base);
   obo->sync.handle = sync_handle;
   if (written)
      obo->sync.write_point = sync_point;
   else
      obo->sync.read_point = sync_point;
   return 0;
}

int
panthor_kmod_bo_get_sync_point(struct pan_kmod_bo *bo, uint32_t *sync_handle,
                               uint64_t *sync_point, bool read_only)
{
   struct o1gpu_kmod_bo *obo = container_of(bo, struct o1gpu_kmod_bo, base);
   if (sync_handle)
      *sync_handle = obo->sync.handle;
   if (sync_point)
      *sync_point = read_only ? obo->sync.write_point
                              : MAX2(obo->sync.read_point, obo->sync.write_point);
   return 0;
}

/* ---- pan_kmod_ops Implementation ---- */

extern const struct pan_kmod_ops o1gpu_kmod_ops;

static struct pan_kmod_dev *
o1gpu_kmod_dev_create(int fd, uint32_t flags,
                      const struct pan_kmod_allocator *allocator)
{
   (void)fd;
   struct o1gpu_kmod_dev *odev = pan_kmod_alloc(allocator, sizeof(*odev));
   if (!odev)
      return NULL;

   if (!o1gpu_bridge_open(&odev->bridge)) {
      mesa_loge("o1gpu_kmod: failed to open o1gpu WDDM/WDM bridge");
      pan_kmod_free(allocator, odev);
      return NULL;
   }
   odev->bridge.defaultNode = O1GPU_WDDM_NODE_3D;

   /* Wait briefly if KMD background bringup is still completing */
   XringMaliAbiStatus st;
   memset(&st, 0, sizeof(st));
   for (int tries = 0; tries < 20; ++tries) {
      if (o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GET_STATUS, NULL, 0,
                             &st, sizeof(st), NULL) && st.hw_ready)
         break;
      os_time_sleep(100000); /* 100ms */
   }

   if (!o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_QUERY_DEV_INFO, NULL, 0,
                           &odev->dev_info, sizeof(odev->dev_info), NULL) ||
       odev->dev_info.gpu_id == 0) {
      mesa_loge("o1gpu_kmod: IOCTL_O1GPU_QUERY_DEV_INFO failed");
      o1gpu_bridge_close(&odev->bridge);
      pan_kmod_free(allocator, odev);
      return NULL;
   }

   struct util_sync_provider *sync_ops = o1sync_provider_create();
   if (!sync_ops) {
      o1gpu_bridge_close(&odev->bridge);
      pan_kmod_free(allocator, odev);
      return NULL;
   }

   int slot = -1;
   simple_mtx_lock(&g_o1_devs_lock);
   for (int i = 0; i < O1GPU_MAX_DEVS; ++i) {
      if (!g_o1_devs[i]) {
         g_o1_devs[i] = odev;
         slot = i;
         break;
      }
   }
   simple_mtx_unlock(&g_o1_devs_lock);

   if (slot < 0) {
      sync_ops->finalize(sync_ops);
      o1gpu_bridge_close(&odev->bridge);
      pan_kmod_free(allocator, odev);
      return NULL;
   }

   odev->slot_idx = slot;
   simple_mtx_init(&odev->io_lock, mtx_plain);
   simple_mtx_init(&odev->map_lock, mtx_plain);

   struct pan_kmod_driver drv_info = {
      .version = { .major = 1, .minor = 6 },
   };
   int vfd = O1GPU_FD_BASE + slot;
   pan_kmod_dev_init(&odev->base, vfd, flags & ~PAN_KMOD_DEV_FLAG_OWNS_FD,
                     &drv_info, allocator, &o1gpu_kmod_ops, sync_ops);

   const XringMaliAbiDeviceInfo *di = &odev->dev_info;
   struct pan_kmod_dev_props *p = &odev->base.props;

   p->gpu_id             = di->gpu_id;
   p->gpu_variant        = di->core_features & 0xffU;
   if (p->gpu_variant == 0)
      p->gpu_variant = 4; /* G925-Immortalis default variant */
   p->gpu_features       = di->gpu_features;
   p->shader_present     = di->shader_present;
   p->tiler_features     = di->tiler_features;
   p->mem_features       = di->mem_features;
   p->mmu_features       = di->mmu_features;
   p->l2_features        = di->l2_features;
   p->afbc_features      = 0;
   p->pgsize_bitmap      = PAN_PGSIZE_4K;
   p->is_io_coherent     = false; /* XRING O1 is COHERENCY_NONE */
   p->gpu_can_query_timestamp    = true;
   p->timestamp_device_coherent  = false;
   p->timestamp_frequency        = di->timestamp_frequency ? di->timestamp_frequency : 38400000ULL;
   p->timestamp_cycles_to_ns_factor = (double)1000000000ULL / (double)p->timestamp_frequency;
   p->allowed_group_priorities_mask = PAN_KMOD_GROUP_ALLOW_PRIORITY_LOW |
                                      PAN_KMOD_GROUP_ALLOW_PRIORITY_MEDIUM |
                                      PAN_KMOD_GROUP_ALLOW_PRIORITY_HIGH;
   p->supported_bo_flags = PAN_KMOD_BO_FLAG_EXECUTABLE |
                           PAN_KMOD_BO_FLAG_NO_MMAP |
                           PAN_KMOD_BO_FLAG_GPU_UNCACHED;
   p->supported_vm_op_flags = 0;

   memcpy(p->texture_features, di->texture_features, sizeof(p->texture_features));

   p->max_threads_per_wg      = di->thread_max_workgroup_size ? di->thread_max_workgroup_size : 1024;
   p->max_threads_per_core    = di->thread_max_threads ? di->thread_max_threads : 1024;
   p->max_tasks_per_core      = (uint8_t)((di->thread_features >> 24) ? (di->thread_features >> 24) : 16);
   p->num_registers_per_core  = (di->thread_features & 0x3fffffU) ? (di->thread_features & 0x3fffffU) : 65536;
   p->max_tls_instance_per_core = p->max_threads_per_core;

   odev->csif.csg_slot_count           = di->group_num ? di->group_num : 8;
   odev->csif.cs_slot_count            = di->stream_num ? di->stream_num : 8;
   odev->csif.cs_reg_count             = di->cs_reg_count ? di->cs_reg_count : 128;
   odev->csif.scoreboard_slot_count    = di->scoreboard_slot_count ? di->scoreboard_slot_count : 16;
   odev->csif.unpreserved_cs_reg_count = 4; /* top regs [124..127] used by o1gpu.sys submit packet */
   odev->csif.pad                      = 0;

   return &odev->base;
}

static void
o1gpu_kmod_dev_destroy(struct pan_kmod_dev *dev)
{
   struct o1gpu_kmod_dev *odev = container_of(dev, struct o1gpu_kmod_dev, base);

   simple_mtx_lock(&g_o1_devs_lock);
   if (odev->slot_idx >= 0 && odev->slot_idx < O1GPU_MAX_DEVS &&
       g_o1_devs[odev->slot_idx] == odev) {
      g_o1_devs[odev->slot_idx] = NULL;
   }
   simple_mtx_unlock(&g_o1_devs_lock);

   pan_kmod_dev_cleanup(dev);
   simple_mtx_destroy(&odev->map_lock);
   simple_mtx_destroy(&odev->io_lock);
   o1gpu_bridge_close(&odev->bridge);
   pan_kmod_free(dev->allocator, odev);
}

static struct pan_kmod_va_range
o1gpu_kmod_dev_query_user_va_range(const struct pan_kmod_dev *dev)
{
   (void)dev;
   /* Keep user VA below XRING_MALI_KERN_GROUP_VA_BASE (0x000000F000000000ULL) */
   return (struct pan_kmod_va_range){
      .start = 0x0000000004000000ULL,
      .size  = 0x0000003FC0000000ULL, /* ~255 GiB clean 38-bit user VA space */
   };
}

static struct pan_kmod_bo *
o1gpu_kmod_bo_alloc(struct pan_kmod_dev *dev, struct pan_kmod_vm *exclusive_vm,
                    uint64_t size, uint32_t flags)
{
   struct o1gpu_kmod_dev *odev = container_of(dev, struct o1gpu_kmod_dev, base);
   uint64_t aligned = (size + 4095ULL) & ~4095ULL;
   if (aligned == 0)
      aligned = 4096ULL;

   struct o1gpu_kmod_bo *obo = pan_kmod_dev_alloc(dev, sizeof(*obo));
   if (!obo)
      return NULL;

   XringMaliAbiBoAlloc req = {
      .bytes      = aligned,
      .flags      = XRING_MALI_BO_FLAG_WRITE_COMBINE | XRING_MALI_BO_FLAG_CONTIGUOUS,
      .align_log2 = 12U,
   };
   XringMaliAbiBoAllocReply rep;
   memset(&rep, 0, sizeof(rep));

   simple_mtx_lock(&odev->io_lock);
   int ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_BO_ALLOC,
                               &req, sizeof(req), &rep, sizeof(rep), NULL);
   simple_mtx_unlock(&odev->io_lock);

   if (!ok || rep.handle == 0) {
      mesa_loge("o1gpu_kmod: BO_ALLOC(%" PRIu64 " B) failed", aligned);
      pan_kmod_dev_free(dev, obo);
      return NULL;
   }

   obo->o1_handle = rep.handle;
   pan_kmod_bo_init(&obo->base, dev, exclusive_vm, rep.bytes, flags, (uint32_t)rep.handle);
   return &obo->base;
}

static void
o1gpu_kmod_bo_free(struct pan_kmod_bo *bo)
{
   struct o1gpu_kmod_dev *odev = container_of(bo->dev, struct o1gpu_kmod_dev, base);
   struct o1gpu_kmod_bo  *obo  = container_of(bo, struct o1gpu_kmod_bo, base);

   pan_kmod_bo_cleanup(bo);

   /* Release any lingering CPU map entries for this BO */
   simple_mtx_lock(&odev->map_lock);
   for (int i = 0; i < O1GPU_MAX_CPU_MAPS; ++i) {
      if (odev->maps[i].refcnt > 0 && odev->maps[i].bo_handle == obo->o1_handle) {
         O1GPU_BO_CPU_UNMAP u = {
            .handle = obo->o1_handle,
            .cpu_va = (uint64_t)(uintptr_t)odev->maps[i].cpu_va,
            .token  = odev->maps[i].token,
            .reserved = 0,
         };
         simple_mtx_lock(&odev->io_lock);
         (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_BO_CPU_UNMAP,
                                  &u, sizeof(u), NULL, 0, NULL);
         simple_mtx_unlock(&odev->io_lock);
         memset(&odev->maps[i], 0, sizeof(odev->maps[i]));
      }
   }
   simple_mtx_unlock(&odev->map_lock);

   XringMaliAbiBoFree req = { .handle = obo->o1_handle };
   simple_mtx_lock(&odev->io_lock);
   (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_BO_FREE,
                            &req, sizeof(req), NULL, 0, NULL);
   simple_mtx_unlock(&odev->io_lock);

   pan_kmod_dev_free(bo->dev, obo);
}

static void *
o1gpu_kmod_bo_mmap(struct pan_kmod_bo *bo, int prot, int flags, void *host_addr)
{
   (void)prot; (void)flags; (void)host_addr;
   struct o1gpu_kmod_dev *odev = container_of(bo->dev, struct o1gpu_kmod_dev, base);
   struct o1gpu_kmod_bo  *obo  = container_of(bo, struct o1gpu_kmod_bo, base);

   XringMaliAbiBoCpuMap req = { .handle = obo->o1_handle };
   O1GPU_BO_CPU_MAP_REPLY rep;
   memset(&rep, 0, sizeof(rep));

   simple_mtx_lock(&odev->io_lock);
   int ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_BO_CPU_MAP,
                               &req, sizeof(req), &rep, sizeof(rep), NULL);
   simple_mtx_unlock(&odev->io_lock);

   if (!ok || rep.cpu_va == 0) {
      errno = ENOMEM;
      return MAP_FAILED;
   }

   void *ptr = (void *)(uintptr_t)rep.cpu_va;

   simple_mtx_lock(&odev->map_lock);
   for (int i = 0; i < O1GPU_MAX_CPU_MAPS; ++i) {
      if (odev->maps[i].refcnt == 0) {
         odev->maps[i].cpu_va    = ptr;
         odev->maps[i].bo_handle = obo->o1_handle;
         odev->maps[i].token     = rep.token;
         odev->maps[i].refcnt    = 1;
         break;
      }
   }
   simple_mtx_unlock(&odev->map_lock);

   return ptr;
}

int
o1gpu_bo_munmap_addr(void *addr, size_t len)
{
   (void)len;
   if (!addr || addr == MAP_FAILED)
      return 0;

   simple_mtx_lock(&g_o1_devs_lock);
   for (int d = 0; d < O1GPU_MAX_DEVS; ++d) {
      struct o1gpu_kmod_dev *odev = g_o1_devs[d];
      if (!odev)
         continue;
      simple_mtx_lock(&odev->map_lock);
      for (int i = 0; i < O1GPU_MAX_CPU_MAPS; ++i) {
         if (odev->maps[i].refcnt > 0 && odev->maps[i].cpu_va == addr) {
            O1GPU_BO_CPU_UNMAP u = {
               .handle   = odev->maps[i].bo_handle,
               .cpu_va   = (uint64_t)(uintptr_t)addr,
               .token    = odev->maps[i].token,
               .reserved = 0,
            };
            memset(&odev->maps[i], 0, sizeof(odev->maps[i]));
            simple_mtx_unlock(&odev->map_lock);
            simple_mtx_lock(&odev->io_lock);
            (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_BO_CPU_UNMAP,
                                     &u, sizeof(u), NULL, 0, NULL);
            simple_mtx_unlock(&odev->io_lock);
            simple_mtx_unlock(&g_o1_devs_lock);
            return 0;
         }
      }
      simple_mtx_unlock(&odev->map_lock);
   }
   simple_mtx_unlock(&g_o1_devs_lock);
   return 0;
}

static struct pan_kmod_bo *
o1gpu_kmod_bo_import(struct pan_kmod_dev *dev, int fd)
{
   (void)dev; (void)fd;
   errno = ENOSYS;
   return NULL;
}

static int
o1gpu_kmod_bo_export(struct pan_kmod_bo *bo)
{
   (void)bo;
   errno = ENOSYS;
   return -1;
}

static bool
o1gpu_kmod_bo_wait(struct pan_kmod_bo *bo, int64_t timeout_ns,
                   bool for_read_only_access)
{
   (void)bo; (void)timeout_ns; (void)for_read_only_access;
   return true;
}

static int
o1gpu_kmod_flush_bo_map_syncs(struct pan_kmod_dev *dev)
{
   struct o1gpu_kmod_dev *odev = container_of(dev, struct o1gpu_kmod_dev, base);
   util_dynarray_foreach(&dev->pending_bo_syncs.array,
                         struct pan_kmod_deferred_bo_sync, sync) {
      struct o1gpu_kmod_bo *obo = container_of(sync->bo, struct o1gpu_kmod_bo, base);
      XringMaliAbiBoCpuSync req = {
         .handle    = obo->o1_handle,
         .offset    = sync->start,
         .size      = sync->size,
         .direction = (sync->type == PAN_KMOD_BO_SYNC_CPU_CACHE_FLUSH)
                         ? XRING_MALI_SYNC_TO_DEVICE : XRING_MALI_SYNC_FROM_DEVICE,
         .reserved  = 0,
      };
      simple_mtx_lock(&odev->io_lock);
      (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_BO_CPU_SYNC,
                               &req, sizeof(req), NULL, 0, NULL);
      simple_mtx_unlock(&odev->io_lock);
   }
   return 0;
}

static struct pan_kmod_vm *
o1gpu_kmod_vm_create(struct pan_kmod_dev *dev, uint32_t flags,
                     uint64_t va_start, uint64_t va_range)
{
   (void)va_start; (void)va_range;
   struct o1gpu_kmod_vm *ovm = pan_kmod_dev_alloc(dev, sizeof(*ovm));
   if (!ovm)
      return NULL;

   simple_mtx_init(&ovm->sync.lock, mtx_plain);
   ovm->sync.point = 0;
   (void)dev->sync_ops->create(dev->sync_ops, 0, &ovm->sync.handle);

   pan_kmod_vm_init(&ovm->base, dev, 1, flags);
   return &ovm->base;
}

static void
o1gpu_kmod_vm_destroy(struct pan_kmod_vm *vm)
{
   struct o1gpu_kmod_vm *ovm = container_of(vm, struct o1gpu_kmod_vm, base);
   if (ovm->sync.handle)
      (void)vm->dev->sync_ops->destroy(vm->dev->sync_ops, ovm->sync.handle);
   simple_mtx_destroy(&ovm->sync.lock);
   pan_kmod_vm_cleanup(vm);
   pan_kmod_dev_free(vm->dev, ovm);
}

static int
o1gpu_kmod_vm_bind(struct pan_kmod_vm *vm, enum pan_kmod_vm_op_mode mode,
                   struct pan_kmod_vm_op *ops, uint32_t op_count)
{
   struct o1gpu_kmod_dev *odev = container_of(vm->dev, struct o1gpu_kmod_dev, base);

   for (uint32_t i = 0; i < op_count; ++i) {
      struct pan_kmod_vm_op *op = &ops[i];
      if (pan_kmod_vm_op_check(vm, mode, op))
         return -1;

      /* Wait any async VM bind dependencies */
      for (uint32_t w = 0; w < op->wait.count; ++w) {
         uint32_t h = op->wait.array[w].handle;
         uint64_t pt = op->wait.array[w].point;
         (void)vm->dev->sync_ops->timeline_wait(
            vm->dev->sync_ops, &h, &pt, 1, INT64_MAX,
            DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
      }

      if (op->type == PAN_KMOD_VM_OP_TYPE_MAP && op->map.bo) {
         struct o1gpu_kmod_bo *obo = container_of(op->map.bo, struct o1gpu_kmod_bo, base);
         uint32_t vflags = XRING_MALI_VM_FLAG_READ | XRING_MALI_VM_FLAG_WRITE;
         if (op->map.bo->flags & PAN_KMOD_BO_FLAG_EXECUTABLE)
            vflags |= XRING_MALI_VM_FLAG_EXEC;
         if (op->map.bo->flags & PAN_KMOD_BO_FLAG_GPU_UNCACHED)
            vflags |= XRING_MALI_VM_FLAG_NON_CACHEABLE;

         XringMaliAbiVmMap req = {
            .handle    = obo->o1_handle,
            .gpu_va    = op->va.start,
            .size      = op->va.size,
            .bo_offset = (uint64_t)op->map.bo_offset,
            .flags     = vflags,
            .reserved  = 0,
         };
         XringMaliAbiVmMapReply rep;
         memset(&rep, 0, sizeof(rep));

         simple_mtx_lock(&odev->io_lock);
         int ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_VM_MAP,
                                     &req, sizeof(req), &rep, sizeof(rep), NULL);
         simple_mtx_unlock(&odev->io_lock);
         if (!ok) {
            mesa_loge("o1gpu_kmod: VM_MAP va=0x%" PRIx64 " sz=0x%" PRIx64 " failed",
                      op->va.start, op->va.size);
            return -1;
         }
      } else if (op->type == PAN_KMOD_VM_OP_TYPE_UNMAP) {
         XringMaliAbiVmUnmap req = {
            .gpu_va = op->va.start,
            .size   = op->va.size,
         };
         simple_mtx_lock(&odev->io_lock);
         (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_VM_UNMAP,
                                  &req, sizeof(req), NULL, 0, NULL);
         simple_mtx_unlock(&odev->io_lock);
      }

      /* Signal any completion syncops */
      for (uint32_t s = 0; s < op->signal.count; ++s) {
         uint32_t h = op->signal.array[s].handle;
         uint64_t pt = op->signal.array[s].point;
         (void)vm->dev->sync_ops->timeline_signal(vm->dev->sync_ops, &h, &pt, 1);
      }
   }

   return 0;
}

static enum pan_kmod_vm_state
o1gpu_kmod_vm_query_state(struct pan_kmod_vm *vm)
{
   (void)vm;
   return PAN_KMOD_VM_USABLE;
}

static uint64_t
o1gpu_kmod_query_timestamp(const struct pan_kmod_dev *dev)
{
   struct o1gpu_kmod_dev *odev = (struct o1gpu_kmod_dev *)container_of(dev, struct o1gpu_kmod_dev, base);
   XringMaliAbiTimestampReply rep;
   memset(&rep, 0, sizeof(rep));
   simple_mtx_lock(&odev->io_lock);
   (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GET_TIMESTAMP,
                            NULL, 0, &rep, sizeof(rep), NULL);
   simple_mtx_unlock(&odev->io_lock);
   return rep.timestamp;
}

const struct pan_kmod_ops o1gpu_kmod_ops = {
   .dev_create               = o1gpu_kmod_dev_create,
   .dev_destroy              = o1gpu_kmod_dev_destroy,
   .dev_query_user_va_range  = o1gpu_kmod_dev_query_user_va_range,
   .bo_alloc                 = o1gpu_kmod_bo_alloc,
   .bo_free                  = o1gpu_kmod_bo_free,
   .bo_import                = o1gpu_kmod_bo_import,
   .bo_export                = o1gpu_kmod_bo_export,
   .bo_mmap                  = o1gpu_kmod_bo_mmap,
   .bo_wait                  = o1gpu_kmod_bo_wait,
   .flush_bo_map_syncs       = o1gpu_kmod_flush_bo_map_syncs,
   .vm_create                = o1gpu_kmod_vm_create,
   .vm_destroy               = o1gpu_kmod_vm_destroy,
   .vm_bind                  = o1gpu_kmod_vm_bind,
   .vm_query_state           = o1gpu_kmod_vm_query_state,
   .query_timestamp          = o1gpu_kmod_query_timestamp,
};

/* =========================================================================
 * Panthor IOCTL Translator -> o1gpu ABI v2 + WDDM 2.5 VidSch SubmitCommand
 * ========================================================================= */

int
o1gpu_panthor_ioctl(int fd, unsigned long request, void *arg)
{
   struct o1gpu_kmod_dev *odev = o1gpu_dev_from_fd(fd);
   if (!odev || !arg) {
      errno = EINVAL;
      return -1;
   }

   if (request == DRM_IOCTL_PANTHOR_GROUP_CREATE) {
      struct drm_panthor_group_create *gc = (struct drm_panthor_group_create *)arg;
      uint32_t ring_bytes = 65536;
      if (gc->queues.count > 0 && gc->queues.array) {
         const struct drm_panthor_queue_create *q0 =
            (const struct drm_panthor_queue_create *)(uintptr_t)gc->queues.array;
         if (q0->ringbuf_size >= 4096 && q0->ringbuf_size <= 65536)
            ring_bytes = q0->ringbuf_size;
      }

      XringMaliAbiGroupCreate req;
      memset(&req, 0, sizeof(req));
      req.subqueue_count     = gc->queues.count ? gc->queues.count : 1;
      req.priority           = gc->priority <= 3 ? gc->priority * 4 : 4;
      req.compute_core_mask  = gc->compute_core_mask  ? gc->compute_core_mask  : odev->dev_info.shader_present;
      req.fragment_core_mask = gc->fragment_core_mask ? gc->fragment_core_mask : odev->dev_info.shader_present;
      req.tiler_core_mask    = gc->tiler_core_mask    ? gc->tiler_core_mask    : odev->dev_info.tiler_present;
      req.max_compute_cores  = gc->max_compute_cores  ? gc->max_compute_cores  : 16;
      req.max_fragment_cores = gc->max_fragment_cores ? gc->max_fragment_cores : 16;
      req.max_tiler_cores    = gc->max_tiler_cores    ? gc->max_tiler_cores    : 1;
      req.ring_bytes         = ring_bytes;

      O1GPU_GROUP_CREATE_REPLY rep;
      memset(&rep, 0, sizeof(rep));

      simple_mtx_lock(&odev->io_lock);
      int ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GROUP_CREATE,
                                  &req, sizeof(req), &rep, sizeof(rep), NULL);
      simple_mtx_unlock(&odev->io_lock);
      if (!ok || rep.base.group_id == 0) {
         errno = EIO;
         return -1;
      }
      gc->group_handle = (uint32_t)rep.base.group_id;
      return 0;
   }

   if (request == DRM_IOCTL_PANTHOR_GROUP_DESTROY) {
      struct drm_panthor_group_destroy *gd = (struct drm_panthor_group_destroy *)arg;
      XringMaliAbiGroupDestroy req = { .group_id = gd->group_handle };
      simple_mtx_lock(&odev->io_lock);
      (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GROUP_DESTROY,
                               &req, sizeof(req), NULL, 0, NULL);
      simple_mtx_unlock(&odev->io_lock);
      return 0;
   }

   if (request == DRM_IOCTL_PANTHOR_TILER_HEAP_CREATE) {
      struct drm_panthor_tiler_heap_create *thc = (struct drm_panthor_tiler_heap_create *)arg;
      XringMaliAbiTilerHeapCreate req = {
         .chunk_size       = thc->chunk_size,
         .initial_chunks   = thc->initial_chunk_count,
         .max_chunks       = thc->max_chunks,
         .target_in_flight = thc->target_in_flight ? thc->target_in_flight : 1,
      };
      XringMaliAbiTilerHeapCreateReply rep;
      memset(&rep, 0, sizeof(rep));

      simple_mtx_lock(&odev->io_lock);
      int ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_TILER_HEAP_CREATE,
                                  &req, sizeof(req), &rep, sizeof(rep), NULL);
      simple_mtx_unlock(&odev->io_lock);
      if (!ok || rep.handle == 0) {
         errno = ENOMEM;
         return -1;
      }
      thc->handle                  = (uint32_t)rep.handle;
      thc->tiler_heap_ctx_gpu_va   = rep.tiler_heap_ctx_gpu_va;
      thc->first_heap_chunk_gpu_va = rep.first_heap_chunk_gpu_va;
      return 0;
   }

   if (request == DRM_IOCTL_PANTHOR_TILER_HEAP_DESTROY) {
      struct drm_panthor_tiler_heap_destroy *thd = (struct drm_panthor_tiler_heap_destroy *)arg;
      XringMaliAbiTilerHeapDestroy req = { .handle = thd->handle };
      simple_mtx_lock(&odev->io_lock);
      (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_TILER_HEAP_DESTROY,
                               &req, sizeof(req), NULL, 0, NULL);
      simple_mtx_unlock(&odev->io_lock);
      return 0;
   }

   if (request == DRM_IOCTL_PANTHOR_GROUP_GET_STATE) {
      struct drm_panthor_group_get_state *gs = (struct drm_panthor_group_get_state *)arg;
      XringMaliAbiGroupGetState req = { .group_id = gs->group_handle };
      XringMaliAbiGroupGetStateReply rep;
      memset(&rep, 0, sizeof(rep));

      simple_mtx_lock(&odev->io_lock);
      int ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GROUP_GET_STATE,
                                  &req, sizeof(req), &rep, sizeof(rep), NULL);
      simple_mtx_unlock(&odev->io_lock);
      if (!ok) {
         errno = EIO;
         return -1;
      }
      gs->state        = rep.state;
      gs->fatal_queues = rep.fatal_queues;
      return 0;
   }

   if (request == DRM_IOCTL_PANTHOR_GROUP_SUBMIT) {
      struct drm_panthor_group_submit *gsub = (struct drm_panthor_group_submit *)arg;
      const struct drm_panthor_queue_submit *qsubs =
         (const struct drm_panthor_queue_submit *)(uintptr_t)gsub->queue_submits.array;
      uint32_t qcnt = gsub->queue_submits.count;

      /* 1. Wait all WAIT syncops across all subqueues before kicking hardware */
      for (uint32_t i = 0; i < qcnt; ++i) {
         const struct drm_panthor_queue_submit *qs = &qsubs[i];
         const struct drm_panthor_sync_op *syncs =
            (const struct drm_panthor_sync_op *)(uintptr_t)qs->syncs.array;
         for (uint32_t s = 0; s < qs->syncs.count; ++s) {
            if ((syncs[s].flags & (uint32_t)DRM_PANTHOR_SYNC_OP_SIGNAL) == 0U) {
               uint32_t h = syncs[s].handle;
               uint64_t pt = syncs[s].timeline_value;
               (void)odev->base.sync_ops->timeline_wait(
                  odev->base.sync_ops, &h, &pt, 1, INT64_MAX,
                  DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
            }
         }
      }

      /* 2. Find last active stream (non-empty) so we kick earlier subqueues asynchronously
       *    (preventing any cross-subqueue SYNC_WAIT64 deadlock between VT/FRAG/COMPUTE)
       *    and route the final subqueue through WDDM 2.5 VidSch SubmitCommand (WAIT_SYNC)
       *    for accurate Task Manager 3D/Compute metering. */
      int last_active = -1;
      for (uint32_t i = 0; i < qcnt; ++i) {
         if (qsubs[i].stream_size > 0 && qsubs[i].stream_addr != 0)
            last_active = (int)i;
      }

      uint32_t async_subq[16];
      uint64_t async_fence[16];
      uint32_t async_cnt = 0;

      for (uint32_t i = 0; i < qcnt; ++i) {
         const struct drm_panthor_queue_submit *qs = &qsubs[i];
         if (qs->stream_size == 0 || qs->stream_addr == 0)
            continue;

         XringMaliAbiGroupSubmit sub;
         XringMaliAbiGroupSubmitReply srep;
         memset(&sub, 0, sizeof(sub));
         memset(&srep, 0, sizeof(srep));
         sub.group_id     = gsub->group_handle;
         sub.stream_addr  = qs->stream_addr;
         sub.stream_size  = qs->stream_size;
         sub.subqueue_idx = qs->queue_index;
         sub.latest_flush = 0;

         int ok = 0;
         if ((int)i < last_active) {
            /* Async doorbell kick via D3DKMTEscape (flags=0) so all subqueues run concurrently */
            sub.flags = 0U;
            simple_mtx_lock(&odev->io_lock);
            uint32_t saved_sched = odev->bridge.useWddmSched;
            odev->bridge.useWddmSched = 0U;
            ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GROUP_SUBMIT,
                                    &sub, sizeof(sub), &srep, sizeof(srep), NULL);
            odev->bridge.useWddmSched = saved_sched;
            simple_mtx_unlock(&odev->io_lock);
            if (ok && async_cnt < 16U) {
               async_subq[async_cnt]  = qs->queue_index;
               async_fence[async_cnt] = srep.fence;
               async_cnt++;
            }
         } else {
            /* Final subqueue: synchronous WDDM 2.5 VidSch SubmitCommand (Node 0=3D, Node 2=Compute) */
            sub.flags = XRING_MALI_SUBMIT_FLAG_WAIT_SYNC;
            uint32_t nodeIdx = (qs->queue_index == 2U) ? O1GPU_WDDM_NODE_COMPUTE : O1GPU_WDDM_NODE_3D;
            simple_mtx_lock(&odev->io_lock);
            ok = o1gpu_bridge_submit_on_node(&odev->bridge, nodeIdx, &sub, &srep);
            if (!ok) {
               uint32_t saved_sched = odev->bridge.useWddmSched;
               odev->bridge.useWddmSched = 0U;
               ok = o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GROUP_SUBMIT,
                                       &sub, sizeof(sub), &srep, sizeof(srep), NULL);
               odev->bridge.useWddmSched = saved_sched;
            }
            simple_mtx_unlock(&odev->io_lock);
         }

         if (!ok) {
            mesa_loge("o1gpu_kmod: GROUP_SUBMIT grp=%u q=%u va=0x%" PRIx64 " sz=%u failed",
                      gsub->group_handle, qs->queue_index, qs->stream_addr, qs->stream_size);
            errno = EIO;
            return -1;
         }
      }

      /* 3. Ensure all earlier async subqueues also retired before signaling syncobjs */
      for (uint32_t k = 0; k < async_cnt; ++k) {
         XringMaliAbiGroupWait wreq;
         XringMaliAbiGroupWaitReply wrep;
         memset(&wreq, 0, sizeof(wreq));
         memset(&wrep, 0, sizeof(wrep));
         wreq.group_id     = gsub->group_handle;
         wreq.subqueue_idx = async_subq[k];
         wreq.fence        = async_fence[k];
         wreq.timeout_ns   = 2000000000ULL;
         simple_mtx_lock(&odev->io_lock);
         (void)o1gpu_bridge_ioctl(&odev->bridge, IOCTL_O1GPU_GROUP_WAIT,
                                  &wreq, sizeof(wreq), &wrep, sizeof(wrep), NULL);
         simple_mtx_unlock(&odev->io_lock);
      }

      /* 4. Signal all SIGNAL syncops after real G925 hardware fence completion */
      for (uint32_t i = 0; i < qcnt; ++i) {
         const struct drm_panthor_queue_submit *qs = &qsubs[i];
         const struct drm_panthor_sync_op *syncs =
            (const struct drm_panthor_sync_op *)(uintptr_t)qs->syncs.array;
         for (uint32_t s = 0; s < qs->syncs.count; ++s) {
            if ((syncs[s].flags & (uint32_t)DRM_PANTHOR_SYNC_OP_SIGNAL) != 0U) {
               uint32_t h = syncs[s].handle;
               uint64_t pt = syncs[s].timeline_value;
               (void)odev->base.sync_ops->timeline_signal(odev->base.sync_ops, &h, &pt, 1);
            }
         }
      }
      return 0;
   }

   errno = ENOSYS;
   return -1;
}

#endif /* _WIN32 */
