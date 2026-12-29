// One interval between headless presents. No extra submissions or fence waits.
#define R1_TRACE_COMPILED 1
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
enum { R1_EVENTS = 32768, R1_SAMPLES = 512, R1_POINTS = 9, R1_STRIDE = 16,
       R1_IMAGE_OFFSET = R1_SAMPLES * R1_POINTS * R1_STRIDE, R1_MAX_PIXELS = 1280 * 720 };
static struct {
    const char* op;
    u32 a, b, c;
} r1_events[R1_EVENTS];
static struct {
    u32 w, h, fmt, bytes;
} r1_samples[R1_SAMPLES];
static VkBuffer r1_buf;
static MemAlloc r1_mem;
static u32 r1_count, r1_used, r1_lost, r1_skipped, r1_draws;
static u32 r1_frame, r1_buffer, r1_target, r1_loc, r1_offset, r1_handle;
static u32 r1_image_bytes;
static u32 r1_blits;
static int r1_active, r1_started, r1_failed;

void r1_selected(u32 frame, u32 buffer, u32 target, u32 loc, u32 offset, u32 handle)
{
    if (!r1_active) return;
    r1_frame = frame; r1_buffer = buffer; r1_target = target;
    r1_loc = loc; r1_offset = offset; r1_handle = handle;
}

static void r1_arm(void)
{
    if (!s_headless || r1_started) return;
    r1_started = 1;
    r1_buf = make_buffer(R1_IMAGE_OFFSET + R1_MAX_PIXELS * 4,
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT, HOST_MEM, &r1_mem);
    if (r1_buf && mem_ptr(&r1_mem)) r1_active = 1;
    else fprintf(stderr, "[r1-pass] staging unavailable\n");
}

static void r1_note(const char* op, u32 a, u32 b, u32 c)
{
    if (!r1_active) return;
    if (r1_count >= R1_EVENTS - 1 && (r1_count == R1_EVENTS || strcmp(op,"present"))) {
        ++r1_lost;
        return;
    }
    r1_events[r1_count].op = op;
    r1_events[r1_count].a = a;
    r1_events[r1_count].b = b;
    r1_events[r1_count++].c = c;
}

static u32 r1_id(const EngObj* o) { return o ? (u32)(o - s_obj) + 1 : 0; }

void r1_selection(u32 mode, u32 loc, u32 offset)
{
    r1_note("selection",mode,loc,offset);
}

int r1_nv_active(void) { return r1_active; }

// Raw guest state, not an assertion that texture zero was sampled or the target written.
void r1_attempt(const char* outcome,u32 loc,u32 offset,u32 target,u32 fp,u32 tex,u32 enabled)
{
    const char* op = "unclassified";
    if (outcome) {
        if (!strcmp(outcome,"OK")) op = "issued";
        else if (!strcmp(outcome,"OK-fixed")) op = "issued-fixed";
        else if (!strncmp(outcome,"DROP-",5)) op = outcome + 5;
    }
    r1_note("guest",loc,offset,target);
    r1_note("program",fp,tex,enabled);
    r1_note(op,s_submit_seq,s_rec_count,r1_draws);
}

void r1_nv_record(const u32* fields, u32 src, u32 dst, u32 displays)
{
    static const char* names[] = {"nv3089","dma","pitch","size","scale","clip"};
    if (!r1_active) return;
    if (++r1_blits > 128) { ++r1_lost; return; }
    for (u32 i = 0; i < 6; ++i)
        r1_note(names[i],fields[i*3],fields[i*3+1],fields[i*3+2]);
    // The FIFO trigger can precede encoding of its source writer. Record the queue cursor.
    r1_note("owners",src == ~0u ? src : r1_id(eng_owner(src)),
                     dst == ~0u ? dst : r1_id(eng_owner(dst)),displays);
    r1_note("cursor",s_submit_seq,s_rec_count,r1_draws);
}

static void r1_draw(const EngRecord* r, EngObj* const* bound)
{
    if (!r1_active) return;
    r1_note("draw", ++r1_draws, r->pipeline, r->depth);
    for (u32 k = 0; k < r->nrt; ++k) r1_note("rt", r1_draws, k, r->rt[k]);
    for (u32 u = 0; u < 20; ++u) {
        const u32 requested = u < 16 ? r->tex[u] : r->vtex[u - 16];
        if (requested) r1_note("bind", u, requested, r1_id(bound[u]));
    }
}

static void r1_edge(const char* op, EngObj* src, EngObj* dst)
{
    r1_note(op, r1_id(src), r1_id(dst), r1_draws);
}

