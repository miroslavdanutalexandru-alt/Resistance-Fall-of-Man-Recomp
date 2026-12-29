#include "r1_geometry_pack.h"
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string_view>
#include <vector>

struct r1_geometry_pack {
    bool guest_order = false;
    std::vector<uint8_t> bytes;
    std::vector<r1_geo_mesh> meshes;
    std::vector<std::pair<uint64_t, size_t>> by_indices;
};

namespace {
constexpr size_t header = 48, max_pack = 512u << 20, max_manifest = 32u << 20;
struct invalid_pack {};
void require(bool ok) { if (!ok) throw invalid_pack{}; }

uint32_t word(const uint8_t* p)
{
    uint32_t x;
    std::memcpy(&x, p, sizeof x);
    return x;
}

// Bucket by index count and first triangle. Every hit still compares every byte.
uint64_t bucket(r1_geo_bytes ib)
{
    auto p = static_cast<const uint8_t*>(ib.data);
    return (uint64_t(ib.size) << 32) | (word(p) * 65537u ^ word(p + 4) * 257u ^ word(p + 8));
}

size_t guest_lane(size_t i, uint32_t stride)
{
    const size_t field = i % stride;
    // Shrub RGBA stays byte-ordered. Vertex0 normals/tangents are whole words.
    const size_t flip = stride == 16 ? (field >= 8 && field < 12 ? 0 : 1)
                                     : (field >= 12 ? 3 : 1);
    return i ^ flip;
}

bool same_vertices(const r1_geo_mesh& mesh, const uint8_t* vb, const uint8_t* uv)
{
    auto packed = static_cast<const uint8_t*>(mesh.vb.data);
    for (size_t i = 0; i < mesh.vb.size; ++i) {
        if (packed[i] != vb[guest_lane(i, mesh.stride)]) return false;
    }
    auto secondary = static_cast<const uint8_t*>(mesh.uv.data);
    for (size_t i = 0; i < mesh.uv.size; ++i)
        if (secondary[i] != uv[i ^ 1]) return false;
    return true;
}

using Digest = std::array<uint8_t, 32>;
struct Region {
    uint32_t start{}, bytes{};
    bool contains(uint32_t pos, uint64_t length) const
    {
        return pos >= start && uint64_t(pos - start) + length <= bytes;
    }
};

Region section(r1_geo_bytes source, uint32_t tag, uint32_t stride = 0)
{
    require(source.data && source.size >= 32);
    auto data = static_cast<const uint8_t*>(source.data);
    auto be = [data](size_t pos) { return _byteswap_ulong(word(data + pos)); };
    require(!std::memcmp(data, "IGHW", 4) && be(4) == 0x10001);
    const uint32_t count = be(8), start = be(12), end = be(16);
    require(count <= 65536 && 32 + count * 16 <= start && start <= end && end <= source.size);
    Region result{};
    for (size_t i = 32; i < 32 + count * 16; i += 16) {
        if (be(i) != tag) continue;
        const uint32_t offset = be(i + 4), flags = be(i + 8), size = be(i + 12);
        require(!result.start && offset >= start && offset <= end);
        require(stride ? (flags >> 28 == 1 && size == stride) : flags == 1);
        const uint64_t length = uint64_t(flags & 0x0fffffff) * size;
        require(length <= end - offset);
        result = {offset, static_cast<uint32_t>(length)};
    }
    return result;
}

Digest digest(r1_geo_bytes bytes)
{
    require(bytes.data && bytes.size && bytes.size <= UINT32_MAX);
    Digest result;
    auto src = static_cast<const uint8_t*>(bytes.data);
    require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(src),
                       static_cast<ULONG>(bytes.size), result.data(), 32) >= 0);
    return result;
}

// Only the v1 writer's sorted, compact schema is accepted. No general JSON,
// duplicate fields, arbitrary nesting, inferred offsets or unknown layouts.
struct Manifest {
    std::string_view text;
    bool take(std::string_view s)
    {
        if (!text.starts_with(s)) return false;
        text.remove_prefix(s.size());
        return true;
    }
    void expect(std::string_view s) { require(take(s)); }
    template<class T = uint32_t> T number()
    {
        T value{};
        auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        require(parsed.ec == std::errc{});
        text.remove_prefix(parsed.ptr - text.data());
        return value;
    }
    void source(r1_geo_bytes bytes)
    {
        constexpr char hex[] = "0123456789abcdef";
        for (auto b : digest(bytes)) {
            require(text.size() >= 2 && text[0] == hex[b >> 4] && text[1] == hex[b & 15]);
            text.remove_prefix(2);
        }
    }
    void stats()
    {
        // Statistics are descriptive only; never use them to size data.
        if (take("}")) return;
        unsigned count = 0;
        do {
            require(++count <= 32);
            expect("\"");
            auto n = text.find_first_not_of("abcdefghijklmnopqrstuvwxyz_");
            require(n > 0 && n <= 64);
            text.remove_prefix(n);
            expect("\":");
            number<uint64_t>();
        } while (take(","));
        expect("}");
    }
};

