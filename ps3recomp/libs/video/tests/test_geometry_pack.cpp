#include "../r1_geometry_pack.h"
#include "../r1_gpu_indices.h"
#include "../r1_chimera.h"
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <vector>

static const uint8_t* stream(const std::vector<uint8_t>& data, uint32_t tag)
{
    auto be = [&](size_t i) {
        return (uint32_t(data[i]) << 24) | (uint32_t(data[i+1]) << 16) |
               (uint32_t(data[i+2]) << 8) | data[i+3];
    };
    for (size_t i = 0; i < be(8); ++i)
        if (be(32 + i * 16) == tag) return data.data() + be(36 + i * 16);
    return nullptr;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && !wcscmp(argv[2], L"--level")) {
        char level[9]{};
        if (!WideCharToMultiByte(CP_UTF8, 0, argv[1], -1, level, sizeof level, nullptr, nullptr)) return 2;
        const auto start = GetTickCount64();
        const r1_geometry_pack* loaded;
        while (!(loaded = r1_geo_level_poll(level)) && GetTickCount64() - start < 15000) Sleep(10);
        const size_t n = r1_geo_count(loaded);
        const bool cleared = !r1_geo_level_poll("");
        r1_geo_level_stop();
        printf("loaded=%zu cleared=%d\n", n, int(cleared));
        return n && cleared ? 0 : 1;
    }
    const bool guest = argc == 3 && !wcscmp(argv[2], L"--guest-mapping");
    const bool mapping = guest || (argc == 3 && !wcscmp(argv[2], L"--mapping"));
    const bool inventory = mapping || (argc == 3 && !wcscmp(argv[2], L"--inventory"));
    if (inventory) {
        if (_setmode(_fileno(stdin), _O_BINARY) < 0) return 2;
    } else if (argc != 5 || _setmode(_fileno(stdout), _O_BINARY) < 0) return 2;
    std::vector<uint8_t> inputs[3];
    r1_geo_bytes sources[3];
    for (int i = 0; i < 3; ++i) {
        FILE* file = stdin;
        uint32_t size = 0;
        if (inventory) {
            if (fread(&size, sizeof size, 1, file) != 1) return 2;
        } else {
            if (_wfopen_s(&file, argv[i + 2], L"rb") || fseek(file, 0, SEEK_END)) return 2;
            long n = ftell(file);
            if (n <= 0 || fseek(file, 0, SEEK_SET)) return 2;
            size = static_cast<uint32_t>(n);
        }
        if (!size || size > (1u << 30)) return 2;
        inputs[i].resize(size);
        if (fread(inputs[i].data(), 1, size, file) != inputs[i].size()) return 2;
        if (!inventory) fclose(file);
        sources[i] = {inputs[i].data(), inputs[i].size()};
    }
    auto pack = (guest ? r1_geo_open_guest : r1_geo_open)(argv[1], sources[0], sources[1], sources[2]);
    if (!pack) return 1;
    if (!mapping) for (auto& input : inputs) std::vector<uint8_t>().swap(input);
    if (r1_geo_get(pack, r1_geo_count(pack))) return 2;
    size_t counts[3]{};
    size_t unique = 0, ambiguous = 0;
    size_t old_limit = 0, new_limit = 0, old_unique = 0, new_unique = 0;
    for (size_t i = 0; i < r1_geo_count(pack); ++i) {
        auto mesh = r1_geo_get(pack, i);
        if (!mesh) return 2;
        if (mapping) {
            const bool moby = mesh->kind == R1_GEO_MOBY;
            auto vb = moby ? inputs[2].data() : stream(inputs[1], 0x9000);
            auto ib = moby ? inputs[2].data() : stream(inputs[1], 0x9100);
            if (!vb || !ib) return 2;
            ib += mesh->source_index;
            std::vector<uint32_t> decoded(mesh->indices);
            for (size_t j = 0; j < decoded.size(); ++j)
                decoded[j] = (uint32_t(ib[2*j]) << 8) | ib[2*j+1];
            static r1_gpu_indices table;
            unsigned staged = r1_gpu_index_limit(1, 1, decoded.size() < 256 ? mesh->indices : 256);
            std::vector<uint32_t> direct(decoded.size());
            for (unsigned j = 0; j < mesh->indices; j += 256) {
                const unsigned n = mesh->indices - j < 256 ? mesh->indices - j : 256;
                auto out = r1_gpu_index_append(&table, direct.data(), j, n, &staged);
                uint32_t lo = UINT32_MAX, hi = 0;
                if (!r1_chimera_decode(ib + 2*j, n, 1, 0, out, &lo, &hi))
                    memcpy(out, decoded.data() + j, n * sizeof(uint32_t));
            }
            auto submitted = staged ? table.pending : direct.data();
            if (memcmp(submitted, decoded.data(), mesh->ib.size) ||
                staged != r1_gpu_index_limit(1, 1, mesh->indices)) return 11;
            old_limit += mesh->indices <= R1_GPU_INDEX_MAX;
            new_limit += staged != 0;
            r1_geo_draw draw{{vb + mesh->source_vertex, mesh->vb.size},
                             {mesh->uv.size ? vb + mesh->source_uv : nullptr, mesh->uv.size},
                             {submitted, mesh->ib.size}, mesh->stride};
            const r1_geo_mesh* hit = nullptr;
            if (guest && (memcmp(mesh->vb.data, draw.vb.data, mesh->vb.size) ||
                          (mesh->uv.size && memcmp(mesh->uv.data, draw.uv.data, mesh->uv.size)))) return 12;
            auto result = r1_geo_match(pack, &draw, &hit);
            if (result == R1_GEO_UNIQUE && hit == mesh) ++unique;
            else if (result == R1_GEO_AMBIGUOUS && !hit) ++ambiguous;
            else return 3;
            if (result == R1_GEO_UNIQUE) {
                old_unique += mesh->indices <= R1_GPU_INDEX_MAX;
                new_unique += staged != 0;
            }
            r1_geo_batch batch{};
            r1_geo_binding binding{};
            uint32_t cursor = 3;
            std::vector<uint8_t> ring(draw.vb.size + draw.uv.size + 80, 0xaa);
            auto bind = [&](uint32_t capacity) {
                return r1_geo_bind(&batch, pack, &draw, ring.data(), capacity, &cursor, &binding);
            };
            if (bind(4) || cursor != 3 || batch.used) return 6;
            const auto cap = static_cast<uint32_t>(ring.size());
            if (result == R1_GEO_UNIQUE) {
                if (!bind(cap) || binding.mesh != mesh || batch.used != 1 ||
                    memcmp(ring.data() + binding.vb, draw.vb.data, draw.vb.size) ||
                    (draw.uv.size && memcmp(ring.data() + binding.uv, draw.uv.data, draw.uv.size))) return 7;
                const auto first = binding;
                const auto end = cursor;
                if (!bind(cap) || cursor != end || binding.vb != first.vb || binding.uv != first.uv) return 8;
                if (guest) {
                    r1_geo_resident cache{};
                    std::vector<uint8_t> half(cap * 4, 0xaa);
                    uint32_t off = 3;
                    auto resident = [&](uint32_t gen, uint32_t relative) {
                        return r1_geo_bind_resident(&cache, gen, relative, pack, &draw, half.data(),
                                                    static_cast<uint32_t>(half.size()), &off, &binding);
                    };
                    if (resident(1, 512) != 1 || off != end || binding.vb != first.vb + 512 ||
                        memcmp(half.data(), ring.data(), end)) return 14;
                    if (resident(1, 256) != 1 || off != end || binding.vb != first.vb + 256 ||
                        binding.uv != (first.uv ? first.uv + 256 : 0)) return 15;
                    submitted[mesh->indices - 1] ^= 1;
                    if (resident(1, 256) || binding.mesh || off != end) return 16;
                    submitted[mesh->indices - 1] ^= 1;
                    off = cap * 3;
                    if (resident(2, 256) != -1 || binding.mesh || off != cap * 3) return 17;
                    off = 3;
                    memset(half.data(), 0xaa, end);
                    if (resident(3, 256) != 1 || off != end || memcmp(half.data(), ring.data(), end)) return 18;
                }
                auto changed = const_cast<uint8_t*>(static_cast<const uint8_t*>(draw.vb.data));
                changed[draw.vb.size - 1] ^= 1;
                const int stale = bind(cap);
                changed[draw.vb.size - 1] ^= 1;
                if (stale || binding.mesh || cursor != end) return 9;
                if (draw.uv.size) {
                    auto last = const_cast<uint8_t*>(static_cast<const uint8_t*>(draw.uv.data)) + draw.uv.size - 1;
                    *last ^= 1;
                    const int stale_uv = bind(cap);
                    *last ^= 1;
                    if (stale_uv || binding.mesh || cursor != end) return 13;
                }
            } else if (bind(cap) || cursor != 3 || batch.used) return 10;
            --draw.vb.size;
            if (r1_geo_match(pack, &draw, &hit) != R1_GEO_MISS || hit) return 4;
            ++draw.vb.size;
            submitted[mesh->indices - 1] = UINT32_MAX;
            if (r1_geo_match(pack, &draw, &hit) != R1_GEO_MISS || hit) return 5;
        }
        if (inventory) { ++counts[mesh->kind]; continue; }
        for (auto bytes : {mesh->vb, mesh->uv, mesh->ib})
            if (bytes.size && fwrite(bytes.data, 1, bytes.size, stdout) != bytes.size) return 2;
    }
    if (inventory) printf("tie=%zu shrub=%zu moby=%zu\n", counts[0], counts[1], counts[2]);
    if (mapping) {
        printf("index-cap=%zu->%zu unique-within-cap=%zu->%zu\n", old_limit, new_limit, old_unique, new_unique);
        printf("unique=%zu ambiguous=%zu\n", unique, ambiguous);
    }
    r1_geo_close(pack);
    return 0;
}
