/* C5(b): OLD RFOM_MOVIE_LFC repeats (rsx_d3d12_backend.c movie_lfc_cancel / _schedule / _present /
 * _fire, 3004-3180) for the CE Vulkan present.
 *
 * Below the VRR range (48 Hz) the display doubles or triples frames on its own (or the driver's LFC
 * does not engage) and 30 fps movies judder. On the VRR movie path (r1_lfc_vrr: v-sync off, no FIFO
 * chain, tearing presents, a movie on screen and C5(c)'s pace active, i.e. rfom_movie_lfc_count >= 2)
 * each movie frame is presented k times, the repeats evenly spaced at t0 + i * period / k. The final
 * frame (after FSR, FXAA, the area / HDR and grade passes) is blitted once more into a kept image the
 * size and format of the swap chain; a repeat copies it to the next swap chain image and presents it
 * (no screenshot, frame-time sample or profiler frame: it is not a new frame). CE presents from the
 * thread that walks the command buffer, so the repeats run there too: its idle wait in main.cpp
 * wakes for them (r1_movie_lfc_wait_us / r1_movie_lfc_tick). Any real present cancels the repeats
 * still pending; a repeat more than half a slot late is dropped with the rest of its frame's.
 * RFOM_MOVIE_LFC=0 (OLD) turns LFC off (and C5(c)'s pace with it), =N presents each frame N times;
 * RFOM_MOVIE_LFC_REPEATS=0 turns only the repeats off. OLD's 5 s "movie LFC" stats line
 * (PORT_STATS_LOG) is not ported. */
#ifndef R1_MOVIE_LFC_H
#define R1_MOVIE_LFC_H
#include <stdlib.h>
#include <stdio.h>
#include "../../rfom_movie_pace.h"

typedef struct {
    int init, on;           /* RFOM_MOVIE_LFC_REPEATS (default 1) */
    int k, i, left;         /* presents per frame, the next repeat (1..k-1), repeats still pending */
    double t0_us, per_us;   /* this frame's real present, the period its repeats use */
    int running, said_k, said_n;
    unsigned reps, drops, lost;
} r1_movie_lfc_state;

static void r1_movie_lfc_init(r1_movie_lfc_state* s, const char* rep)
{
    s->init = 1;
    s->on = (rep && *rep) ? (atoi(rep) != 0) : 1;
    s->said_k = -1;
}

/* Pending repeats not presented (OLD movie_lfc_cancel). */
static void r1_movie_lfc_cancel(r1_movie_lfc_state* s)
{
    if (s->left > 0) s->lost += (unsigned)s->left;
    s->left = 0;
}

/* After every real present (OLD movie_lfc_after_present + movie_lfc_schedule). movie = it went out
 * on the VRR movie path, kept = its frame is in the kept image, t0 = its present time (us), per = the
 * movie period estimate (0 = none yet), hz = the display's refresh rate (0 unknown), env =
 * RFOM_MOVIE_LFC (-1 auto). Returns k, the presents scheduled for this frame (1 = no repeats). */
static int r1_movie_lfc_schedule(r1_movie_lfc_state* s, int movie, int kept, double t0, double per,
                                 double hz, int env)
{
    r1_movie_lfc_cancel(s);
    if (!movie) {
        if (s->running && s->said_n < 32) {
            s->said_n++;
            fprintf(stderr, "[rsx engine/vulkan] movie LFC: movie ended, %u repeat presents, %u dropped (late), %u not presented\n",
                    s->reps, s->drops, s->lost);
        }
        s->running = 0; s->said_k = -1;
        s->reps = s->drops = s->lost = 0;
        return 1;
    }
    if (!s->on || !kept) return 1;
    if (!(per > 0.0)) per = RFOM_MOVIE_FRAME_US;
    const int k = rfom_movie_lfc_count(1e6 / per, hz, env);
    if (k != s->said_k && s->said_n < 32) {
        s->said_k = k; s->said_n++;
        if (k >= 2)
            fprintf(stderr, "[rsx engine/vulkan] movie LFC: %.2f fps movie, each frame presented %dx (%.1f presents/s, %.2f ms apart) "
                    "to stay inside the VRR range at %.2f Hz (%s; RFOM_MOVIE_LFC=0 = off, =N = N presents per frame)\n",
                    1e6 / per, k, k * 1e6 / per, per / k / 1000.0, hz, env > 0 ? "RFOM_MOVIE_LFC" : "auto");
        else
            fprintf(stderr, "[rsx engine/vulkan] movie LFC: not needed (%.2f fps movie at %.2f Hz)\n", 1e6 / per, hz);
    }
    if (k < 2) return 1;
    s->running = 1;
    s->t0_us = t0; s->per_us = per; s->k = k; s->i = 1; s->left = k - 1;
    return k;
}