void load(r1_geometry_pack& pack, const wchar_t* path, r1_geo_bytes main_file,
          r1_geo_bytes verts, r1_geo_bytes texs, bool guest_order)
{
    require(path && main_file.data && verts.data && texs.data);
    FILE* file = nullptr;
    require(!_wfopen_s(&file, path, L"rb"));
    std::unique_ptr<FILE, decltype(&fclose)> f(file, fclose);
    require(f && !_fseeki64(f.get(), 0, SEEK_END));
    const auto length = _ftelli64(f.get());
    require(length >= 48 && length <= static_cast<int64_t>(max_pack) && !_fseeki64(f.get(), 0, SEEK_SET));
    pack.bytes.resize(static_cast<size_t>(length));
    auto data = pack.bytes.data();
    require(fread(data, 1, pack.bytes.size(), f.get()) == pack.bytes.size());
    require(!std::memcmp(data, "R1GEO\0\0\0", 8) && word(data + 8) == 1);
    const size_t end = word(data + 12);
    require(end >= header && end < pack.bytes.size() && pack.bytes.size() - end <= max_manifest);
    auto hash = digest({data + header, pack.bytes.size() - header});
    require(!std::memcmp(hash.data(), data + 16, hash.size()));
    const Region owners[] = {section(main_file, 0x3400, 64), section(main_file, 0xc700, 48),
                             section(main_file, 0xd100, 192)};
    const Region primitives[] = {section(main_file, 0x3300, 32), owners[1], section(main_file, 0xdd00, 32)};
    const auto vertices = section(verts, 0x9000), indices = section(verts, 0x9100);
    require(vertices.start && indices.start && texs.size <= UINT32_MAX);
    Manifest m{{reinterpret_cast<const char*>(data + end), pack.bytes.size() - end}};
    size_t cursor = header;
    auto stream = [&](size_t offset, uint64_t size) -> r1_geo_bytes {
        require(offset == cursor && size <= end - cursor);
        cursor += static_cast<size_t>(size);
        return {data + offset, static_cast<size_t>(size)};
    };
    m.expect("{\"entries\":[");
    if (!m.take("]")) {
        do {
            require(pack.meshes.size() < 100000);
            r1_geo_mesh row{};
            m.expect("{\"ib\":"); auto ib = m.number();
            m.expect(",\"id\":"); row.id = m.number();
            m.expect(",\"indices\":"); row.indices = m.number();
            m.expect(",\"kind\":\"");
            if (m.take("tie")) row.kind = R1_GEO_TIE;
            else if (m.take("shrub")) row.kind = R1_GEO_SHRUB;
            else { m.expect("moby"); row.kind = R1_GEO_MOBY; }
            const bool tie = row.kind == R1_GEO_TIE, shrub = row.kind == R1_GEO_SHRUB;
            m.expect("\",\"material\":"); row.material = m.number();
            m.expect(",\"owner\":"); row.owner = m.number();
            m.expect(",\"primitive\":"); row.primitive = m.number();
            require(row.material <= 65535 && (shrub || row.id <= 65535));
            const auto owner = owners[row.kind], prim = primitives[row.kind];
            const unsigned owner_size = tie ? 64 : shrub ? 48 : 192;
            require(owner.contains(row.owner, owner_size) && (row.owner - owner.start) % owner_size == 0);
            require(shrub ? row.primitive == row.owner :
                    prim.contains(row.primitive, 32) && (row.primitive - prim.start) % 32 == 0);
            m.expect(",\"scale\":[");
            for (int i = 0; i < (tie ? 3 : shrub ? 0 : 1); ++i) {
                if (i) m.expect(",");
                row.scale[i] = m.number<float>();
                require(std::isfinite(row.scale[i]));
            }
            m.expect("],\"source_index\":"); row.source_index = m.number();
            m.expect(",\"source_uv\":");
            bool uv = !m.take("null");
            if (uv) { require(tie); row.source_uv = m.number(); }
            m.expect(",\"source_vertex\":"); row.source_vertex = m.number();
            m.expect(",\"stride\":"); row.stride = m.number();
            uint32_t uv_offset = 0;
            if (uv) { m.expect(",\"uv\":"); uv_offset = m.number(); }
            m.expect(",\"vb\":"); auto vb = m.number();
            m.expect(",\"vertices\":"); row.vertices = m.number();
            m.expect("}");
            require(row.stride == (shrub ? 16u : 20u) && row.vertices && row.vertices <= 65535);
            require(row.indices && row.indices % 3 == 0 && (shrub || row.indices <= 65535));
            const bool moby = row.kind == R1_GEO_MOBY;
            require(row.source_vertex + uint64_t(row.vertices) * row.stride <= (moby ? texs.size : vertices.bytes));
            require(row.source_index + uint64_t(row.indices) * 2 <= (moby ? texs.size : indices.bytes));
            if (uv) require(row.source_uv + uint64_t(row.vertices) * 4 <= vertices.bytes);
            row.vb = stream(vb, uint64_t(row.vertices) * row.stride);
            if (uv) row.uv = stream(uv_offset, uint64_t(row.vertices) * 4);
            row.ib = stream(ib, uint64_t(row.indices) * 4);
            const auto vertex_base = static_cast<const uint8_t*>(moby ? texs.data : verts.data)
                                   + (moby ? 0 : vertices.start);
            const auto index_base = static_cast<const uint8_t*>(moby ? texs.data : verts.data)
                                  + (moby ? 0 : indices.start) + row.source_index;
            require(same_vertices(row, vertex_base + row.source_vertex, uv ? vertex_base + row.source_uv : nullptr));
            // Streams are disjoint. Keep the validated guest bytes in the private
            // payload instead of reordering every vertex on every draw.
            if (guest_order) {
                std::memcpy(data + vb, vertex_base + row.source_vertex, row.vb.size);
                if (uv) std::memcpy(data + uv_offset, vertex_base + row.source_uv, row.uv.size);
            }
            for (size_t i = 0; i < row.ib.size; i += 4) {
                const uint32_t source = (uint32_t(index_base[i / 2]) << 8) | index_base[i / 2 + 1];
                require(source < row.vertices && word(data + ib + i) == source);
            }
            pack.by_indices.emplace_back(bucket(row.ib), pack.meshes.size());
            pack.meshes.push_back(row);
        } while (m.take(","));
        m.expect("]");
    }
    require(cursor == end);
    m.expect(",\"sources\":{\"ps3levelmain.dat\":\""); m.source(main_file);
    m.expect("\",\"ps3leveltexs.dat\":\""); m.source(texs);
    m.expect("\",\"ps3levelverts.dat\":\""); m.source(verts);
    m.expect("\"},\"stats\":{"); m.stats();
    m.expect("}");
    require(m.text.empty());
    std::sort(pack.by_indices.begin(), pack.by_indices.end());
    pack.guest_order = guest_order;
}