static void r1_sample(const char* op, EngObj* o, int final)
{
    if (!r1_active) return;
    if (final && (!o || o->fmt != VK_FORMAT_R8G8B8A8_UNORM ||
                  (u64)o->w * o->h > R1_MAX_PIXELS || r1_id(o) != r1_handle)) {
        r1_failed = 1;
        return;
    }
    // The HDR highlight plane has no TRANSFER_SRC usage.
    if (!o || !o->w || !o->h || o->layout == VK_IMAGE_LAYOUT_UNDEFINED ||
        o->fmt == VK_FORMAT_R32G32_UINT || o->fmt == VK_FORMAT_BC1_RGBA_UNORM_BLOCK ||
        o->fmt == VK_FORMAT_BC2_UNORM_BLOCK || o->fmt == VK_FORMAT_BC3_UNORM_BLOCK ||
        (o->kind != OBJ_COLOR && o->kind != OBJ_SNAPSHOT && o->kind != OBJ_DEPTH) ||
        r1_used >= R1_SAMPLES - !final || (!final && r1_count >= R1_EVENTS - 1)) {
        ++r1_skipped;
        return;
    }
    const u32 slot = r1_used++;
    const int depth = o->kind == OBJ_DEPTH;
    r1_samples[slot].w = o->w; r1_samples[slot].h = o->h;
    r1_samples[slot].fmt = o->fmt;
    r1_samples[slot].bytes = depth ? 4 : eng_bpp(o->fmt);
    r1_note(op, r1_id(o), slot, r1_draws);

    VkBufferImageCopy regions[R1_POINTS] = {0};
    for (u32 i = 0; i < R1_POINTS; ++i) {
        VkBufferImageCopy* c = &regions[i];
        c->bufferOffset = (slot * R1_POINTS + i) * R1_STRIDE;
        c->imageSubresource.aspectMask = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        c->imageSubresource.layerCount = 1;
        c->imageOffset.x = (i % 3 + 1) * o->w / 4;
        c->imageOffset.y = (i / 3 + 1) * o->h / 4;
        c->imageExtent.width = c->imageExtent.height = c->imageExtent.depth = 1;
    }
    const VkImageLayout before = o->layout;
    s_bar_global = 1;
    obj_layout(o, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    bar_flush();
    vkCmdCopyImageToBuffer(s_cmd, o->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           r1_buf, R1_POINTS, regions);
    if (final) {
        VkBufferImageCopy full = {0};
        full.bufferOffset = R1_IMAGE_OFFSET;
        full.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        full.imageSubresource.layerCount = 1;
        full.imageExtent.width = o->w; full.imageExtent.height = o->h; full.imageExtent.depth = 1;
        vkCmdCopyImageToBuffer(s_cmd, o->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r1_buf, 1, &full);
        r1_image_bytes = o->w * o->h * 4;
        // Include earlier passes and submissions on this queue, not just the final image.
        VkBufferMemoryBarrier host = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.buffer = r1_buf;
        host.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(s_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 0, NULL, 1, &host, 0, NULL);
    }
    obj_layout(o, before);
    s_bar_global = 1;
    bar_flush();
}

static void r1_pass_end(void)
{
    if (!r1_active) return;
    for (u32 k = 0; k < s_cur_nrt; ++k) r1_sample("color", eng_owner(s_cur_rt[k]), 0);
    if (s_cur_depth) r1_sample("depth", eng_owner(s_cur_depth), 0);
}

static void r1_finish(u64 fence, VkResult result, u32 surface)
{
    r1_active = 0;
    if (r1_failed || r1_lost || r1_skipped || !r1_image_bytes ||
        result != VK_SUCCESS || !fence_done(fence) || r1_handle != surface) {
        r1_failed = 1;
        fprintf(stderr, "[r1-pass] incomplete or unsupported frame=%u handle=%u lost=%u skipped=%u\n",
                r1_frame,surface,r1_lost,r1_skipped);
        return;
    }
    const u8* data = mem_ptr(&r1_mem);
    FILE* image = fopen("logs\\r1-pass.rgba", "wbx");
    if (!image) { r1_failed = 1; return; }
    const size_t written = fwrite(data + R1_IMAGE_OFFSET, 1, r1_image_bytes, image);
    if (fclose(image) || written != r1_image_bytes) { r1_failed = 1; return; }
    FILE* out = fopen("logs\\r1-pass.txt", "w+bx");
    if (!out) { fprintf(stderr, "[r1-pass] cannot create trace\n"); return; }
    fprintf(out, "frame=%u buffer=%u target=%u loc=%u offset=%08x handle=%u draws=%u lost=%u skipped=%u\n",
            r1_frame,r1_buffer,r1_target,r1_loc,r1_offset,surface,r1_draws,r1_lost,r1_skipped);
    for (u32 i = 0; i < r1_count; ++i)
        fprintf(out, "%s %u %u %u\n",r1_events[i].op,r1_events[i].a,r1_events[i].b,r1_events[i].c);
    for (u32 i = 0; i < r1_used; ++i) {
        fprintf(out,"pixels %u %ux%u vk=%u",i,r1_samples[i].w,r1_samples[i].h,r1_samples[i].fmt);
        for (u32 p = 0; p < R1_POINTS; ++p) {
            fputc(' ',out);
            for (u32 b = 0; b < r1_samples[i].bytes; ++b)
                fprintf(out,"%02x",data[(i * R1_POINTS + p) * R1_STRIDE + b]);
        }
        fputc('\n',out);
    }
    fprintf(out,"end events=%u samples=%u blits=%u\n",r1_count,r1_used,r1_blits);
    // Bind both exact files to this run's log, including pixels outside the 3x3 grid.
    const long length = ftell(out);
    u8* text = length > 0 && length <= 4194304 ? malloc((size_t)length) : NULL;
    int failed = !text || ferror(out) || fseek(out,0,SEEK_SET) ||
                 fread(text,1,length,out) != (size_t)length;
    failed |= fclose(out) != 0;
    u8 hashes[64];
    if (!failed) failed = BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,text,length,hashes,32) ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,(PUCHAR)data + R1_IMAGE_OFFSET,r1_image_bytes,hashes+32,32);
    free(text);
    if (failed) { r1_failed = 1; fprintf(stderr,"[r1-pass] trace write or digest failed\n"); return; }
    char hex[129];
    for (int i = 0; i < 64; ++i) snprintf(hex + 2*i,3,"%02x",hashes[i]);
    fprintf(stderr,"[r1-pass] next frame=%u handle=%u trace=%.64s rgba=%s\n",r1_frame,surface,hex,hex+64);
}
