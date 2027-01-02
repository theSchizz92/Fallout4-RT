// Standalone offline verification of finflate::Unpack against real Fallout 4 GNRL .ba2 and .csg files.
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <string>
#include <algorithm>
#include "../fast_inflate.h"

#pragma pack(push, 1)
struct Ba2Header {
    char magic[4];
    uint32_t version;
    char type[4];
    uint32_t fileCount;
    uint64_t nameTableOffset;
};
struct GnrlRecord {
    uint32_t nameHash;
    char ext[4];
    uint32_t dirHash;
    uint8_t unk0C;
    uint8_t chunkCount;
    uint16_t chunkHdrSz;
    uint64_t offset;
    uint32_t packedSize;
    uint32_t unpackedSize;
    uint32_t align;
};
struct CsgPageEntry {
    uint32_t compressedSize;
    uint32_t fileOffset;
};
#pragma pack(pop)
static_assert(sizeof(Ba2Header) == 24, "Ba2Header size");
static_assert(sizeof(GnrlRecord) == 36, "GnrlRecord size");
static_assert(sizeof(CsgPageEntry) == 8, "CsgPageEntry size");

static double NowSec()
{
    static LARGE_INTEGER freq = {};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)freq.QuadPart;
}

static bool TestBa2(const char* path, uint64_t& totalFiles, uint64_t& totalUnpacked, double& totalInflateSec)
{
    FILE* f = fopen(path, "rb");
    if (!f) { printf("ERROR: cannot open %s\n", path); return false; }
    Ba2Header hdr = {};
    if (fread(&hdr, sizeof hdr, 1, f) != 1 || memcmp(hdr.magic, "BTDX", 4) != 0 || memcmp(hdr.type, "GNRL", 4) != 0) {
        printf("ERROR: invalid GNRL header in %s\n", path);
        fclose(f);
        return false;
    }
    std::vector<GnrlRecord> recs(hdr.fileCount);
    if (hdr.fileCount && fread(recs.data(), sizeof(GnrlRecord), hdr.fileCount, f) != hdr.fileCount) {
        printf("ERROR: short read of records in %s\n", path);
        fclose(f);
        return false;
    }

    uint32_t maxIdx = UINT32_MAX;
    uint32_t maxUnpacked = 0;
    for (uint32_t i = 0; i < hdr.fileCount; ++i) {
        if (recs[i].packedSize > 0 && recs[i].unpackedSize > maxUnpacked) {
            maxUnpacked = recs[i].unpackedSize;
            maxIdx = i;
        }
    }

    const uint32_t stride = std::max<uint32_t>(1u, hdr.fileCount / 1000u);
    std::vector<uint32_t> indices;
    indices.reserve(1024);
    for (uint32_t i = 0; i < hdr.fileCount; i += stride) {
        if (recs[i].packedSize > 0 && recs[i].unpackedSize > 0) indices.push_back(i);
    }
    if (maxIdx != UINT32_MAX && std::find(indices.begin(), indices.end(), maxIdx) == indices.end())
        indices.push_back(maxIdx);

    std::vector<uint8_t> comp, uncomp;
    uint64_t okCount = 0, failCount = 0, bytes = 0;
    double sec = 0.0;
    for (uint32_t idx : indices) {
        const GnrlRecord& r = recs[idx];
        comp.resize(r.packedSize);
        uncomp.resize(r.unpackedSize);
        if (_fseeki64(f, (int64_t)r.offset, SEEK_SET) != 0 || fread(comp.data(), 1, r.packedSize, f) != r.packedSize) {
            printf("ERROR: read failed in %s record %u\n", path, idx);
            ++failCount;
            continue;
        }
        const double t0 = NowSec();
        const bool ok = finflate::Unpack(comp.data(), r.packedSize, uncomp.data(), r.unpackedSize);
        sec += NowSec() - t0;
        if (ok) {
            ++okCount;
            bytes += r.unpackedSize;
        } else {
            ++failCount;
            printf("FAIL: %s rec %u (packed=%u, unpacked=%u, hdr=%02x %02x)\n",
                   path, idx, r.packedSize, r.unpackedSize, comp[0], comp[1]);
        }
    }
    fclose(f);
    totalFiles += okCount;
    totalUnpacked += bytes;
    totalInflateSec += sec;
    const double mb = (double)bytes / 1048576.0;
    const double mbs = sec > 0.0 ? mb / sec : 0.0;
    printf("BA2 %-42s: %llu/%zu PASS, %llu FAIL | %.1f MB unpacked in %.3f s (%.0f MB/s) | max entry %.2f MB\n",
           path, (unsigned long long)okCount, indices.size(), (unsigned long long)failCount,
           mb, sec, mbs, (double)maxUnpacked / 1048576.0);
    return failCount == 0 && okCount > 0;
}