r1_geometry_pack* open_pack(const wchar_t* path, r1_geo_bytes main_file,
                            r1_geo_bytes verts, r1_geo_bytes texs, bool guest_order)
{
    try {
        auto pack = std::make_unique<r1_geometry_pack>();
        load(*pack, path, main_file, verts, texs, guest_order);
        return pack.release();
    } catch (...) {
        return nullptr;
    }
}
}

r1_geometry_pack* r1_geo_open(const wchar_t* path, r1_geo_bytes main_file,
                              r1_geo_bytes verts, r1_geo_bytes texs)
{
    return open_pack(path, main_file, verts, texs, false);
}
r1_geometry_pack* r1_geo_open_guest(const wchar_t* path, r1_geo_bytes main_file,
                                    r1_geo_bytes verts, r1_geo_bytes texs)
{
    return open_pack(path, main_file, verts, texs, true);
}
size_t r1_geo_count(const r1_geometry_pack* pack) { return pack ? pack->meshes.size() : 0; }
const r1_geo_mesh* r1_geo_get(const r1_geometry_pack* pack, size_t index)
{
    return index < r1_geo_count(pack) ? &pack->meshes[index] : nullptr;
}
r1_geo_result r1_geo_match(const r1_geometry_pack* pack, const r1_geo_draw* draw,
                           const r1_geo_mesh** match)
{
    if (!match) return R1_GEO_MISS;
    *match = nullptr;
    if (!pack || !draw || !draw->vb.data || !draw->ib.data || (draw->uv.size && !draw->uv.data) ||
        draw->ib.size < 12 || draw->ib.size % 12 || draw->ib.size > max_pack) return R1_GEO_MISS;
    auto key = bucket(draw->ib);
    const auto& table = pack->by_indices;
    auto it = std::lower_bound(table.begin(), table.end(), std::pair<uint64_t, size_t>{key, 0});
    for (; it != table.end() && it->first == key; ++it) {
        const auto& mesh = pack->meshes[it->second];
        if (draw->stride != mesh.stride || draw->vb.size != mesh.vb.size ||
            draw->uv.size != mesh.uv.size || draw->ib.size != mesh.ib.size ||
            std::memcmp(draw->ib.data, mesh.ib.data, mesh.ib.size)) continue;
        if (pack->guest_order) {
            if (std::memcmp(draw->vb.data, mesh.vb.data, mesh.vb.size) ||
                (mesh.uv.size && std::memcmp(draw->uv.data, mesh.uv.data, mesh.uv.size))) continue;
        } else if (!same_vertices(mesh, static_cast<const uint8_t*>(draw->vb.data),
                                  static_cast<const uint8_t*>(draw->uv.data))) continue;
        if (*match) {
            *match = nullptr;
            return R1_GEO_AMBIGUOUS;
        }
        *match = &mesh;
    }
    return *match ? R1_GEO_UNIQUE : R1_GEO_MISS;
}
void r1_geo_close(r1_geometry_pack* pack) { delete pack; }