/* us until the next repeat is due (0 = now), -1 = none pending. */
static long long r1_movie_lfc_wait(const r1_movie_lfc_state* s, double now)
{
    if (s->left <= 0) return -1;
    const double due = s->t0_us + s->per_us / s->k * s->i;
    return now < due ? (long long)(due - now) + 1 : 0;
}

/* OLD movie_lfc_fire's timing: 1 = present the repeat now, 0 = not yet (or none pending), -1 = too
 * late: it and the rest of the frame's repeats are dropped. */
static int r1_movie_lfc_take(r1_movie_lfc_state* s, double now)
{
    if (s->left <= 0) return 0;
    const int d = rfom_movie_lfc_due((long long)s->t0_us, (long long)now, s->per_us, s->k, s->i);
    if (d < 0) { s->drops += (unsigned)s->left; s->left = 0; }
    return d;
}

/* After a repeat (presented = 1) or a failed one (0). */
static void r1_movie_lfc_fired(r1_movie_lfc_state* s, int presented)
{
    if (presented) s->reps++; else s->lost++;
    s->i++;
    if (--s->left < 0) s->left = 0;
}

#ifdef R1_LFC_ENGINE
/* Included in rsx_vulkan_encode.inc before eng_submit, after C5(a)/(c) and C8. */
static r1_movie_lfc_state s_r1_lfc;
static u32 s_r1_lfc_obj;             /* the kept frame: swap chain size and format */
static int s_r1_lfc_kept;
static VkSemaphore s_r1_lfc_acq[2];
static u64 s_r1_lfc_acq_f[2], s_r1_lfc_f;
static u32 s_r1_lfc_n;

static int r1_lfc_vrr(void)
{
    return !s_vsync && !s_r1_movie_fifo && !s_r1_pds_fifo && s_r1_imm_ok && !s_r1_mvs.notear &&
           !rsx_present_pace_on() && s_r1_mpace.active && r1_movie_on_screen();
}

/* eng_submit, after the blit to the swap chain image (bl, part as there): the same blit into the
 * kept image. */