static bool TestCsg(const char* path, uint64_t& totalPages, uint64_t& totalUnpacked, double& totalInflateSec)
{
    FILE* f = fopen(path, "rb");
    if (!f) { printf("ERROR: cannot open %s\n", path); return false; }
    _fseeki64(f, 0, SEEK_END);
    const uint64_t fileSize = (uint64_t)_ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);

    uint8_t hdr[20] = {};
    if (fread(hdr, 1, sizeof hdr, f) != sizeof hdr || memcmp(hdr, "bcsg", 4) != 0) {
        printf("ERROR: invalid bcsg header in %s\n", path);
        fclose(f);
        return false;
    }
    CsgPageEntry first = {};
    memcpy(&first, hdr + 12, sizeof first);
    const uint32_t maxEntries = first.fileOffset > 12 ? (first.fileOffset - 12) / 8u : 0u;
    const uint32_t toTest = std::min<uint32_t>(500u, maxEntries);

    std::vector<CsgPageEntry> entries(toTest);
    _fseeki64(f, 12, SEEK_SET);
    if (toTest && fread(entries.data(), sizeof(CsgPageEntry), toTest, f) != toTest) {
        printf("ERROR: short read of csg table in %s\n", path);
        fclose(f);
        return false;
    }

    std::vector<uint8_t> comp;
    std::vector<uint8_t> uncomp(65536);
    uint64_t okCount = 0, failCount = 0, bytes = 0;
    double sec = 0.0;
    for (uint32_t i = 0; i < toTest; ++i) {
        const CsgPageEntry& e = entries[i];
        if (e.compressedSize < 6 || e.fileOffset < first.fileOffset || (uint64_t)e.fileOffset + e.compressedSize > fileSize)
            continue;
        comp.resize(e.compressedSize);
        if (_fseeki64(f, (int64_t)e.fileOffset, SEEK_SET) != 0 || fread(comp.data(), 1, e.compressedSize, f) != e.compressedSize) {
            ++failCount;
            continue;
        }
        const double t0 = NowSec();
        const bool ok = finflate::Unpack(comp.data(), e.compressedSize, uncomp.data(), 65536);
        sec += NowSec() - t0;
        if (ok) {
            ++okCount;
            bytes += 65536;
        } else {
            ++failCount;
            printf("FAIL: CSG page %u (csz=%u, coff=0x%x, hdr=%02x %02x)\n",
                   i, e.compressedSize, e.fileOffset, comp[0], comp[1]);
        }
    }
    fclose(f);
    totalPages += okCount;
    totalUnpacked += bytes;
    totalInflateSec += sec;
    const double mb = (double)bytes / 1048576.0;
    const double mbs = sec > 0.0 ? mb / sec : 0.0;
    printf("CSG %-42s: %llu/%u PASS, %llu FAIL | %.1f MB unpacked in %.3f s (%.0f MB/s)\n",
           path, (unsigned long long)okCount, toTest, (unsigned long long)failCount, mb, sec, mbs);
    return failCount == 0 && okCount >= 400;
}

int main()
{
    const char* ba2s[] = {
        "C:\\Games\\Fallout 4 GOTY\\Data\\Fallout4 - Meshes.ba2",
        "C:\\Games\\Fallout 4 GOTY\\Data\\Fallout4 - MeshesExtra.ba2",
        "C:\\Games\\Fallout 4 GOTY\\Data\\Fallout4 - Animations.ba2",
        "C:\\Games\\Fallout 4 GOTY\\Data\\Fallout4 - Materials.ba2",
    };
    uint64_t files = 0, pages = 0, bytes = 0;
    double sec = 0.0;
    bool allOk = true;
    for (const char* p : ba2s) {
        if (!TestBa2(p, files, bytes, sec)) allOk = false;
    }
    if (!TestCsg("C:\\Games\\Fallout 4 GOTY\\Data\\Fallout4 - Geometry.csg", pages, bytes, sec))
        allOk = false;

    const double mb = (double)bytes / 1048576.0;
    printf("TOTAL: %llu BA2 files + %llu CSG pages unpacked (%.1f MB in %.3f s = %.0f MB/s) -> %s\n",
           (unsigned long long)files, (unsigned long long)pages, mb, sec, sec > 0.0 ? mb / sec : 0.0,
           allOk ? "PASS" : "FAIL");
    return allOk ? 0 : 1;
}