static int bind_mesh(r1_geo_batch* batch, const r1_geometry_pack* pack, const r1_geo_mesh* mesh,
                     uint8_t* ring, uint32_t capacity, uint32_t* cursor, r1_geo_binding* binding)
{
    if (!binding) return 0;
    *binding = {};
    if (!batch || !ring || !cursor || *cursor > capacity || batch->used > 128) return 0;
    for (uint32_t i = 0; i < batch->used; ++i) {
        if (batch->slots[i].mesh == mesh) {
            *binding = batch->slots[i];
            return 1;
        }
    }
    if (batch->used == 128) return 0;
    const uint64_t vb = (uint64_t(*cursor) + 15) & ~15ull;
    const uint64_t after = vb + mesh->vb.size + 16;
    const uint64_t uv = mesh->uv.size ? (after + 15) & ~15ull : 0;
    const uint64_t end = mesh->uv.size ? uv + mesh->uv.size + 16 : after;
    if (end > capacity) return 0;
    // The existing t30 shader consumes guest-order bytes, not LE typed views.
    auto src = static_cast<const uint8_t*>(mesh->vb.data);
    if (pack->guest_order) std::memcpy(ring + vb, src, mesh->vb.size);
    else for (size_t i = 0; i < mesh->vb.size; ++i)
        ring[vb + i] = src[guest_lane(i, mesh->stride)];
    std::memset(ring + vb + mesh->vb.size, 0, 16);
    if (uv) {
        src = static_cast<const uint8_t*>(mesh->uv.data);
        if (pack->guest_order) std::memcpy(ring + uv, src, mesh->uv.size);
        else for (size_t i = 0; i < mesh->uv.size; ++i) ring[uv + i] = src[i ^ 1];
        std::memset(ring + uv + mesh->uv.size, 0, 16);
    }
    *cursor = static_cast<uint32_t>(end);
    *binding = {mesh, static_cast<uint32_t>(vb), static_cast<uint32_t>(uv)};
    batch->slots[batch->used++] = *binding;
    return 1;
}

int r1_geo_bind(r1_geo_batch* batch, const r1_geometry_pack* pack, const r1_geo_draw* draw,
                uint8_t* ring, uint32_t capacity, uint32_t* cursor, r1_geo_binding* binding)
{
    if (!binding) return 0;
    *binding = {};
    const r1_geo_mesh* mesh;
    return r1_geo_match(pack, draw, &mesh) == R1_GEO_UNIQUE &&
           bind_mesh(batch, pack, mesh, ring, capacity, cursor, binding);
}

int r1_geo_bind_resident(r1_geo_resident* cache, uint32_t generation, uint32_t relative,
                         const r1_geometry_pack* pack, const r1_geo_draw* draw,
                         uint8_t* half, uint32_t capacity, uint32_t* cursor, r1_geo_binding* binding)
{
    if (!binding) return 0;
    *binding = {};
    if (!cache || !cursor || !pack || !pack->guest_order || *cursor > capacity ||
        relative > UINT32_MAX - capacity) return 0;
    if (cache->generation != generation) {
        cache->generation = generation;
        cache->slots.used = cache->bytes = 0;
    }
    // Never force a resident half rotation. Leave the last quarter for watched ranges.
    const uint32_t before = *cursor;
    const uint32_t quota = capacity / 4;
    const uint32_t room = quota - (std::min)(quota, cache->bytes);
    const uint32_t available = before < capacity - quota ? capacity - quota - before : 0;
    const uint32_t end = before + (std::min)(room, available);
    const r1_geo_mesh* mesh;
    if (r1_geo_match(pack, draw, &mesh) != R1_GEO_UNIQUE) return 0;
    if (!bind_mesh(&cache->slots, pack, mesh, half, end, cursor, binding)) return -1;
    cache->bytes += *cursor - before;
    binding->vb += relative;
    if (binding->uv) binding->uv += relative;
    return 1;
}