static void r1_lfc_keep(EngObj* src, const VkImageBlit* bl, int part)
{
    s_r1_lfc_kept = 0;
    if (!s_r1_lfc.init) r1_movie_lfc_init(&s_r1_lfc, getenv("RFOM_MOVIE_LFC_REPEATS"));
    if (!s_r1_lfc.on || !src) return;
    EngObj* r = eng_obj(s_r1_lfc_obj);
    if (!r || r->w != s_swap_ext.width || r->h != s_swap_ext.height || r->fmt != s_swap_fmt) {
        if (r) eng_obj_release(NULL, s_r1_lfc_obj);
        s_r1_lfc_obj = eng_image(OBJ_COLOR, s_swap_fmt, s_swap_ext.width, s_swap_ext.height, 1, 1,
                                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        r = eng_obj(s_r1_lfc_obj);
        if (!r) { s_r1_lfc_obj = 0; return; }
        r->gw = r->gh = 0;
    }
    obj_layout(r, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    bar_flush();
    if (part) {
        const VkClearColorValue black = { { 0.0f, 0.0f, 0.0f, 1.0f } };
        const VkImageSubresourceRange all = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(s_cmd, r->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
    }
    vkCmdBlitImage(s_cmd, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r->img,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, bl, VK_FILTER_LINEAR);
    s_r1_lfc_kept = 1;
}

/* eng_submit, after the real present (OLD movie_lfc_after_present): cancel the repeats pending and
 * schedule this frame's. */
static void r1_lfc_presented(VkResult pr)
{
    if (!s_r1_lfc.init) r1_movie_lfc_init(&s_r1_lfc, getenv("RFOM_MOVIE_LFC_REPEATS"));
    const int movie = r1_lfc_vrr();
    r1_movie_lfc_schedule(&s_r1_lfc, movie, s_r1_lfc_kept && pr == VK_SUCCESS, s_r1_mpace.prev_us,
                          s_r1_mpace.period_us, s_r1_mvs.per_us > 0.0 ? 1e6 / s_r1_mvs.per_us : 0.0,
                          s_r1_mpace.lfc_env);
    s_r1_lfc_kept = 0;
}

/* The repeat (OLD movie_lfc_present): the kept frame to the next swap chain image, presented. On the
 * aux command buffer (eng_readback waits for all work before it resets the pool). */
static int r1_lfc_present(void)
{
    EngObj* r = eng_obj(s_r1_lfc_obj);
    if (!s_ready || s_headless || !s_swap || !r || r->w != s_swap_ext.width || r->h != s_swap_ext.height ||
        r->fmt != s_swap_fmt || !s_aux_cmd)
        return 0;
    if (!s_r1_lfc_acq[0]) {
        VkSemaphoreCreateInfo ci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        if (vkCreateSemaphore(s_dev, &ci, NULL, &s_r1_lfc_acq[0]) != VK_SUCCESS) { s_r1_lfc_acq[0] = VK_NULL_HANDLE; return 0; }
        if (vkCreateSemaphore(s_dev, &ci, NULL, &s_r1_lfc_acq[1]) != VK_SUCCESS) {
            vkDestroySemaphore(s_dev, s_r1_lfc_acq[0], NULL); s_r1_lfc_acq[0] = s_r1_lfc_acq[1] = VK_NULL_HANDLE;
            return 0;
        }
    }
    const u32 a = s_r1_lfc_n & 1u;
    fence_wait(s_r1_lfc_acq_f[a]);   /* its last wait has run */
    u32 img = 0;
    const VkResult ar = vkAcquireNextImageKHR(s_dev, s_swap, 4000000ull, s_r1_lfc_acq[a], VK_NULL_HANDLE, &img);
    if (ar != VK_SUCCESS && ar != VK_SUBOPTIMAL_KHR) return 0;
    s_r1_lfc_n++;
    fence_wait(s_r1_lfc_f);
    vkResetCommandPool(s_dev, s_aux_pool, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(s_aux_cmd, &bi);
    VkCommandBuffer saved = s_cmd; s_cmd = s_aux_cmd;
    obj_layout(r, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkImageLayout sl = VK_IMAGE_LAYOUT_UNDEFINED;
    img_layout(s_swap_img[img], &sl, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    bar_flush();
    VkImageCopy c;
    memset(&c, 0, sizeof c);
    c.srcSubresource.aspectMask = c.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    c.srcSubresource.layerCount = c.dstSubresource.layerCount = 1;
    c.extent.width = r->w; c.extent.height = r->h; c.extent.depth = 1;
    vkCmdCopyImage(s_cmd, r->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s_swap_img[img],
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    img_layout(s_swap_img[img], &sl, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    bar_flush();
    s_cmd = saved;
    vkEndCommandBuffer(s_aux_cmd);
    const u64 f = ++s_fence_value;
    VkSemaphore sig[2] = { s_timeline, s_sem_done[img] };
    const u64 sigv[2] = { f, 0 };
    const u64 waitv = 0;
    VkTimelineSemaphoreSubmitInfo ts = { VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO };
    ts.signalSemaphoreValueCount = 2; ts.pSignalSemaphoreValues = sigv;
    ts.waitSemaphoreValueCount = 1; ts.pWaitSemaphoreValues = &waitv;
    VkPipelineStageFlags wstage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.pNext = &ts;
    si.waitSemaphoreCount = 1; si.pWaitSemaphores = &s_r1_lfc_acq[a]; si.pWaitDstStageMask = &wstage;
    si.commandBufferCount = 1; si.pCommandBuffers = &s_aux_cmd;
    si.signalSemaphoreCount = 2; si.pSignalSemaphores = sig;
    const VkResult sr = vkQueueSubmit(s_queue, 1, &si, VK_NULL_HANDLE);
    if (sr != VK_SUCCESS) {
        if (sr == VK_ERROR_DEVICE_LOST) s_ready = 0;
        return 0;
    }
    s_r1_lfc_f = s_r1_lfc_acq_f[a] = f;
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &s_sem_done[img];
    pi.swapchainCount = 1; pi.pSwapchains = &s_swap; pi.pImageIndices = &img;
    const VkResult pr = vkQueuePresentKHR(s_queue, &pi);
    r1_pds_after_present();   /* OLD pds_note_presents(1) */
    if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR) {
        vkDeviceWaitIdle(s_dev);
        eng_swapchain_create();
        r1_movie_lfc_cancel(&s_r1_lfc);
    }
    return pr == VK_SUCCESS || pr == VK_SUBOPTIMAL_KHR;
}

/* main.cpp's frame-clock idle wait, on the walker thread: us until the next repeat (-1 = none). */
long long r1_movie_lfc_wait_us(void)
{
    if (s_r1_lfc.left <= 0 || GetCurrentThreadId() != s_walker_tid) return -1;
    return r1_movie_lfc_wait(&s_r1_lfc, r1_movie_pace_now_us());
}

/* The same loop, each pass (OLD movie_lfc_fire): present the due repeat, or drop it when late or
 * the movie / the VRR path is gone. */
void r1_movie_lfc_tick(void)
{
    if (s_r1_lfc.left <= 0 || GetCurrentThreadId() != s_walker_tid) return;
    if (r1_movie_lfc_take(&s_r1_lfc, r1_movie_pace_now_us()) <= 0) return;
    if (!r1_lfc_vrr()) { r1_movie_lfc_cancel(&s_r1_lfc); return; }
    r1_movie_lfc_fired(&s_r1_lfc, r1_lfc_present());
}
#endif
#endif
