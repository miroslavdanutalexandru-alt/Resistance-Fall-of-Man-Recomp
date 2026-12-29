#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct r1_geometry_pack r1_geometry_pack;
typedef struct { const void* data; size_t size; } r1_geo_bytes;
typedef enum { R1_GEO_TIE, R1_GEO_SHRUB, R1_GEO_MOBY } r1_geo_kind;
typedef struct {
    r1_geo_kind kind;
    uint32_t id, owner, primitive, material, vertices, indices, stride;
    uint32_t source_vertex, source_index, source_uv;
    float scale[3];
    r1_geo_bytes vb, uv, ib;
} r1_geo_mesh;

/* Inputs are the complete decompressed files, borrowed only during open.
 * Returned meshes and streams are immutable and valid until close. */
r1_geometry_pack* r1_geo_open(const wchar_t* path, r1_geo_bytes main_file,
                              r1_geo_bytes verts, r1_geo_bytes texs);
/* Draw-only view: VB/UV are in t30 guest order, IB remains local R32. */
r1_geometry_pack* r1_geo_open_guest(const wchar_t* path, r1_geo_bytes main_file,
                                    r1_geo_bytes verts, r1_geo_bytes texs);
size_t r1_geo_count(const r1_geometry_pack* pack);
const r1_geo_mesh* r1_geo_get(const r1_geometry_pack* pack, size_t index);
/* Complete, base-adjusted BE vertex/UV spans and decoded local R32 indices
 * from one finalized triangle list. A match identifies bytes, not a shader,
 * transform or instance. Partial and ambiguous inputs have no binding. */
typedef struct {
    r1_geo_bytes vb, uv, ib;
    uint32_t stride;
} r1_geo_draw;
typedef enum { R1_GEO_MISS, R1_GEO_UNIQUE, R1_GEO_AMBIGUOUS } r1_geo_result;
r1_geo_result r1_geo_match(const r1_geometry_pack* pack, const r1_geo_draw* draw,
                           const r1_geo_mesh** match);
void r1_geo_close(r1_geometry_pack* pack);
const r1_geometry_pack* r1_geo_level_poll(const char* level);
void r1_geo_level_stop(void);

/* Producer-only directory. GPU commands reference the fenced upload ring,
 * never host pointers. Reset before polling a new pack or reusing a ring. */
typedef struct {
    const r1_geo_mesh* mesh;
    uint32_t vb, uv;
} r1_geo_binding;
typedef struct {
    uint32_t used;
    r1_geo_binding slots[128];
} r1_geo_batch;
int r1_geo_bind(r1_geo_batch* batch, const r1_geometry_pack* pack, const r1_geo_draw* draw,
                uint8_t* ring, uint32_t capacity, uint32_t* cursor, r1_geo_binding* binding);

/* The caller owns retirement and resets the directory on pack replacement.
 * Slots are half-relative; returned offsets are relative to the current t30.
 * 1 = bound, 0 = no match, -1 = matched but use batch fallback. */
typedef struct {
    r1_geo_batch slots;
    uint32_t generation, bytes;
} r1_geo_resident;
int r1_geo_bind_resident(r1_geo_resident* cache, uint32_t generation, uint32_t relative,
                         const r1_geometry_pack* pack, const r1_geo_draw* draw,
                         uint8_t* half, uint32_t capacity, uint32_t* cursor, r1_geo_binding* binding);

#ifdef __cplusplus
}
#endif
