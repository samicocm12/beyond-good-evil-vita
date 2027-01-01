// Direct3D frames on SceGxm: GPU heaps, resources, frame slots and scene drawing (gxm_render.h).

#include "gxm_render.h"
#include <psp2/kernel/processmgr.h>
#include <platform/config.h>
#include <platform/cores.h>
#include <platform/jobs.h>
#include <platform/log.h>
#include <platform/perf.h>
#include <platform/texture.h>
#include <platform/time.h>
#include <psp2/kernel/threadmgr.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <string>
#include <utility>

#define NFSU_SHADERS(X) \
    X(ff_v) X(ff_screen_v) X(world_v) X(world_proj_v) X(worldheadlight_v) X(worldreflect_v) \
    X(worldheadlightreflect_v) X(worldbone_v) X(car_v) X(filter_v) X(clearz_v) \
    X(ff_color_f) X(ff_color_f_atest) X(ff_tex_f) X(ff_tex_f_atest) X(ff_proj_f) X(ff_proj_f_atest) \
    X(world_f) X(world_f_atest) X(world_proj_f) X(world_proj_f_atest) X(worldheadlight_f) X(worldheadlight_f_atest) \
    X(worldreflect_f) X(worldreflect_f_atest) X(worldheadlightreflect_f) X(worldheadlightreflect_f_atest) X(car_f) \
    X(car_f_atest) \
    X(filter1_f) X(filter1_f_atest) X(filter2_f) X(filter2_f_atest) X(filter3_f) X(filter3_f_atest) \
    X(filter4_f) X(filter4_f_atest) X(clear_f) \
    X(filter1_f_bfcolor) X(filter1_f_bfalpha) X(filter1_f_bfscale) X(filter2_f_bfcolor) X(filter2_f_bfalpha) \
    X(filter2_f_bfscale) X(filter3_f_bfcolor) X(filter3_f_bfalpha) X(filter3_f_bfscale) X(filter4_f_bfcolor) \
    X(filter4_f_bfalpha) X(filter4_f_bfscale) \
    X(cworld_v) X(cworld_f) X(cworld_f_atest) X(cscreen_v) X(cscreen_f) X(cscreen_f_atest) \
    X(ccar_v) X(ccar_f) X(ccar_f_atest) X(cmask_v) X(cmask_f) X(cmask_f_atest) \
    X(cparticle_v) X(cparticle_f) X(cparticle_f_atest) \
    X(csky_v) X(csky_f) X(csky_f_atest) X(cucap_v) \
    X(cworldhl_v) X(cworldhl_f) X(cworldhl_f_atest) \
    X(ccar_reflect_v) X(ccar_reflect_f) X(ccar_reflect_f_atest) X(filter4_sq_f) X(cpip_f) X(cpip_f_atest)

extern "C" {
#define NFSU_DECLARE_SHADER(name) extern const unsigned char shader_##name[];
NFSU_SHADERS(NFSU_DECLARE_SHADER)
unsigned g_slotWaitUs;      // all the time the game's thread has waited in beginFrame; read by vita/essai.c
}

// How far the sun hides (d3dsun.c), for the log and the check build.
extern "C" { extern int VIT_gi_SunThreshold; }

namespace pf { namespace gxm {

namespace
{

struct ShaderBinary
{
    const char*             name;
    const unsigned char*    data;
};

#define NFSU_SHADER_ENTRY(name) { #name, shader_##name },
const ShaderBinary s_binaries[] = { NFSU_SHADERS(NFSU_SHADER_ENTRY) };

const unsigned char* binary(const char* name)
{
    for (const ShaderBinary& b : s_binaries)
    {
        if (strcmp(b.name, name) == 0)
            return b.data;
    }
    return nullptr;
}

std::string s_shaderDirectory;

// A program compiled on the console, kept for the life of the process; null when it is absent.
const unsigned char* fileBinary(const char* name)
{
    FILE* f = s_shaderDirectory.empty() ? nullptr : fopen((s_shaderDirectory + "/" + name + ".gxp").c_str(), "rb");
    if (!f)
        return nullptr;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    void* data = size > 0 ? memalign(16, size_t(size)) : nullptr;
    const bool ok = data && fread(data, 1, size_t(size), f) == size_t(size)
                    && sceGxmProgramCheck(static_cast<const SceGxmProgram*>(data)) >= 0;
    fclose(f);
    if (!ok)
    {
        free(data);
        logError("shader %s.gxp cannot be used", name);
        return nullptr;
    }
    return static_cast<const unsigned char*>(data);
}

uint32_t alignUp(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

// Hitch log: a pool or heap grew by bytes in us.
void growth(uint32_t bytes, uint32_t us)
{
    perf::event(perf::EventGpuGrowths, 1);
    perf::event(perf::EventGpuGrowthKb, bytes / 1024);
    perf::event(perf::EventGpuGrowthUs, us);
}

const uint32_t SlotVertexBytes = 4 * 1024 * 1024;
const uint32_t SlotDraws = 16384;
const uint32_t SlotConstants = 512 * 1024;      // floats
const uint32_t SlotScenes = 1024;
const uint32_t SlotViewports = 2048;
const uint32_t NotificationBase = 8;            // notification words 0..7 belong to the present path

SceGxmTextureFormat textureFormat(texture::Format format)
{
    switch (format)
    {
    case texture::FormatBC1: return SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR;
    case texture::FormatBC2: return SCE_GXM_TEXTURE_FORMAT_UBC2_ABGR;
    case texture::FormatBC3: return SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR;
    default:                 return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB;
    }
}

// One level of a swizzled texture from rows of pitch bytes.
void writeSwizzled(const Texture& t, uint32_t face, uint32_t level, const void* data, uint32_t pitch)
{
    const render::TextureDesc& d = t.desc;
    uint8_t* base = static_cast<uint8_t*>(t.data) + face * t.faceStride;
    texture::swizzleLevel(d.format, d.width, d.height, level, data, pitch,
                          base + texture::levelOffset(d.format, d.width, d.height, level));
}

// The smallest alpha of a written level of a 2D texture (render::TextureStorage::levelAlpha).
void noteAlpha(Texture& t, uint32_t level, const void* data, uint32_t pitch)
{
    const render::TextureDesc& d = t.desc;
    if (d.cube || d.target || level >= 16)
        return;
    t.levelAlpha[level].store(t.alphaKnown(level) ? texture::minAlpha(d.format, d.width, d.height, level, data, pitch) : 0,
                              std::memory_order_relaxed);
}

void copyAlpha(Texture& to, const Texture& from)
{
    to.alphaWrites = from.alphaWrites;
    for (uint32_t level = 0; level < 16; ++level)
        to.levelAlpha[level].store(from.levelAlpha[level].load(std::memory_order_relaxed), std::memory_order_relaxed);
}

SceGxmBlendFactor blendFactor(uint8_t factor)
{
    switch (factor)
    {
    case 1:  return SCE_GXM_BLEND_FACTOR_ZERO;
    case 3:  return SCE_GXM_BLEND_FACTOR_SRC_COLOR;
    case 4:  return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5:  return SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    case 6:  return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7:  return SCE_GXM_BLEND_FACTOR_DST_ALPHA;
    case 8:  return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 9:  return SCE_GXM_BLEND_FACTOR_DST_COLOR;
    case 10: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 11: return SCE_GXM_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return SCE_GXM_BLEND_FACTOR_ONE;       // ONE (the layer resolves BLENDFACTOR, INVBLENDFACTOR)
    }
}

// The alpha channel reads the alpha of a colour factor, as in Direct3D.
SceGxmBlendFactor alphaFactor(SceGxmBlendFactor factor)
{
    switch (factor)
    {
    case SCE_GXM_BLEND_FACTOR_SRC_COLOR:           return SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    case SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case SCE_GXM_BLEND_FACTOR_DST_COLOR:           return SCE_GXM_BLEND_FACTOR_DST_ALPHA;
    case SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case SCE_GXM_BLEND_FACTOR_SRC_ALPHA_SATURATE:  return SCE_GXM_BLEND_FACTOR_ONE;
    default:                                       return factor;
    }
}

// Program variant: 0 plain, 1 alpha test, 2.. blend factor outputs (FrameRenderer::Variants).
uint32_t variant(const render::DrawState& state)
{
    return state.factorOutput ? 1u + state.factorOutput : state.alphaTest ? 1u : 0u;
}

SceGxmAttributeFormat attributeFormat(uint8_t type, uint8_t* components)
{
    switch (type)
    {
    case render::TypeFloat1:  *components = 1; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
    case render::TypeFloat2:  *components = 2; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
    case render::TypeFloat3:  *components = 3; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
    case render::TypeFloat4:  *components = 4; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
    case render::TypeColor:
    case render::TypeUByte4N: *components = 4; return SCE_GXM_ATTRIBUTE_FORMAT_U8N;
    case render::TypeUByte4:  *components = 4; return SCE_GXM_ATTRIBUTE_FORMAT_U8;
    case render::TypeShort2:  *components = 2; return SCE_GXM_ATTRIBUTE_FORMAT_S16;
    case render::TypeShort4:  *components = 4; return SCE_GXM_ATTRIBUTE_FORMAT_S16;
    default:                  *components = 4; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
    }
}

SceGxmPrimitiveType primitiveType(uint8_t primitive)
{
    return primitive == render::PrimitiveStrip ? SCE_GXM_PRIMITIVE_TRIANGLE_STRIP
         : primitive == render::PrimitiveFan ? SCE_GXM_PRIMITIVE_TRIANGLE_FAN : SCE_GXM_PRIMITIVE_TRIANGLES;
}

bool powerOfTwo(uint32_t v)
{
    return v && !(v & (v - 1));
}

// Default uniform buffer bytes of a program: its own size, and at least what the fields write.
uint32_t uniformBytes(const SceGxmProgram* program, const render::UniformField* fields,
                      const std::vector<const SceGxmProgramParameter*>& parameters)
{
    uint32_t bytes = sceGxmProgramGetDefaultUniformBufferSize(program);
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        if (parameters[i])
            bytes = std::max<uint32_t>(bytes, (sceGxmProgramParameterGetResourceIndex(parameters[i]) + fields[i].count) * 4);
    }
    return alignUp(bytes, 16);
}

}

void setShaderDirectory(const char* directory)
{
    s_shaderDirectory = directory;
}

// ---- HostArena -----------------------------------------------------------------------------------------------------

HostArena::~HostArena()
{
    for (uint8_t* b : m_blocks)
        delete[] b;
}

void* HostArena::allocate(uint32_t size)
{
    size = alignUp(size, 16);
    if (m_block < m_blocks.size() && m_used + size > BlockSize)
    {
        ++m_block;
        m_used = 0;
    }
    if (m_block == m_blocks.size())
        m_blocks.push_back(new uint8_t[BlockSize]);
    void* p = m_blocks[m_block] + m_used;
    m_used += size;
    return p;
}

// ---- FramePool -----------------------------------------------------------------------------------------------------

FramePool::~FramePool()
{
    for (Chunk& c : m_chunks)
    {
        sceGxmUnmapMemory(c.base);
        sceKernelFreeMemBlock(c.uid);
    }
}

void FramePool::begin(uint32_t frameIndex, Finished finished, void* context)
{
    m_frame = frameIndex;
    m_finished = finished;
    m_context = context;
    if (m_current >= 0)
        m_chunks[m_current].lastUse = frameIndex;
}

int FramePool::freeChunk(uint32_t minimum)
{
    for (size_t i = 0; i < m_chunks.size(); ++i)
    {
        Chunk& c = m_chunks[i];
        if (int(i) != m_current && c.size >= minimum && (c.lastUse == 0 || m_finished(m_context, c.lastUse)))
        {
            c.used = 0;
            return int(i);
        }
    }
    const uint32_t size = alignUp(std::max(minimum, m_chunkSize), 4096);
    const bool timed = perf::hitch();
    const uint32_t start = timed ? perf::now() : 0;
    const SceUID uid = sceKernelAllocMemBlock(m_name, SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW, size, nullptr);
    if (uid < 0)
        fatal("gxm: %s: out of memory for %u KB: 0x%08x", m_name, size / 1024, uid);
    void* base = nullptr;
    sceKernelGetMemBlockBase(uid, &base);
    if (sceGxmMapMemory(base, size, SCE_GXM_MEMORY_ATTRIB_READ) < 0)
        fatal("gxm: %s: sceGxmMapMemory failed", m_name);
    m_chunks.push_back(Chunk{ uid, static_cast<uint8_t*>(base), size, 0, 0 });
    logInfo("gxm: %s pool +%u KB", m_name, size / 1024);
    if (timed)
        growth(size, perf::now() - start);
    return int(m_chunks.size() - 1);
}

void* FramePool::allocate(uint32_t size, uint32_t alignment)
{
    if (m_current >= 0)
    {
        Chunk& c = m_chunks[m_current];
        const uint32_t start = alignUp(c.used, alignment);
        if (start + size <= c.size)
        {
            c.used = start + size;
            c.lastUse = m_frame;
            return c.base + start;
        }
    }
    m_current = freeChunk(size + alignment);
    Chunk& c = m_chunks[m_current];
    c.used = size;
    c.lastUse = m_frame;
    return c.base;
}

void* FramePool::take(uint32_t minimum, uint32_t* size)
{
    m_current = freeChunk(minimum);
    Chunk& c = m_chunks[m_current];
    c.used = c.size;
    c.lastUse = m_frame;
    *size = c.size;
    return c.base;
}

// ---- GpuHeap -------------------------------------------------------------------------------------------------------

GpuHeap::GpuHeap(const char* name, SceKernelMemBlockType type, uint32_t chunkSize, uint32_t attributes,
                 uint32_t phycontReserve)
    :   m_name(name), m_type(type), m_chunkSize(chunkSize), m_attributes(attributes), m_phycontReserve(phycontReserve)
{
}

GpuHeap::~GpuHeap()
{
    for (Chunk* c : m_chunks)
    {
        sceGxmUnmapMemory(c->base);
        sceKernelFreeMemBlock(c->uid);
        delete c;
    }
}

// One block of the type: the full size first, then halved down to the least that holds the request (UG2 Vita's
// heap does the same). A 16 MB chunk failed with several MB still free and crashed Carbon's career NIS load (issue #8).
static SceUID allocChunk(const char* name, SceKernelMemBlockType type, uint32_t* size, uint32_t minimum)
{
    const uint32_t granularity = type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW ? 256 * 1024
                               : type == SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW ? 1024 * 1024 : 4096;
    const uint32_t least = alignUp(std::max<uint32_t>(minimum, 1024 * 1024), granularity);
    uint32_t s = alignUp(*size, granularity);
    SceUID uid = sceKernelAllocMemBlock(name, type, s, nullptr);
    while (uid < 0 && s > least)
    {
        s = std::max(least, alignUp(s / 2, granularity));
        uid = sceKernelAllocMemBlock(name, type, s, nullptr);
    }
    if (uid >= 0)
        *size = s;
    return uid;
}

bool GpuHeap::addChunk(uint32_t minimum, bool allowEmergencyPhycont, bool allowUserMain)
{
    const bool phycont = m_type == SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW;
    const uint32_t wanted = std::max(minimum, m_chunkSize);
    uint32_t size = wanted;
    const bool timed = perf::hitch();
    const uint32_t start = timed ? perf::now() : 0;
    SceUID uid = -1;
    bool hitReserve = false;
    bool dedicated = false, kept = false;
    if (phycont && m_phycontReserve > 0)
    {
        SceKernelFreeMemorySizeInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetFreeMemorySize(&info) >= 0)
        {
            const uint32_t freePhy = info.size_phycont > 0 ? uint32_t(info.size_phycont) : 0u;
            const uint32_t least = alignUp(std::max<uint32_t>(minimum, 1024u * 1024u), 1024u * 1024u);
            if (freePhy >= m_phycontReserve + least)
            {
                const uint32_t avail = (freePhy - m_phycontReserve) & ~(1024u * 1024u - 1u);
                size = std::min(wanted, avail);
                uid = allocChunk(m_name, m_type, &size, minimum);
            }
            else
            {
                hitReserve = true;
            }
        }
    }
    else
    {
        uid = allocChunk(m_name, m_type, &size, minimum);
        kept = phycont && uid >= 0;
    }
    if (uid < 0 && phycont)
    {
        // The physically contiguous pool is small (26 MB free at startup), and SceAvPlayer's hardware H.264 decoder
        // needs 17 MB of phycont (13 MB 1 MB-aligned DPB + 3 MB YUV output frames + 1 MB workspace): video memory
        // next, main memory last. Main memory first starved the render targets (run 267, career start: free user -2 MB, cdram 39 MB).
        size = wanted;
        uid = allocChunk(m_name, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, &size, minimum);
        if (uid >= 0)
        {
            if (hitReserve)
            {
                if (!m_loggedReserve)
                {
                    m_loggedReserve = true;
                    logInfo("gxm: %s heap: keeping %u KB phycont reserved for movies, overflowing to video memory",
                            m_name, unsigned(m_phycontReserve / 1024));
                }
            }
            else
            {
                logInfo("gxm: %s heap: phycont memory used up, chunk in video memory", m_name);
            }
        }
    }
    if (uid < 0 && allowUserMain && (phycont || m_type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW))
    {
        // Video memory is shared with the buffer heap's overflow above: main memory as a bounded last resort.
        // Keep 6 MB of USER_MAIN free so sceGxmCreateRenderTarget, FramePool, SceGxmShaderPatcher and host allocations
        // never hit SCE_GXM_ERROR_OUT_OF_MEMORY (0x805b0002) during mode transitions (e.g. Challenge -> Race Wars).
        static constexpr uint32_t UserMainReserve = 6u * 1024u * 1024u;
        SceKernelFreeMemorySizeInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetFreeMemorySize(&info) >= 0)
        {
            const uint32_t freeUser = info.size_user > 0 ? uint32_t(info.size_user) : 0u;
            const uint32_t least = alignUp(std::max<uint32_t>(minimum, 1024u * 1024u), 4096u);
            if (freeUser >= UserMainReserve + least)
            {
                const uint32_t avail = (freeUser - UserMainReserve) & ~4095u;
                const uint32_t userWanted = std::max(minimum, std::min(wanted, 2u * 1024u * 1024u));
                size = std::min(userWanted, avail);
                uid = allocChunk(m_name, SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW, &size, minimum);
                if (uid >= 0)
                    logInfo("gxm: %s heap: video memory used up, +%u KB chunk in main memory (free user %u KB)",
                            m_name, unsigned(size / 1024u), unsigned(freeUser / 1024u));
            }
            else if (!m_loggedUserReserve)
            {
                m_loggedUserReserve = true;
                logInfo("gxm: %s heap: keeping %u KB USER_MAIN reserved for render targets/runtime (free user %u KB)",
                        m_name, unsigned(UserMainReserve / 1024u), unsigned(freeUser / 1024u));
            }
        }
    }
    if (uid < 0 && allowEmergencyPhycont && (phycont || m_type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW))
    {
        // OOM rescue when both CDRAM and USER_MAIN (above UserMainReserve) are exhausted:
        // - For large single textures (> 1 MB on CDRAM heap, e.g. 4 MB 1024x1024 car vinyl composites), allocate a
        //   dedicated exact-size phycont chunk so releasing that texture returns the whole block immediately.
        // - For vertex/index buffers or smaller textures facing imminent D3DERR_OUTOFVIDEOMEMORY crash (e.g. browsing
        //   cars in FeCarSelect while 17 MB of movie phycont sits idle), borrow a small shared 1 MB (or exact aligned)
        //   phycont chunk that automatically drains and frees back to phycont once CDRAM headroom returns.
        size = alignUp(std::max<uint32_t>(minimum, 1024u * 1024u), 1024u * 1024u);
        uid = sceKernelAllocMemBlock(m_name, SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, size, nullptr);
        if (uid >= 0)
        {
            dedicated = (m_type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW && minimum > 1024u * 1024u);
            if (!dedicated)
                logInfo("gxm: %s heap: OOM emergency +%u KB chunk in phycont (cdram/user exhausted)",
                        m_name, unsigned(size / 1024u));
        }
    }
    if (uid < 0)
        return false;
    void* base = nullptr;
    sceKernelGetMemBlockBase(uid, &base);
    if (sceGxmMapMemory(base, size, SceGxmMemoryAttribFlags(m_attributes)) < 0)
    {
        sceKernelFreeMemBlock(uid);
        return false;
    }
    Chunk* c = new Chunk{ uid, static_cast<uint8_t*>(base), size, dedicated, {}, {}, kept };
    c->addHole(0, size);
    m_chunks.push_back(c);
    m_totalBytes += size;
    if (dedicated)
        logInfo("gxm: %s heap: dedicated emergency +%u KB in phycont, %u of %u KB in use",
                m_name, size / 1024, m_usedBytes / 1024, m_totalBytes / 1024);
    else
        logInfo("gxm: %s heap +%u KB, %u of %u KB in use", m_name, size / 1024, m_usedBytes / 1024, m_totalBytes / 1024);
    if (timed)
        growth(size, perf::now() - start);
    return true;
}

// Watchdog thread: sizes only, read without the game thread's cooperation (approximate, never walked).
void GpuHeap::appendHostUse(std::string& line, const char* name) const
{
    char text[96];
    snprintf(text, sizeof(text), " %s_blocks %u %s_kb %u", name, unsigned(m_used.size()), name,
             unsigned(m_totalBytes / 1024));
    line += text;
}

uint32_t GpuHeap::largestHole() const
{
    uint32_t largest = 0;
    for (const Chunk* c : m_chunks)
        if (!c->bySize.empty())
            largest = std::max(largest, c->bySize.rbegin()->first);
    return largest;
}

void GpuHeap::failed(uint32_t size)
{
    // The first few, then every 64th: a run out of memory can fail every frame.
    if (++m_failures > 4 && m_failures % 64)
        return;
    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    sceKernelGetFreeMemorySize(&info);
    logError("gxm: %s heap: no memory for %u KB (%u of %u KB in use, %u chunks, largest hole %u KB; free user %u KB, "
             "cdram %u KB, phycont %u KB; failure %u)", m_name, size / 1024, m_usedBytes / 1024, m_totalBytes / 1024,
             unsigned(m_chunks.size()), largestHole() / 1024, unsigned(info.size_user / 1024),
             unsigned(info.size_cdram / 1024), unsigned(info.size_phycont / 1024), m_failures);
}

void* GpuHeap::take(Chunk* c, std::map<uint32_t, uint32_t>::iterator hole, uint32_t start, uint32_t size)
{
    const uint32_t holeStart = hole->first, holeEnd = hole->first + hole->second;
    c->eraseHole(hole);
    if (start > holeStart)
        c->addHole(holeStart, start - holeStart);
    if (start + size < holeEnd)
        c->addHole(start + size, holeEnd - (start + size));
    void* p = c->base + start;
    m_used[p] = std::make_pair(c, size);
    m_usedBytes += size;
    return p;
}

// Best fit by hole size in the first chunk that has a big enough hole. Hole offsets are multiples of 16, so a hole of
// size + alignment - 16 bytes always fits. The first-fit walk over every hole (std::map order) cost up to ~1 ms per
// streaming frame with a fragmented heap (run 392); it stays as the fallback for holes that fit only by their
// alignment.
void* GpuHeap::tryAllocate(uint32_t size, uint32_t alignment)
{
    size = alignUp(size ? size : 1, 16);
    const uint32_t need = size + (alignment > 16 ? alignment - 16 : 0);
    for (Chunk* c : m_chunks)
    {
        if (c->dedicated)
            continue;
        auto best = c->bySize.lower_bound(std::make_pair(need, 0u));
        if (best != c->bySize.end())
        {
            auto hole = c->holes.find(best->second);
            return take(c, hole, alignUp(hole->first, alignment), size);
        }
    }
    for (Chunk* c : m_chunks)
    {
        if (c->dedicated)
            continue;
        for (auto it = c->holes.begin(); it != c->holes.end(); ++it)
        {
            const uint32_t start = alignUp(it->first, alignment);
            if (start + size <= it->first + it->second)
                return take(c, it, start, size);
        }
    }
    return nullptr;
}

void* GpuHeap::allocate(uint32_t size, uint32_t alignment, bool allowEmergencyPhycont, bool allowUserMain)
{
    if (void* p = tryAllocate(size, alignment))
        return p;
    size = alignUp(size ? size : 1, 16);
    // Memblock bases are at least 4 KB aligned (256 KB for CDRAM, 1 MB for phycont), so alignments <= 4096
    // need no padding on a fresh chunk (avoids rounding 4096 KB textures up to 4352 KB).
    const uint32_t minChunk = alignment <= 4096 ? size : size + alignment;
    if (!addChunk(minChunk, allowEmergencyPhycont, allowUserMain))
        return nullptr;
    Chunk* added = m_chunks.back();
    if (added->dedicated && !added->holes.empty())
        return take(added, added->holes.begin(), 0, size);
    return tryAllocate(size, alignment);
}

void GpuHeap::reserve(uint32_t bytes)
{
    while (m_totalBytes + m_chunkSize <= bytes && addChunk(m_chunkSize, false, false))
        ;
}

void GpuHeap::free(void* pointer)
{
    auto it = m_used.find(pointer);
    if (it == m_used.end())
        return;
    Chunk* c = it->second.first;
    uint32_t start = uint32_t(static_cast<uint8_t*>(pointer) - c->base);
    uint32_t size = it->second.second;
    m_used.erase(it);
    m_usedBytes -= size;
    auto next = c->holes.lower_bound(start);
    if (next != c->holes.end() && next->first == start + size)
    {
        size += next->second;
        next = c->eraseHole(next);
    }
    if (next != c->holes.begin())
    {
        auto previous = std::prev(next);
        if (previous->first + previous->second == start)
        {
            start = previous->first;
            size += previous->second;
            c->eraseHole(previous);
        }
    }
    c->addHole(start, size);
    // An empty chunk goes back to the system (but the first one stays): the heaps grew in load peaks and kept that
    // memory for good, and a later render target found no main memory left (run 266, career start: GXM out of
    // memory after a fifth gxm_buffers chunk). Without movies nothing but the buffers uses the contiguous pool: its
    // chunks stay. BG&E's 2 MB buffers renamed while the GPU reads them took and gave back a third one all the time.
    if (size == c->size && (c->dedicated || (c != m_chunks.front() && !c->kept)))
    {
        m_chunks.erase(std::find(m_chunks.begin(), m_chunks.end(), c));
        sceGxmUnmapMemory(c->base);
        sceKernelFreeMemBlock(c->uid);
        m_totalBytes -= c->size;
        logInfo("gxm: %s heap -%u KB%s, %u of %u KB in use", m_name, c->size / 1024,
                c->dedicated ? " (dedicated phycont)" : "", m_usedBytes / 1024, m_totalBytes / 1024);
        delete c;
    }
}

// ---- Initialisation ------------------------------------------------------------------------------------------------

bool FrameRenderer::init(SceGxmContext* context, SceGxmShaderPatcher* patcher, volatile unsigned int* notifications)
{
    m_context = context;
    m_patcher = patcher;
    m_main.context = context;
    sceGxmSetYuvProfile(m_context, 0, SCE_GXM_YUV_PROFILE_BT601_STANDARD);
    sceGxmSetYuvProfile(m_context, 1, SCE_GXM_YUV_PROFILE_BT709_STANDARD);
    m_uploadLock = new Mutex("gxm_uploads");
    m_uploadDone = new CondVar("gxm_uploads", *m_uploadLock);
    m_precomputed = Config::getBool("gxm_precomputed", true);
    logInfo("gxm: %s draws", m_precomputed ? "precomputed" : "immediate");
    m_cullSwap = Config::getBool("cull_swap", false);
    if (m_cullSwap)
        logInfo("gxm: cull winding swapped (cull_swap=on)");
    static const char* const DrawOrders[] = { "sorted", "game" };
    m_drawSort = Config::getChoice("alpha_draw_order", DrawOrders, 2, 0) == 0;
    logInfo("gxm: alpha-tested draws %s (alpha_draw_order=%s)", m_drawSort ? "after opaque draws" : "in game order",
            m_drawSort ? "sorted" : "game");
    // When hardware movies (SceAvPlayer) are enabled, keep 17 MB of the Vita's 26 MB phycont pool reserved so
    // SceVideodec's exact 17 MB (13 MB 1 MB-aligned DPB + 3 MB YUV output frames + 1 MB workspace) can always
    // allocate. Using 4 MB chunks for both heaps minimizes CDRAM fragmentation and returns empty chunks promptly.
    const bool reserveForMovies = Config::getBool("hw_movies", true) && !Config::getBool("skip_movies", false);
    const uint32_t texChunk = reserveForMovies ? 4u * 1024u * 1024u : 16u * 1024u * 1024u;
    const uint32_t bufChunk = reserveForMovies ? 4u * 1024u * 1024u : 8u * 1024u * 1024u;
    const uint32_t phycontReserve = reserveForMovies ? 17u * 1024u * 1024u : 0u;
    if (reserveForMovies)
        logInfo("gxm: reserving %u MB phycont for hardware movies (tex chunk %u MB, buf chunk %u MB)",
                unsigned(phycontReserve / (1024u * 1024u)), unsigned(texChunk / (1024u * 1024u)),
                unsigned(bufChunk / (1024u * 1024u)));
    m_textureHeap = new GpuHeap("gxm_textures", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, texChunk,
                                SCE_GXM_MEMORY_ATTRIB_RW);
    m_bufferHeap = new GpuHeap("gxm_buffers", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, bufChunk,
                               SCE_GXM_MEMORY_ATTRIB_READ, phycontReserve);
    // irisEng: the game ends up with these three chunks as soon as a level has been drawn for a while, and keeps them.
    // Adding the third in the middle of the game stopped it for 95 ms (measured on the console).
    if (!reserveForMovies)
        m_bufferHeap->reserve(24u * 1024u * 1024u);

    // Programs.
    // The fog programs come from files; without the complete set, draws keep the plain programs.
    std::vector<std::pair<std::string, const unsigned char*>> loaded;
    render::g_fogPrograms = true;
    for (const char* name : { "ff_fog_v", "ff_color_fog_f", "ff_color_fog_f_atest", "ff_tex_fog_f", "ff_tex_fog_f_atest",
                              "ff_proj_fog_f", "ff_proj_fog_f_atest", "ff_multi_v", "ff_multi_f", "ff_blend_fog_f",
                              "ff_blend_fog_f_atest", "ff_blend_proj_fog_f", "ff_blend_proj_fog_f_atest", "ff_multi_one_f",
                              "ff_multi_simple_f", "ff_multi_sum_f", "ff_mod_fog_f", "ff_multi_mix_f", "ff_haze_v", "ff_haze_f",
                              "ff_near_v", "ff_fog_near_v",
                              "ff_multi_twice_f", "ff_ramp_f",
                              "smoke_v", "smoke_depth_f", "smoke_f",
                              "smoke_depth4_f", "smoke_edge2_v", "smoke_edge2_f", "smoke_edge4_v", "smoke_edge4_f",
                              "smoke_short4_f", "smoke_short2_f", "smoke_patch2_v", "smoke_patch2_f", "smoke_patch4_v", "smoke_patch4_f",
                              "smoke_low_f", "smoke_mask_f", "smoke_plain_v", "smoke_plain_f" })
    {
        const unsigned char* data = fileBinary(name);
        loaded.emplace_back(name, data);
        render::g_fogPrograms = render::g_fogPrograms && (data || !strncmp(name, "smoke", 5));
    }
    logInfo("gxm: fog programs %s", render::g_fogPrograms ? "loaded" : "absent, no fog");
    auto registerProgram = [this, &loaded](const char* name, SceGxmShaderPatcherId* id) -> const SceGxmProgram* {
        const unsigned char* data = binary(name);
        for (const auto& l : loaded)
            if (l.first == name)
                data = l.second;
        if (!data)
            fatal("shader %s is not linked", name);
        const SceGxmProgram* program = reinterpret_cast<const SceGxmProgram*>(data);
        if (sceGxmProgramCheck(program) < 0 || sceGxmShaderPatcherRegisterProgram(m_patcher, program, id) < 0)
            fatal("shader %s cannot be registered", name);
        return program;
    };
    for (int v = 0; v < render::VpCount; ++v)
    {
        const render::VertexProgramInfo& info = render::vertexProgram(render::VertexProgram(v));
        VertexProgram& p = m_vertexPrograms[v];
        if ((v == render::VpFixedFog || v == render::VpFixedMulti || v == render::VpFixedHaze || v >= render::VpFixedNear) && !render::g_fogPrograms)
        {
            p = m_vertexPrograms[v == render::VpFixedMulti ? render::VpFixedScreen : render::VpFixed];
            continue;
        }
        p.program = registerProgram(info.name, &p.id);
        for (uint8_t i = 0; i < info.fieldCount; ++i)
            p.fields.push_back(sceGxmProgramFindParameterByName(p.program, info.fields[i].name));
        p.uniformBytes = uniformBytes(p.program, info.fields, p.fields);
    }
    for (int f = 0; f < render::FpCount; ++f)
    {
        const render::FragmentProgramInfo& info = render::fragmentProgram(render::FragmentProgram(f));
        for (int v = 0; v < Variants; ++v)
        {
            // Without the variant: the plain program (the layer never selects it).
            if ((v == 1 && (f == render::FpClear || f == render::FpFilter4Sq)) || (v >= 2 && !info.blendFactor))
            {
                m_fragmentPrograms[f][v] = m_fragmentPrograms[f][0];
                m_fragmentPrograms[f][v].owned = false;
                continue;
            }
            if ((f == render::FpFixedMulti || f >= render::FpFixedMultiOne) && (v == 1 || !render::g_fogPrograms))
            {
                // Full-screen effects have no alpha test.
                m_fragmentPrograms[f][v] = render::g_fogPrograms ? m_fragmentPrograms[f][0]     // v is 1
                                                                 : m_fragmentPrograms[render::FpFixedTexture][v];
                m_fragmentPrograms[f][v].owned = false;
                continue;
            }
            if (f >= render::FpFixedColorFog && f <= render::FpFixedProjectedFog && !render::g_fogPrograms)
            {
                m_fragmentPrograms[f][v] = m_fragmentPrograms[f - render::FpFixedColorFog + render::FpFixedColor][v];
                m_fragmentPrograms[f][v].owned = false;
                continue;
            }
            if (f >= render::FpFixedBlend && !render::g_fogPrograms)
            {
                m_fragmentPrograms[f][v] = m_fragmentPrograms[f - render::FpFixedBlend + render::FpFixedTexture][v];
                m_fragmentPrograms[f][v].owned = false;
                continue;
            }
            // world_f serves world and worldbone: register it once.
            if (f == render::FpWorldBone)
            {
                m_fragmentPrograms[f][v] = m_fragmentPrograms[render::FpWorld][v];
                m_fragmentPrograms[f][v].owned = false;
                continue;
            }
            char name[64];
            snprintf(name, sizeof(name), "%s%s", info.name,
                     v == 1 ? "_atest" : render::factorSuffix(render::FactorOutput(v >= 2 ? v - 1 : 0)));
            FragmentProgram& p = m_fragmentPrograms[f][v];
            p.owned = true;
            p.program = registerProgram(name, &p.id);
            for (uint8_t i = 0; i < info.fieldCount; ++i)
                p.fields.push_back(sceGxmProgramFindParameterByName(p.program, info.fields[i].name));
            p.uniformBytes = uniformBytes(p.program, info.fields, p.fields);
            for (uint8_t s = 0; s < info.samplers; ++s)
            {
                char sampler[8] = "uTex0";
                sampler[4] = char('0' + s);
                const SceGxmProgramParameter* parameter = sceGxmProgramFindParameterByName(p.program, sampler);
                p.units[s] = parameter ? sceGxmProgramParameterGetResourceIndex(parameter) : 0;
            }
        }
    }

    // 0..65535 for draws without indices.
    m_sequenceUid = sceKernelAllocMemBlock("gxm_sequence", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW, 132 * 1024, nullptr);
    if (m_sequenceUid < 0)
        return false;
    void* sequence = nullptr;
    sceKernelGetMemBlockBase(m_sequenceUid, &sequence);
    sceGxmMapMemory(sequence, 132 * 1024, SCE_GXM_MEMORY_ATTRIB_READ);
    m_sequence = static_cast<uint16_t*>(sequence);
    m_depthQuad = reinterpret_cast<float*>(m_sequence + 65536);
    for (uint32_t i = 0; i < 65536; ++i)
        m_sequence[i] = uint16_t(i);

    // Frame slots: host arrays, a GPU-read vertex arena each.
    m_arenaUid = sceKernelAllocMemBlock("gxm_frames", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_NC_RW,
                                        Slots * SlotVertexBytes, nullptr);
    if (m_arenaUid < 0)
        return false;
    void* arena = nullptr;
    sceKernelGetMemBlockBase(m_arenaUid, &arena);
    sceGxmMapMemory(arena, Slots * SlotVertexBytes, SCE_GXM_MEMORY_ATTRIB_READ);
    for (uint32_t i = 0; i < Slots; ++i)
    {
        Slot& s = m_slots[i];
        s.scenes.resize(SlotScenes);
        s.draws.resize(SlotDraws);
        s.viewports.resize(SlotViewports);
        s.constants.resize(SlotConstants);
        s.vertices = static_cast<uint8_t*>(arena) + i * SlotVertexBytes;
        s.done.address = notifications + NotificationBase + i;
        *s.done.address = 0;
        s.done.value = 0;
    }

    render::TextureDesc black = { texture::FormatARGB8888, 1, false, false, 8, 8 };
    m_black = static_cast<Texture*>(createTexture(black));
    if (!m_black)
        return false;
    memset(m_black->data, 0, m_black->bytes);
    for (uint32_t i = 0; i < 64; ++i)
        static_cast<uint8_t*>(m_black->data)[i * 4 + 3] = 0xff;
    bool smoke = Config::getInt("smoke_half", 1) != 0;
    for (const auto& l : loaded)
        smoke = smoke && (l.second || l.first.compare(0, 5, "smoke"));
    if (smoke)
    {
        SceGxmShaderPatcherId vertexId = nullptr, depthIds[2] = {}, id = nullptr;
        const SceGxmProgram* vertex = registerProgram("smoke_v", &vertexId);
        const SceGxmProgram* depths[2] = { registerProgram("smoke_depth_f", &depthIds[0]),
                                           registerProgram("smoke_depth4_f", &depthIds[1]) };
        const SceGxmProgram* put = registerProgram("smoke_f", &id);
        const auto unit = [](const SceGxmProgram* p)
        {
            const SceGxmProgramParameter* q = sceGxmProgramFindParameterByName(p, "uTex");
            return q ? sceGxmProgramParameterGetResourceIndex(q) : 0u;
        };
        const unsigned int depthUnits[2] = { unit(depths[0]), unit(depths[1]) };
        bool ready = initSmoke(vertex, vertexId, depthIds, id, depthUnits, unit(put));
        for (int k = 0; k < 2 && ready; ++k)
        {
            SceGxmShaderPatcherId edgeVertexId = nullptr, edgeId = nullptr;
            const SceGxmProgram* edgeVertex = registerProgram(k ? "smoke_edge4_v" : "smoke_edge2_v", &edgeVertexId);
            const SceGxmProgram* edge = registerProgram(k ? "smoke_edge4_f" : "smoke_edge2_f", &edgeId);
            if (m_smokeTargets[k].color)
                ready = initSmokeEdges(m_smokeTargets[k], edgeVertex, edgeVertexId, edge, edgeId);
            if (ready && m_smokeTargets[k].color)           // the shorter program
            {
                SceGxmShaderPatcherId shortId = nullptr;
                const SceGxmProgram* shorter = registerProgram(k ? "smoke_short4_f" : "smoke_short2_f", &shortId);
                SmokeTarget s = m_smokeTargets[k];
                ready = initSmokeEdges(s, edgeVertex, edgeVertexId, shorter, shortId);
                m_smokeTargets[k].shortEdges = s.edges;
                memcpy(m_smokeTargets[k].shortUnits, s.edgeUnits, sizeof(s.edgeUnits));
                if (!k && ready && m_smokeNext.color && m_smokeNext.depth != m_smokeTargets[0].depth)
                {   // the second run is laid in the same way, by its own depth
                    const SmokeTarget& first = m_smokeTargets[0];
                    m_smokeNext.edgeVertex = first.edgeVertex;
                    m_smokeNext.edges = first.edges;
                    m_smokeNext.shortEdges = first.shortEdges;
                    memcpy(m_smokeNext.edgeUnits, first.edgeUnits, sizeof(first.edgeUnits));
                    memcpy(m_smokeNext.shortUnits, first.shortUnits, sizeof(first.shortUnits));
                }
            }
            if (ready && m_smokeTargets[k].color)           // for the second picture of a frame
            {
                SceGxmShaderPatcherId patchVertexId = nullptr, patchId = nullptr;
                const SceGxmProgram* patchVertex = registerProgram(k ? "smoke_patch4_v" : "smoke_patch2_v", &patchVertexId);
                const SceGxmProgram* patch = registerProgram(k ? "smoke_patch4_f" : "smoke_patch2_f", &patchId);
                ready = initSmokePatch(m_smokeTargets[k], patchVertex, patchVertexId, patch, patchId);
            }
        }
        if (ready && !initSmokeMask(vertex, registerProgram))
        {
            m_smokeLow = nullptr;
            logError("gxm: smoke is laid with the long program everywhere");
        }
        if (!ready)
        {
            m_smoke = nullptr;
            logError("gxm: smoke stays at full size");
        }
    }
    initLists();
    return true;
}

void FrameRenderer::shutdown()
{
    if (m_uploadLock)
    {
        LockGuard guard(*m_uploadLock);
        while (!m_uploading.empty())
            m_uploadDone->wait();
    }
    shutdownLists();
    for (auto& v : m_vertexCache)
        sceGxmShaderPatcherReleaseVertexProgram(m_patcher, v.second.program);
    for (auto& f : m_fragmentCache)
        sceGxmShaderPatcherReleaseFragmentProgram(m_patcher, f.second.program);
    for (auto& t : m_targets)
        sceGxmDestroyRenderTarget(t.second);
    if (!render::g_fogPrograms)     // copies of other entries
        m_vertexPrograms[render::VpFixedFog].id = m_vertexPrograms[render::VpFixedMulti].id = m_vertexPrograms[render::VpFixedHaze].id = nullptr;
    for (VertexProgram& p : m_vertexPrograms)
        if (p.id)
            sceGxmShaderPatcherUnregisterProgram(m_patcher, p.id);
    for (int f = 0; f < render::FpCount; ++f)
        for (int v = 0; v < Variants; ++v)
            if (m_fragmentPrograms[f][v].owned && m_fragmentPrograms[f][v].id)
                sceGxmShaderPatcherUnregisterProgram(m_patcher, m_fragmentPrograms[f][v].id);
    delete m_textureHeap;
    delete m_bufferHeap;
    delete m_uploadDone;
    delete m_uploadLock;
    if (m_arenaUid >= 0)
        sceKernelFreeMemBlock(m_arenaUid);
    if (m_sequenceUid >= 0)
        sceKernelFreeMemBlock(m_sequenceUid);
}

// ---- Frames (game thread) ------------------------------------------------------------------------------------------

uint32_t FrameRenderer::completedFrame()
{
    for (Slot& s : m_slots)
    {
        if (s.inFlight && *s.done.address == s.done.value)
        {
            s.inFlight = false;
            m_completed = std::max(m_completed, s.frame.index);
        }
    }
    return m_completed;
}

render::Frame* FrameRenderer::beginFrame(uint32_t width, uint32_t height)
{
    const uint32_t index = m_lastIndex + 1;
    Slot& s = m_slots[index % Slots];
    if (s.inFlight)
    {
        const bool timed = perf::hitch();
        const uint32_t start = timed ? perf::now() : 0;
        // Every 10 s: how often the game thread found the slot's frame still on the GPU, and how long it waited.
        static uint32_t s_waits = 0, s_waitUs = 0, s_maxUs = 0, s_frames = 0, s_windowStart = 0;
        if (*s.done.address != s.done.value)
        {
            const uint32_t t0 = ticksUsLow();
            sceGxmNotificationWait(&s.done);
            const uint32_t us = ticksUsLow() - t0;
            ++s_waits;
            s_waitUs += us;
            g_slotWaitUs += us;
            s_maxUs = std::max(s_maxUs, us);
        }
        ++s_frames;
        const uint32_t now = ticksUsLow();
        if (!s_windowStart)
            s_windowStart = now;
        else if (now - s_windowStart >= 10000000)
        {
            logInfo("gxm: frame slot waits %u of %u frames, %.1f ms total, max %.1f ms", unsigned(s_waits),
                    unsigned(s_frames), s_waitUs / 1000.0, s_maxUs / 1000.0);
            s_waits = s_waitUs = s_maxUs = s_frames = 0;
            s_windowStart = now;
        }
        if (timed)
            perf::event(perf::EventFenceWaitUs, perf::now() - start);
        s.inFlight = false;
        // A worker whose job was taken over may still read the slot's draws.
        waitRecorders();
        m_completed = std::max(m_completed, s.frame.index);
    }
    completedFrame();
    freePending();

    // Back buffers of another size than the display are drawn offscreen and scaled when shown.
    const bool direct = width == 960 && height == 544;
    if (!direct && (!s.offscreen || s.offscreen->desc.width != width || s.offscreen->desc.height != height))
    {
        if (s.offscreen)
            release(s.offscreen);
        render::TextureDesc desc = { texture::FormatARGB8888, 1, false, true, uint16_t(width), uint16_t(height) };
        s.offscreen = static_cast<Texture*>(createTexture(desc));
    }

    m_lastIndex = index;
    render::Frame& f = s.frame;
    f.index = index;
    f.width = uint16_t(width);
    f.height = uint16_t(height);
    f.scenes = s.scenes.data();
    f.sceneCount = 0;
    f.sceneCapacity = uint32_t(s.scenes.size());
    f.draws = s.draws.data();
    f.drawCount = 0;
    f.drawCapacity = uint32_t(s.draws.size());
    f.viewports = s.viewports.data();
    f.viewportCount = 0;
    f.viewportCapacity = uint32_t(s.viewports.size());
    f.constants = s.constants.data();
    f.constantCount = 0;
    f.constantCapacity = uint32_t(s.constants.size());
    f.vertices = static_cast<uint8_t*>(s.vertices);
    f.vertexBytes = 0;
    f.vertexCapacity = SlotVertexBytes;
    f.resolve = nullptr;
    f.commands = nullptr;
    f.commandCount = 0;
    f.uploads = false;
    return &f;
}

void FrameRenderer::submitted(render::Frame* frame, uint32_t vblanks)
{
    Slot& s = m_slots[frame->index % Slots];
    s.vblanks = vblanks;
    s.done.value = frame->index;
    s.inFlight = true;
    m_lastSubmitted.store(frame->index, std::memory_order_release);
    if (s.offscreen)
        s.offscreen->lastUse = frame->index;
}

void FrameRenderer::freePending()
{
    size_t kept = 0;
    for (size_t i = 0; i < m_pending.size(); ++i)
    {
        // A texture is freed once no queued upload touches it either.
        if (m_pending[i].after <= m_completed
            && (m_pending[i].kind != 0 || uploadDone(static_cast<Texture*>(m_pending[i].object)->lastTicket)))
            destroy(m_pending[i].kind, m_pending[i].object);
        else
            m_pending[kept++] = m_pending[i];
    }
    m_pending.resize(kept);
}

void FrameRenderer::destroy(int kind, void* object)
{
    if (kind == 0)
    {
        Texture* t = static_cast<Texture*>(object);
        m_textureHeap->free(t->data);
        delete t;
    }
    else if (kind == 1)
    {
        Depth* d = static_cast<Depth*>(object);
        m_textureHeap->free(d->data);
        if (d->stencil)
            m_textureHeap->free(d->stencil);
        delete d;
    }
    else
    {
        Buffer* b = static_cast<Buffer*>(object);
        m_bufferHeap->free(b->data);
        delete b;
    }
}

void FrameRenderer::release(render::TextureStorage* texture)
{
    if (texture)
        m_pending.push_back(Pending{ 0, texture, texture->lastUse });
}

void FrameRenderer::release(render::DepthStorage* depth)
{
    if (depth)
        m_pending.push_back(Pending{ 1, depth, depth->lastUse });
}

void FrameRenderer::release(render::BufferStorage* buffer)
{
    if (buffer)
        m_pending.push_back(Pending{ 2, buffer, buffer->lastUse });
}

void FrameRenderer::drainPending()
{
    completedFrame();
    freePending();
    if (!m_pending.empty() && waitForPending())
        freePending();
}

int FrameRenderer::setTextureExternalYuv(render::TextureStorage* storage, const void* yuvData, uint32_t width,
                                         uint32_t height, uint32_t formatMode)
{
    if (!storage || !yuvData || width < 16 || height < 2)
        return -1;
    Texture* t = static_cast<Texture*>(storage);
    static const SceGxmTextureFormat Formats[8] = {
        SCE_GXM_TEXTURE_FORMAT_YUV420P2_CSC0,
        SCE_GXM_TEXTURE_FORMAT_YUV420P2_CSC1,
        SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC0,
        SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC1,
        SCE_GXM_TEXTURE_FORMAT_YUV420P3_CSC0,
        SCE_GXM_TEXTURE_FORMAT_YUV420P3_CSC1,
        SCE_GXM_TEXTURE_FORMAT_YVU420P3_CSC0,
        SCE_GXM_TEXTURE_FORMAT_YVU420P3_CSC1
    };
    const SceGxmTextureFormat fmt = Formats[formatMode & 7u];
    SceGxmTexture tex;
    memset(&tex, 0, sizeof(tex));
    int r = sceGxmTextureInitLinear(&tex, yuvData, fmt, width, height, 0);
    if (r < 0)
        return r;
    sceGxmTextureSetUAddrMode(&tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetMinFilter(&tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    static bool s_loggedTex = false;
    if (!s_loggedTex)
    {
        s_loggedTex = true;
        const int val = sceGxmTextureValidate(&tex);
        const uint32_t* cw = reinterpret_cast<const uint32_t*>(&tex);
        logInfo("gxm: ext yuv fmt=0x%08x %ux%u data=%p validate=0x%08x cw=[%08x %08x %08x %08x]",
                unsigned(fmt), unsigned(width), unsigned(height), yuvData, unsigned(val),
                unsigned(cw[0]), unsigned(cw[1]), unsigned(cw[2]), unsigned(cw[3]));
    }
    {
        LwLockGuard guard(m_extTexLock);
        t->extTexture = tex;
        t->external.store(true, std::memory_order_release);
    }
    t->levelAlpha[0].store(255, std::memory_order_relaxed);
    return 0;
}

void FrameRenderer::clearTextureExternal(render::TextureStorage* storage)
{
    if (!storage)
        return;
    Texture* t = static_cast<Texture*>(storage);
    LwLockGuard guard(m_extTexLock);
    t->external.store(false, std::memory_order_release);
}

void FrameRenderer::waitIdle()
{
    const uint32_t target = m_lastSubmitted.load(std::memory_order_acquire);
    for (int i = 0; i < 500 && completedFrame() < target; ++i)
        sceKernelDelayThread(1000);
}

// ---- Resources (game thread) ---------------------------------------------------------------------------------------

// Textures the game released wait in m_pending until the frame after their release is finished, so a load that
// releases one world and creates the next can run the heap dry with megabytes about to be freed. Before failing:
// free what is finished, then wait (at most 200 ms) for the submitted frames the rest waits for. The frame being
// recorded cannot finish meanwhile.
void* FrameRenderer::allocateTexture(uint32_t bytes, uint32_t alignment, bool allowEmergencyPhycont)
{
    return allocateFrom(m_textureHeap, bytes, alignment, allowEmergencyPhycont);
}

void* FrameRenderer::allocateFrom(GpuHeap* heap, uint32_t bytes, uint32_t alignment, bool allowEmergencyPhycont)
{
    // 1. Fast path: reuse an existing hole without growing any OS memblock.
    void* p = heap->tryAllocate(bytes, alignment);
    if (p)
        return p;

    // 2. Drain already-completed released resources BEFORE allocating a new chunk so mode transitions
    //    (Challenge -> Garage -> Race Wars) reuse freed GPU memory instead of spilling into USER_MAIN.
    if (!m_pending.empty())
    {
        completedFrame();
        freePending();
        p = heap->tryAllocate(bytes, alignment);
        if (p)
            return p;
    }

    // 3. Grow in primary GPU memory only (CDRAM / non-reserved phycont), without touching USER_MAIN yet.
    p = heap->allocate(bytes, alignment, false, /*allowUserMain=*/false);
    if (p)
        return p;

    // 4. Primary GPU memory is full: wait for in-flight released resources to finish on the GPU before spilling
    //    into USER_MAIN_NC_RW (shared with sceGxmCreateRenderTarget, FramePool, and shader patcher).
    if (!m_pending.empty() && waitForPending())
    {
        freePending();
        p = heap->tryAllocate(bytes, alignment);
        if (!p)
            p = heap->allocate(bytes, alignment, false, /*allowUserMain=*/false);
        if (p)
        {
            static uint32_t s_rescued = 0;
            if (++s_rescued <= 4 || s_rescued % 64 == 0)
                logInfo("gxm: %u KB placed after freeing released resources (%u times)", bytes / 1024,
                        unsigned(s_rescued));
            return p;
        }
    }

    // 5. Bounded overflow into USER_MAIN_NC_RW (preserving UserMainReserve) and optional emergency phycont.
    p = heap->allocate(bytes, alignment, allowEmergencyPhycont, /*allowUserMain=*/true);
    if (p)
        return p;

    heap->failed(bytes);
    return nullptr;
}

void FrameRenderer::appendHostUse(std::string& line) const
{
    char text[128];
    snprintf(text, sizeof(text), " vertex_programs %u fragment_programs %u targets %u pending %u",
             unsigned(m_vertexCache.size()), unsigned(m_fragmentCache.size()), unsigned(m_targets.size()),
             unsigned(m_pending.size()));
    line += text;
    m_textureHeap->appendHostUse(line, "tex");
    m_bufferHeap->appendHostUse(line, "buf");
}

bool FrameRenderer::waitForPending()
{
    const uint32_t submitted = m_lastSubmitted.load(std::memory_order_acquire);
    uint32_t frame = 0;
    for (const Pending& p : m_pending)
        if (p.after > m_completed && p.after <= submitted)
            frame = std::max(frame, p.after);
    if (!frame)
        return false;
    // Polled: the caller may hold the execution lock.
    for (int i = 0; i < 200 && completedFrame() < frame; ++i)
        sceKernelDelayThread(1000);
    return completedFrame() >= frame;
}

render::TextureStorage* FrameRenderer::createTexture(const render::TextureDesc& desc)
{
    Texture* t = new Texture();
    t->desc = desc;
    const SceGxmTextureFormat format = textureFormat(desc.format);
    if (desc.target && !desc.cube)
    {
        // Linear: rendered to as a colour surface, rows of 8-pixel multiples.
        const uint32_t strideInPixels = alignUp(desc.width, 8);
        t->stride = strideInPixels * 4;
        t->bytes = t->stride * desc.height;
        t->faceStride = t->bytes;
        t->data = allocateTexture(t->bytes, 256, desc.allowPhycont);
        if (!t->data)
        {
            delete t;
            return nullptr;
        }
        memset(t->data, 0, t->bytes);
        // Setting scene_scale (percent): the pictures of the 3D scene, the size of the display, are drawn smaller and
        // the last pass stretches them; the interface, drawn on the back buffer after it, stays at full size.
        static const int scale = std::min(std::max(Config::getInt("scene_scale", 100), 40), 100);
        if (scale < 100 && !desc.fullSize && desc.width == 960 && desc.height == 544)
        {
            const uint32_t w = uint32_t(desc.width * scale / 100) & ~7u, h = uint32_t(desc.height * scale / 100) & ~3u;
            t->drawnWidth = uint16_t(w);
            t->drawnHeight = uint16_t(h);
            t->stride = w * 4;
            sceGxmTextureInitLinear(&t->texture, t->data, format, w, h, 1);
            sceGxmColorSurfaceInit(&t->surfaces[0], SCE_GXM_COLOR_FORMAT_A8R8G8B8, SCE_GXM_COLOR_SURFACE_LINEAR,
                                   SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, w, h, w,
                                   t->data);
            logInfo("gxm: a %ux%u picture of the scene is drawn as %ux%u", unsigned(desc.width), unsigned(desc.height),
                    unsigned(w), unsigned(h));
            return t;
        }
        sceGxmTextureInitLinear(&t->texture, t->data, format, desc.width, desc.height, 1);
        sceGxmColorSurfaceInit(&t->surfaces[0], SCE_GXM_COLOR_FORMAT_A8R8G8B8, SCE_GXM_COLOR_SURFACE_LINEAR,
                               SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, desc.width,
                               desc.height, strideInPixels, t->data);
        return t;
    }
    if (desc.linear && !desc.cube && desc.levels == 1 && !texture::isBlock(desc.format))
    {
        // Streamed: linear rows (8-pixel multiples) the CPU rewrites with a row copy instead of a swizzle.
        t->stride = alignUp(desc.width, 8) * texture::unitBytes(desc.format);
        t->bytes = t->stride * desc.height;
        t->faceStride = t->bytes;
        t->data = allocateTexture(t->bytes, 256, desc.allowPhycont);
        if (!t->data)
        {
            delete t;
            return nullptr;
        }
        sceGxmTextureInitLinear(&t->texture, t->data, format, desc.width, desc.height, 1);
        return t;
    }
    t->stride = 0;
    t->faceStride = texture::faceStride(desc.format, desc.width, desc.height, desc.levels);
    t->bytes = texture::totalBytes(desc.format, desc.width, desc.height, desc.levels, desc.cube);
    t->data = allocateTexture(t->bytes, 256, desc.allowPhycont);
    if (!t->data)
    {
        delete t;
        return nullptr;
    }
    // Cube mip count 0: one level per face; any other count: faces with mips down to 1x1.
    if (desc.cube)
        sceGxmTextureInitCube(&t->texture, t->data, format, desc.width, desc.height, desc.levels > 1 ? desc.levels : 0);
    else
        sceGxmTextureInitSwizzled(&t->texture, t->data, format, desc.width, desc.height, desc.levels);
    // LOD bias 0, the Direct3D default: the field holds bias * 8 + 31.
    sceGxmTextureSetLodBias(&t->texture, 31);
    if (desc.target)
    {
        // Cube target: each face a swizzled colour surface, black until the game draws it.
        memset(t->data, 0, t->bytes);
        for (uint32_t face = 0; face < 6; ++face)
            sceGxmColorSurfaceInit(&t->surfaces[face], SCE_GXM_COLOR_FORMAT_A8R8G8B8, SCE_GXM_COLOR_SURFACE_SWIZZLED,
                                   SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, desc.width,
                                   desc.height, desc.width, static_cast<uint8_t*>(t->data) + face * t->faceStride);
    }
    return t;
}

void FrameRenderer::writeTexture(render::TextureStorage* storage, uint32_t face, uint32_t level, const void* data,
                                 uint32_t pitch)
{
    Texture* t = static_cast<Texture*>(storage);
    const render::TextureDesc& d = t->desc;
    if (level >= d.levels || face >= (d.cube ? 6u : 1u))
        return;
    settle(t);
    if (perf::timed())
    {
        perf::upload(perf::UploadLevels, 1);
        perf::upload(perf::UploadBytes, texture::levelBytes(d.format, d.width, d.height, level));
    }
    uint8_t* base = static_cast<uint8_t*>(t->data) + face * t->faceStride;
    noteAlpha(*t, level, data, pitch);
    if (t->stride)
    {
        const uint32_t rowBytes = d.width * texture::unitBytes(d.format);
        if (pitch == t->stride)
            memcpy(base, data, size_t(rowBytes) + size_t(t->stride) * (d.height - 1));
        else
            for (uint32_t y = 0; y < d.height; ++y)
                memcpy(base + y * t->stride, static_cast<const uint8_t*>(data) + y * pitch, rowBytes);
        return;
    }
    writeSwizzled(*t, face, level, data, pitch);
}

void FrameRenderer::readTexture(const render::TextureStorage* storage, uint32_t face, uint32_t level, void* data,
                                uint32_t pitch)
{
    const Texture* t = static_cast<const Texture*>(storage);
    const render::TextureDesc& d = t->desc;
    if (level >= d.levels || face >= (d.cube ? 6u : 1u))
        return;
    settle(t);
    if (d.width == 16 && d.height == 1)
    {
        const bool shown = readSun(t, data);
        static uint32_t s_reads = 0;
        if (perf::enabled() && ++s_reads % 600 == 1)
        {
            const uint32_t* v = shown ? static_cast<const uint32_t*>(data) : static_cast<const uint32_t*>(t->data);
            logInfo("gxm: sun points %s, hidden above %d: %u %u %u %u %u %u %u %u %u", shown ? "from the picture" : "copied", VIT_gi_SunThreshold, v[0] >> 24, v[1] >> 24, v[2] >> 24,
                    v[3] >> 24, v[4] >> 24, v[5] >> 24, v[6] >> 24, v[7] >> 24, v[8] >> 24);
        }
        if (shown)
            return;
    }
    const uint8_t* base = static_cast<const uint8_t*>(t->data) + face * t->faceStride;
    if (t->drawnWidth)
    {
        for (uint32_t y = 0; y < d.height; ++y)
        {
            const uint32_t* row = reinterpret_cast<const uint32_t*>(base + y * t->drawnHeight / d.height * t->stride);
            uint32_t* out = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(data) + y * pitch);
            for (uint32_t x = 0; x < d.width; ++x)
                out[x] = row[x * t->drawnWidth / d.width];
        }
        return;
    }
    if (t->stride)
    {
        const uint32_t rowBytes = d.width * texture::unitBytes(d.format);
        for (uint32_t y = 0; y < d.height; ++y)
            memcpy(static_cast<uint8_t*>(data) + y * pitch, base + y * t->stride, rowBytes);
        return;
    }
    texture::unswizzleLevel(d.format, d.width, d.height, level,
                            base + texture::levelOffset(d.format, d.width, d.height, level), data, pitch);
}

void FrameRenderer::copyTexture(render::TextureStorage* to, const render::TextureStorage* from)
{
    Texture* dst = static_cast<Texture*>(to);
    const Texture* src = static_cast<const Texture*>(from);
    settle(dst);
    settle(src);
    if (dst->bytes == src->bytes)
    {
        memcpy(dst->data, src->data, dst->bytes);
        copyAlpha(*dst, *src);
    }
}

uint32_t FrameRenderer::writeTextureAsync(render::TextureStorage* storage, uint32_t face, uint32_t level,
                                          const void* data, uint32_t pitch)
{
    Texture* t = static_cast<Texture*>(storage);
    const render::TextureDesc& d = t->desc;
    if (level >= d.levels || face >= (d.cube ? 6u : 1u))
        return 0;
    if (t->stride)
    {
        writeTexture(storage, face, level, data, pitch);
        return 0;
    }
    if (perf::timed())
    {
        perf::upload(perf::UploadLevels, 1);
        perf::upload(perf::UploadBytes, texture::levelBytes(d.format, d.width, d.height, level));
    }
    t->uploads.fetch_add(1, std::memory_order_relaxed);
    const uint32_t ticket = queueUpload(new Upload{ this, 0, t->lastTicket, t, nullptr, face, level, pitch, data });
    t->lastTicket = ticket;
    return ticket;
}

uint32_t FrameRenderer::copyTextureAsync(render::TextureStorage* to, const render::TextureStorage* from)
{
    Texture* dst = static_cast<Texture*>(to);
    Texture* src = const_cast<Texture*>(static_cast<const Texture*>(from));
    if (dst->bytes != src->bytes)
        return 0;
    dst->uploads.fetch_add(1, std::memory_order_relaxed);
    const uint32_t ticket = queueUpload(new Upload{ this, 0, std::max(dst->lastTicket, src->lastTicket), dst, src,
                                                    0, 0, 0, nullptr });
    dst->lastTicket = ticket;
    src->lastTicket = ticket;
    return ticket;
}

uint32_t FrameRenderer::queueUpload(Upload* upload)
{
    const uint32_t ticket = m_nextTicket++;
    upload->ticket = ticket;
    {
        LockGuard guard(*m_uploadLock);
        m_uploading.push_back(ticket);
        m_firstUploading.store(m_uploading.front(), std::memory_order_relaxed);
    }
    if (perf::timed())
        perf::upload(perf::UploadAsync, 1);
    jobs::post(&runUpload, upload);
    return ticket;
}

void FrameRenderer::runUpload(void* argument)
{
    Upload* u = static_cast<Upload*>(argument);
    FrameRenderer* self = u->owner;
    self->waitUpload(u->after);
    const bool timed = perf::timed();
    const uint32_t start = timed ? perf::now() : 0;
    if (u->from)
    {
        memcpy(u->to->data, u->from->data, u->to->bytes);
        copyAlpha(*u->to, *u->from);
    }
    else
    {
        writeSwizzled(*u->to, u->face, u->level, u->data, u->pitch);
        noteAlpha(*u->to, u->level, u->data, u->pitch);
    }
    __asm__ volatile("dsb" : : : "memory");
    if (timed)
        perf::upload(perf::UploadWorkerUs, perf::now() - start);
    {
        LockGuard guard(*self->m_uploadLock);
        const auto it = std::lower_bound(self->m_uploading.begin(), self->m_uploading.end(), u->ticket);
        if (it != self->m_uploading.end() && *it == u->ticket)
            self->m_uploading.erase(it);
        self->m_firstUploading.store(self->m_uploading.empty() ? 0xffffffffu : self->m_uploading.front(),
                                     std::memory_order_release);
        u->to->uploads.fetch_sub(1, std::memory_order_release);
        self->m_uploadDone->broadcast();
    }
    delete u;
}

bool FrameRenderer::uploadDone(uint32_t ticket)
{
    if (ticket < m_firstUploading.load(std::memory_order_acquire))
        return true;
    LockGuard guard(*m_uploadLock);
    return !std::binary_search(m_uploading.begin(), m_uploading.end(), ticket);
}

void FrameRenderer::waitUpload(uint32_t ticket)
{
    if (!ticket)
        return;
    LockGuard guard(*m_uploadLock);
    while (std::binary_search(m_uploading.begin(), m_uploading.end(), ticket))
        m_uploadDone->wait();
}

void FrameRenderer::waitWrites(const render::TextureStorage* texture)
{
    if (!texture->uploads.load(std::memory_order_acquire))
        return;
    LockGuard guard(*m_uploadLock);
    while (texture->uploads.load(std::memory_order_acquire))
        m_uploadDone->wait();
}

void FrameRenderer::settle(const Texture* texture)
{
    if (uploadDone(texture->lastTicket))
        return;
    const bool timed = perf::timed();
    const uint32_t start = timed ? perf::now() : 0;
    waitUpload(texture->lastTicket);
    if (timed)
    {
        perf::upload(perf::UploadGameWaits, 1);
        perf::upload(perf::UploadGameWaitUs, perf::now() - start);
    }
}

render::DepthStorage* FrameRenderer::createDepth(uint32_t width, uint32_t height)
{
    const uint32_t w = alignUp(width, SCE_GXM_TILE_SIZEX), h = alignUp(height, SCE_GXM_TILE_SIZEY);
    Depth* d = new Depth();
    d->width = uint16_t(width);
    d->height = uint16_t(height);
    // The stencil plane holds the marks of layerScene.
    d->data = allocateTexture(w * h * 4, SCE_GXM_DEPTHSTENCIL_SURFACE_ALIGNMENT);
    d->stencil = d->data ? allocateTexture(w * h, SCE_GXM_DEPTHSTENCIL_SURFACE_ALIGNMENT) : nullptr;
    if (!d->data)
    {
        delete d;
        return nullptr;
    }
    sceGxmDepthStencilSurfaceInit(&d->surface, d->stencil ? SCE_GXM_DEPTH_STENCIL_FORMAT_DF32M_S8 : SCE_GXM_DEPTH_STENCIL_FORMAT_DF32M,
                                  SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, w, d->data, d->stencil);
    if (d->stencil)
        sceGxmDepthStencilSurfaceSetBackgroundStencil(&d->surface, 0);
    return d;
}

render::BufferStorage* FrameRenderer::createBuffer(uint32_t size, bool allowEmergencyPhycont)
{
    Buffer* b = new Buffer();
    b->size = size;
    b->data = allocateFrom(m_bufferHeap, size, 16, allowEmergencyPhycont);
    if (!b->data)
    {
        delete b;
        return nullptr;
    }
    return b;
}

// ---- Drawing (render thread) ---------------------------------------------------------------------------------------

const SceGxmTexture* FrameRenderer::offscreen(const render::Frame& frame) const
{
    const Slot& s = m_slots[frame.index % Slots];
    return s.direct || !s.offscreen ? nullptr : &s.offscreen->texture;
}

bool FrameRenderer::presentScene(const render::Frame& frame) const
{
    if (offscreen(frame))
        return true;
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        if (!frame.scenes[i].target.color)
            return false;
    }
    return true;
}

SceGxmRenderTarget* FrameRenderer::renderTarget(uint32_t width, uint32_t height)
{
    const uint32_t key = width << 16 | height;
    auto it = m_targets.find(key);
    if (it != m_targets.end())
        return it->second;
    static constexpr uint32_t ScenesTry[] = { 8u, 4u, 2u, 1u };
    SceGxmRenderTarget* target = nullptr;
    int result = -1;
    uint32_t usedScenes = 8u;
    for (uint32_t scenes : ScenesTry)
    {
        SceGxmRenderTargetParams params;
        memset(&params, 0, sizeof(params));
        params.width = uint16_t(width);
        params.height = uint16_t(height);
        params.scenesPerFrame = scenes;
        params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
        params.driverMemBlock = -1;
        result = sceGxmCreateRenderTarget(&params, &target);
        if (result >= 0)
        {
            usedScenes = scenes;
            break;
        }
        if (result != int(SCE_GXM_ERROR_OUT_OF_MEMORY))
            break;
    }
    if (result >= 0 && usedScenes < 8u)
        logInfo("gxm: render target %ux%u created with reduced scenesPerFrame=%u", width, height, usedScenes);
    if (result < 0)
    {
        SceKernelFreeMemorySizeInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelGetFreeMemorySize(&info) >= 0)
            logInfo("gxm: render target failed with free user %d KB, cdram %d KB, phycont %d KB",
                    info.size_user / 1024, info.size_cdram / 1024, info.size_phycont / 1024);
        fatal("sceGxmCreateRenderTarget(%ux%u) failed: 0x%08x", width, height, result);
    }
    m_targets[key] = target;
    return target;
}

// Vertex streams of a layout: up to the last one an element reads.
static uint32_t vertexStreams(const render::VertexLayout& layout)
{
    uint32_t count = 1;
    for (uint32_t i = 0; i < render::MaxExtraStreams; ++i)
        if (layout.extraStrides[i])
            count = i + 2;
    return count;
}

const FrameRenderer::VertexEntry* FrameRenderer::vertexProgram(uint8_t program, uint8_t layoutId)
{
    const uint32_t key = uint32_t(program) << 8 | layoutId;
    auto it = m_vertexCache.find(key);
    if (it != m_vertexCache.end())
        return &it->second;
    const VertexProgram& p = m_vertexPrograms[program < render::VpCount ? program : 0];
    const render::VertexLayout& layout = render::layout(layoutId);
    SceGxmVertexAttribute attributes[render::UsageCount];
    unsigned int count = 0;
    for (uint32_t u = 0; u < render::UsageCount; ++u)
    {
        const SceGxmProgramParameter* parameter = sceGxmProgramFindParameterByName(p.program,
                                                                                    render::inputName(render::Usage(u)));
        if (!parameter)
            continue;
        const render::VertexElement* element = nullptr;
        for (uint32_t i = 0; i < layout.count; ++i)
        {
            if (layout.elements[i].usage == u)
                element = &layout.elements[i];
        }
        SceGxmVertexAttribute& a = attributes[count++];
        a.streamIndex = 0;
        a.regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(parameter));
        if (element)
        {
            a.offset = element->offset;
            a.streamIndex = element->stream;
            a.format = uint8_t(attributeFormat(element->type, &a.componentCount));
        }
        else
        {
            // The layout lacks the input: read the first element (unused by the program's result).
            logError("gxm: vertex program %s: layout %u has no %s", render::vertexProgram(render::VertexProgram(program)).name,
                     layoutId, render::inputName(render::Usage(u)));
            a.offset = layout.count ? layout.elements[0].offset : 0;
            a.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
            a.componentCount = 1;
        }
    }
    SceGxmVertexStream streams[1 + render::MaxExtraStreams] = { { layout.stride, SCE_GXM_INDEX_SOURCE_INDEX_16BIT } };
    const uint32_t streamCount = vertexStreams(layout);
    for (uint32_t i = 1; i < streamCount; ++i)
        streams[i] = { layout.extraStrides[i - 1], SCE_GXM_INDEX_SOURCE_INDEX_16BIT };
    SceGxmVertexProgram* result = nullptr;
    const bool timed = perf::hitch() && !m_loadingPrograms;
    const uint32_t start = timed ? perf::now() : 0;
    const int error = sceGxmShaderPatcherCreateVertexProgram(m_patcher, p.id, attributes, count, streams, streamCount, &result);
    if (timed)
    {
        perf::renderPart(perf::RenderProgramCreates, 1);
        perf::renderPart(perf::RenderProgramCreateUs, perf::now() - start);
    }
    if (error < 0)
        fatal("gxm: vertex program %s for layout %u: 0x%08x", render::vertexProgram(render::VertexProgram(program)).name,
              layoutId, error);
    VertexEntry& entry = m_vertexCache[key];
    entry.program = result;
    entry.streams = uint8_t(streamCount);
    entry.source = uint8_t(program < render::VpCount ? program : 0);
    entry.drawSize = sceGxmGetPrecomputedDrawSize(result);
    entry.stateSize = sceGxmGetPrecomputedVertexStateSize(result);
    entry.uniformBytes = p.uniformBytes;
    return &entry;
}

// Fragment program cache key: the programs, the variant, blending and the colour mask.
static uint64_t fragmentKey(uint8_t vertexProgram, uint8_t fragmentProgram, uint32_t variant, bool blend, uint8_t mask,
                            uint8_t srcBlend, uint8_t dstBlend)
{
    return uint64_t(vertexProgram) | uint64_t(fragmentProgram) << 8 | uint64_t(variant) << 16 | uint64_t(blend) << 19
         | uint64_t(mask) << 20 | (blend ? uint64_t(srcBlend) << 24 | uint64_t(dstBlend) << 32 : 0);
}

const FrameRenderer::FragmentEntry* FrameRenderer::fragmentProgram(const render::DrawState& state)
{
    const uint64_t key = fragmentKey(state.vertexProgram, state.fragmentProgram, variant(state),
                                     state.blendEnable != 0, state.colorMask, state.srcBlend, state.dstBlend);
    auto it = m_fragmentCache.find(key);
    if (it != m_fragmentCache.end())
        return &it->second;
    return createFragment(key);
}

const FrameRenderer::FragmentEntry* FrameRenderer::createFragment(uint64_t key)
{
    const uint8_t vertexProgram = uint8_t(key);
    const uint8_t fragmentProgram = uint8_t(key >> 8);
    const uint32_t v = uint32_t(key >> 16) & 7;
    const bool blend = (key >> 19) & 1;
    // With blending the factors follow the mask's 4 bits.
    const uint8_t mask = blend ? uint8_t(key >> 20) & 0xf : uint8_t(key >> 20);
    const uint8_t srcBlend = uint8_t(key >> 24), dstBlend = uint8_t(key >> 32);
    const FragmentProgram& p = m_fragmentPrograms[fragmentProgram < render::FpCount ? fragmentProgram : 0][v];
    SceGxmBlendInfo info;
    memset(&info, 0, sizeof(info));
    info.colorMask = uint8_t(((mask & 1) ? SCE_GXM_COLOR_MASK_R : 0) | ((mask & 2) ? SCE_GXM_COLOR_MASK_G : 0)
                           | ((mask & 4) ? SCE_GXM_COLOR_MASK_B : 0) | ((mask & 8) ? SCE_GXM_COLOR_MASK_A : 0));
    info.colorFunc = SCE_GXM_BLEND_FUNC_ADD;
    info.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    uint8_t src = blend ? srcBlend & 0x7f : 2, dst = blend ? dstBlend & 0x7f : 1;
    if (blend && (srcBlend & 0x80))     // mergeEffect: what is there less the output
        info.colorFunc = info.alphaFunc = SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT;
    if (src == 12 || src == 13)
    {
        // BOTHSRCALPHA, BOTHINVSRCALPHA.
        dst = src == 12 ? 6 : 5;
        src = src == 12 ? 5 : 6;
    }
    const SceGxmBlendFactor colorSrc = blendFactor(src), colorDst = blendFactor(dst);
    info.colorSrc = colorSrc;
    info.colorDst = colorDst;
    info.alphaSrc = alphaFactor(colorSrc);
    info.alphaDst = alphaFactor(colorDst);
    if (blend && (dstBlend & 0x80))     // drawSmoke: the alpha is how much of the picture is still seen through
    {
        info.alphaSrc = SCE_GXM_BLEND_FACTOR_ZERO;
        info.alphaDst = colorDst;
    }
    const bool plain = !blend && mask == 0xf;
    const SceGxmProgram* vertex = m_vertexPrograms[vertexProgram < render::VpCount ? vertexProgram : 0].program;
    SceGxmFragmentProgram* result = nullptr;
    const bool timed = perf::hitch() && !m_loadingPrograms;
    const uint32_t start = timed ? perf::now() : 0;
    const int error = sceGxmShaderPatcherCreateFragmentProgram(m_patcher, p.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                               SCE_GXM_MULTISAMPLE_NONE, plain ? nullptr : &info,
                                                               vertex, &result);
    if (timed)
    {
        perf::renderPart(perf::RenderProgramCreates, 1);
        perf::renderPart(perf::RenderProgramCreateUs, perf::now() - start);
    }
    if (error < 0)
        fatal("gxm: fragment program %u (vertex %u): 0x%08x", fragmentProgram, vertexProgram, error);
    FragmentEntry& entry = m_fragmentCache[key];
    entry.program = result;
    entry.stateSize = sceGxmGetPrecomputedFragmentStateSize(result);
    entry.uniformBytes = p.uniformBytes;
    return &entry;
}

namespace
{

// Program list file (loadPrograms, savePrograms): the header, the vertex entries, then the fragment cache keys.
const char ProgramListMagic[4] = { 'G', 'X', 'P', 'L' };
const uint32_t ProgramListVersion = 1;
const uint32_t ProgramListMaxEntries = 4096;

struct ProgramListHeader
{
    char        magic[4];
    uint32_t    version;
    uint32_t    vertexPrograms, fragmentPrograms, variants, layoutBytes;   // of the build that wrote it
    uint32_t    vertexCount, fragmentCount;
};

struct ProgramListVertex
{
    uint8_t                 program;
    uint8_t                 unused[3];
    render::VertexLayout    layout;
};

}

uint32_t FrameRenderer::loadPrograms(const char* path)
{
    FILE* file = fopen(path, "rb");
    if (!file)
        return 0;
    ProgramListHeader h;
    uint32_t created = 0;
    if (fread(&h, sizeof(h), 1, file) != 1 || memcmp(h.magic, ProgramListMagic, 4) != 0
        || h.version != ProgramListVersion || h.vertexPrograms != render::VpCount
        || h.fragmentPrograms != render::FpCount || h.variants != Variants
        || h.layoutBytes != sizeof(render::VertexLayout) || h.vertexCount > ProgramListMaxEntries
        || h.fragmentCount > ProgramListMaxEntries)
    {
        logInfo("gxm: %s is not a program list of this build, not used", path);
        fclose(file);
        return 0;
    }
    m_loadingPrograms = true;
    for (uint32_t i = 0; i < h.vertexCount; ++i)
    {
        ProgramListVertex e;
        if (fread(&e, sizeof(e), 1, file) != 1)
            break;
        if (e.program >= render::VpCount || e.layout.count > render::MaxVertexElements)
            continue;
        const uint8_t layout = render::registerLayout(e.layout);
        if (m_vertexCache.find(uint32_t(e.program) << 8 | layout) == m_vertexCache.end())
        {
            vertexProgram(e.program, layout);
            ++created;
        }
    }
    for (uint32_t i = 0; i < h.fragmentCount; ++i)
    {
        uint64_t key;
        if (fread(&key, sizeof(key), 1, file) != 1)
            break;
        const uint8_t vertex = uint8_t(key), fragment = uint8_t(key >> 8);
        const uint32_t v = uint32_t(key >> 16) & 7;
        const bool blend = (key >> 19) & 1;
        const uint8_t mask = blend ? uint8_t(key >> 20) & 0xf : uint8_t(key >> 20);
        if (vertex >= render::VpCount || fragment >= render::FpCount || v >= Variants
            || fragmentKey(vertex, fragment, v, blend, mask, uint8_t(key >> 24), uint8_t(key >> 32)) != key
            || m_fragmentCache.find(key) != m_fragmentCache.end())
            continue;
        createFragment(key);
        ++created;
    }
    m_loadingPrograms = false;
    fclose(file);
    return created;
}

void FrameRenderer::savePrograms(const char* path) const
{
    FILE* file = fopen(path, "wb");
    if (!file)
    {
        logError("gxm: %s cannot be written", path);
        return;
    }
    ProgramListHeader h = {};
    memcpy(h.magic, ProgramListMagic, 4);
    h.version = ProgramListVersion;
    h.vertexPrograms = render::VpCount;
    h.fragmentPrograms = render::FpCount;
    h.variants = Variants;
    h.layoutBytes = sizeof(render::VertexLayout);
    h.vertexCount = uint32_t(std::min<size_t>(m_vertexCache.size(), ProgramListMaxEntries));
    h.fragmentCount = uint32_t(std::min<size_t>(m_fragmentCache.size(), ProgramListMaxEntries));
    bool ok = fwrite(&h, sizeof(h), 1, file) == 1;
    uint32_t written = 0;
    for (const auto& v : m_vertexCache)
    {
        if (written++ == h.vertexCount)
            break;
        ProgramListVertex e = {};
        e.program = uint8_t(v.first >> 8);
        e.layout = render::layout(uint8_t(v.first));
        ok = ok && fwrite(&e, sizeof(e), 1, file) == 1;
    }
    written = 0;
    for (const auto& f : m_fragmentCache)
    {
        if (written++ == h.fragmentCount)
            break;
        const uint64_t key = f.first;
        ok = ok && fwrite(&key, sizeof(key), 1, file) == 1;
    }
    ok = fclose(file) == 0 && ok;
    if (ok)
        logInfo("gxm: %u vertex and %u fragment programs listed in %s", unsigned(h.vertexCount),
                unsigned(h.fragmentCount), path);
    else
        logError("gxm: writing %s failed", path);
}

bool FrameRenderer::finished(void* self, uint32_t frameIndex)
{
    const Slot& s = static_cast<FrameRenderer*>(self)->m_slots[frameIndex % Slots];
    return *s.done.address >= frameIndex;
}

extern "C" { extern int pf_gpu_old; }

// Whether the fog worked out per vertex is the fog of each pixel: no triangle goes past either end of it. Told from eight
// vertices and some room to spare: they are slow to read for the processor.
static bool evenFog(const render::Frame& frame, const render::DrawCall& d)
{
    const render::DrawState& s = d.state;
    if (!(s.colorMask & 7))
        return true;            // the alpha alone: no fog in it
    if (d.vertexConstants == render::NoConstants)
        return false;
    const render::FixedVertexConstants& v = *reinterpret_cast<const render::FixedVertexConstants*>(frame.constants + d.vertexConstants);
    if (v.fog[1] == 0.0f)
        return true;
    const render::VertexLayout& l = render::layout(s.layout);
    const render::VertexElement* e = nullptr;
    for (uint32_t k = 0; k < l.count; ++k)
        if (l.elements[k].usage == render::UsagePosition && !l.elements[k].stream)
            e = &l.elements[k];
    if (!e)
        return false;
    const float x = -v.fog[1] * v.wvp[3], y = -v.fog[1] * v.wvp[7], z = -v.fog[1] * v.wvp[11], o = v.fog[0] - v.fog[1] * v.wvp[15];
    float least = 1e9f, most = -1e9f;
    const uint32_t step = d.count > 8 ? d.count / 8 : 1;
    for (uint32_t k = 0; k < d.count; k += step)
    {
        float q[3];
        memcpy(q, static_cast<const uint8_t*>(d.vertices) + (d.indices ? d.indices[k] : k) * l.stride + e->offset, 12);
        const float share = q[0] * x + q[1] * y + q[2] * z + o;
        least = share < least ? share : least;
        most = share > most ? share : most;
    }
    const float room = d.count > 8 ? 0.35f * (most - least) : 0.0f;
    least -= room;
    most += room;
    return (least >= -0.02f && most <= 1.02f) || least >= 1.0f || most <= 0.0f;
}

// Direct3D cuts what is nearer than depth 0; the chip goes on until the eye. The lighthouse scene looks over Jade's shoulder
// from inside her head, which hid everything. What stands close enough to reach the eye (a character, a piece of furniture) is
// drawn with a plane that cuts there. Not the particles: they fade, and there are many.
static uint8_t nearProgram(const render::Frame& frame, const render::DrawCall& d)
{
    const render::DrawState& s = d.state;
    if ((s.vertexProgram != render::VpFixed && s.vertexProgram != render::VpFixedFog) || !render::g_fogPrograms || (pf_gpu_old & 268435456)
        || d.vertexConstants == render::NoConstants || (!d.indices && !s.depthWrite && s.blendEnable && (s.dstBlend == 6 || s.dstBlend == 2)))
        return 0;
    const auto& v = *reinterpret_cast<const render::FixedVertexConstants*>(frame.constants + d.vertexConstants);
    const float* at = v.worldView + 12;
    if ((v.wvp[3] == 0.0f && v.wvp[7] == 0.0f && v.wvp[11] == 0.0f) || at[0] * at[0] + at[1] * at[1] + at[2] * at[2] >= 16.0f)
        return 0;
    return s.vertexProgram == render::VpFixed ? render::VpFixedNear : render::VpFixedFogNear;
}

void FrameRenderer::preparePrograms(const render::Frame& frame)
{
    m_programs.resize(frame.drawCount);
    DrawPrograms last = { nullptr, nullptr, false, 0 };
    const DrawPrograms none = last;
    const bool hazes = !(pf_gpu_old & (131072 | 8192 | 16)) && render::g_fogPrograms;
    uint32_t seen = render::NoConstants;
    bool unscaled = false;
    const render::DrawState* previous = nullptr;
    for (uint32_t i = 0; i < frame.drawCount; ++i)
    {
        const render::DrawState& s = frame.draws[i].state;
        if (!frame.draws[i].count)
        {
            m_programs[i] = none;
            continue;
        }
        const uint8_t near = nearProgram(frame, frame.draws[i]);
        // Texel times colour in the fog, nothing to cut at white: the fog worked out per vertex, a third of the program.
        if (hazes && !near && s.vertexProgram == render::VpFixedFog && s.fragmentProgram == render::FpFixedModulateFog && !s.alphaTest
            && !s.factorOutput && frame.draws[i].fragmentConstants != render::NoConstants)
        {
            if (frame.draws[i].fragmentConstants != seen)
            {
                seen = frame.draws[i].fragmentConstants;
                const float* c = reinterpret_cast<const render::FixedFragmentConstants*>(frame.constants + seen)->scale;
                unscaled = c[0] == 1.0f && c[1] == 1.0f && c[2] == 1.0f && c[3] == 1.0f;
            }
            if (unscaled && evenFog(frame, frame.draws[i]))
            {
                render::DrawState t = s;
                t.vertexProgram = render::VpFixedHaze;
                t.fragmentProgram = render::FpFixedHaze;
                m_programs[i] = DrawPrograms{ vertexProgram(t.vertexProgram, t.layout), fragmentProgram(t), true, 0 };
                previous = nullptr;
                continue;
            }
        }
        // Programs looked up where the state differs from the previous draw's.
        if (!previous || s.vertexProgram != previous->vertexProgram || s.layout != previous->layout || near != last.near)
            last.vertex = vertexProgram(near ? near : s.vertexProgram, s.layout);
        if (!previous || near != last.near || s.vertexProgram != previous->vertexProgram || s.fragmentProgram != previous->fragmentProgram
            || s.alphaTest != previous->alphaTest || s.factorOutput != previous->factorOutput
            || s.blendEnable != previous->blendEnable || s.srcBlend != previous->srcBlend
            || s.dstBlend != previous->dstBlend || s.colorMask != previous->colorMask)
        {
            render::DrawState t = s;
            t.vertexProgram = near ? near : s.vertexProgram;
            last.fragment = fragmentProgram(t);
        }
        last.near = near;
        m_programs[i] = last;
        previous = &s;
    }
}

void FrameRenderer::upload(void* buffer, const render::UniformField* fields, uint8_t count,
                           const std::vector<const SceGxmProgramParameter*>& parameters, const float* constants)
{
    for (uint8_t i = 0; i < count && i < parameters.size(); ++i)
    {
        if (parameters[i])
            sceGxmSetUniformDataF(buffer, parameters[i], 0, fields[i].count, constants + fields[i].offset);
    }
}

// Texture of sampler i of a draw with the sampler's modes; black without a texture.
SceGxmTexture FrameRenderer::samplerTexture(const render::DrawState& s, uint32_t i) const
{
    const Texture* t = s.textures[i] ? static_cast<const Texture*>(s.textures[i]) : m_black;
    if (t->external.load(std::memory_order_acquire))
    {
        LwLockGuard guard(m_extTexLock);
        if (t->external.load(std::memory_order_relaxed))
            return t->extTexture;
    }
    SceGxmTexture texture = t->texture;
    const render::Sampler& sm = s.samplers[i];
    const bool pow2 = powerOfTwo(t->desc.width) && powerOfTwo(t->desc.height);
    auto mode = [pow2](uint8_t a) {
        return !pow2 || a == render::AddressClamp ? SCE_GXM_TEXTURE_ADDR_CLAMP
             : a == render::AddressMirror ? SCE_GXM_TEXTURE_ADDR_MIRROR : SCE_GXM_TEXTURE_ADDR_REPEAT;
    };
    if (!t->desc.cube)
    {
        sceGxmTextureSetUAddrMode(&texture, mode(sm.addressU));
        sceGxmTextureSetVAddrMode(&texture, mode(sm.addressV));
    }
    const uint8_t filter = t->drawnWidth ? 3 : sm.filter;      // a picture drawn smaller is stretched smoothly
    sceGxmTextureSetMinFilter(&texture, (filter & 1) ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&texture, (filter & 2) ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT);
    if (t->desc.levels > 1)
    {
        if (sm.mip >> 2)
            sceGxmTextureSetLodBias(&texture, sm.mip >> 2);
        if ((sm.mip & 3) == render::MipNone)
            sceGxmTextureSetMipmapCount(&texture, 1);
        sceGxmTextureSetMipFilter(&texture, (sm.mip & 3) == render::MipLinear ? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED
                                                                         : SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
    }
    return texture;
}

// Viewport, depth test and culling of a draw, where they changed.
// A layer blended over what is already drawn at the same depth (second texture of the ground, shadow received). It often comes
// as a list of the triangles that the first layer drew as a strip: their corners in another order, and the chip's depths
// differ by a hair. Rows of light dots, 32 pixels by 32, showed where the layer was refused.
static bool overlays(const render::DrawState& s)
{
    return s.depthBias || (s.blendEnable && s.depthEnable && s.depthFunc == 4 && !(pf_gpu_old & 536870912));
}

void FrameRenderer::setFixedState(ContextState& c, SceGxmContext* context, const render::Frame& frame,
                                  const render::DrawCall& d, bool first)
{
    const render::DrawState& s = d.state;
    if (first || d.viewport != c.viewport)
    {
        // Direct3D window coordinates moved by half a pixel, scaled by the scene's display scale.
        const render::Viewport& v = frame.viewports[d.viewport];
        const float sx = c.scaleX, sy = c.scaleY;
        sceGxmSetViewport(context, sx * (v.x + 0.5f * v.width + 0.5f), sx * 0.5f * v.width,
                          sy * (v.y + 0.5f * v.height + 0.5f), sy * -0.5f * v.height,
                          v.minZ, v.maxZ - v.minZ);
        c.viewport = d.viewport;
    }
    if (first || s.depthEnable != c.last.depthEnable || s.depthWrite != c.last.depthWrite
        || s.depthFunc != c.last.depthFunc)
    {
        const uint32_t func = s.depthEnable && s.depthFunc >= 1 && s.depthFunc <= 8 ? s.depthFunc - 1u : 7u;
        sceGxmSetFrontDepthFunc(context, SceGxmDepthFunc(func << 22));
        sceGxmSetFrontDepthWriteEnable(context, s.depthEnable && s.depthWrite ? SCE_GXM_DEPTH_WRITE_ENABLED
                                                                               : SCE_GXM_DEPTH_WRITE_DISABLED);
    }
    const size_t at = size_t(&d - frame.draws);
    const uint16_t mark = at < m_marks.size() ? m_marks[at] : 0xffff;
    if (first || mark != c.mark)
    {
        if (mark == 0xffff || (mark & 0x100))
            sceGxmSetFrontStencilFunc(context, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP,
                                      mark == 0xffff ? SCE_GXM_STENCIL_OP_KEEP : SCE_GXM_STENCIL_OP_REPLACE, 0x7f, 0x7f);
        else
            sceGxmSetFrontStencilFunc(context, SCE_GXM_STENCIL_FUNC_GREATER_EQUAL, SCE_GXM_STENCIL_OP_KEEP,
                                      SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0x7f, 0x7f);
        sceGxmSetFrontStencilRef(context, mark == 0xffff ? 0u : mark & 0xffu);
        c.mark = mark;
    }
    const bool over = overlays(s);
    if (first || over != c.over)
    {
        const int factor = over ? -1 : 0;
        const int units = over ? -2 : 0;
        c.over = over;
        sceGxmSetFrontDepthBias(context, factor, units);
        sceGxmSetBackDepthBias(context, factor, units);
    }
    if (first || s.cullMode != c.last.cullMode)
    {
        const SceGxmCullMode cw = m_cullSwap ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_CW;
        const SceGxmCullMode ccw = m_cullSwap ? SCE_GXM_CULL_CW : SCE_GXM_CULL_CCW;
        sceGxmSetCullMode(context, s.cullMode == 2 ? cw : s.cullMode == 3 ? ccw : SCE_GXM_CULL_NONE);
    }
}

void FrameRenderer::draw(Recorder& r, const render::Frame& frame, uint32_t index)
{
    const render::DrawCall& d = frame.draws[index];
    if (!d.count)
        return;     // dropped by the layer
    if (!d.indices && d.count > 65536)
    {
        logError("gxm: draw of %u vertices without indices skipped", d.count);
        return;
    }
    if (r.precomputed)
    {
        drawPrecomputed(r, frame, index);
        return;
    }
    ContextState& c = r.state;
    SceGxmContext* context = r.context;
    const DrawPrograms& pr = m_programs[index];
    const render::DrawState& s = d.state;
    const bool first = !c.valid;
    const bool programs = first || pr.vertex != c.vertex || pr.fragment != c.fragment;
    if (programs)
    {
        sceGxmSetVertexProgram(context, pr.vertex->program);
        sceGxmSetFragmentProgram(context, pr.fragment->program);
    }
    const uint32_t vp = pr.haze ? uint32_t(render::VpFixedHaze) : pr.near ? uint32_t(pr.near) : uint32_t(s.vertexProgram), fpId = pr.haze ? uint32_t(render::FpFixedHaze) : s.fragmentProgram;
    const render::VertexProgramInfo& vinfo = render::vertexProgram(render::VertexProgram(vp));
    const render::FragmentProgramInfo& finfo = render::fragmentProgram(render::FragmentProgram(fpId));
    if ((programs || d.vertexConstants != c.vertexConstants) && vinfo.fieldCount && d.vertexConstants != render::NoConstants)
    {
        void* buffer = nullptr;
        sceGxmReserveVertexDefaultUniformBuffer(context, &buffer);
        upload(buffer, vinfo.fields, vinfo.fieldCount, m_vertexPrograms[vp].fields,
               frame.constants + d.vertexConstants);
    }
    if ((programs || d.fragmentConstants != c.fragmentConstants) && finfo.fieldCount
        && d.fragmentConstants != render::NoConstants)
    {
        void* buffer = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context, &buffer);
        upload(buffer, finfo.fields, finfo.fieldCount, m_fragmentPrograms[fpId][variant(s)].fields,
               frame.constants + d.fragmentConstants);
    }
    c.vertexConstants = d.vertexConstants;
    c.fragmentConstants = d.fragmentConstants;

    const FragmentProgram& fp = m_fragmentPrograms[fpId][variant(s)];
    for (uint8_t i = 0; i < finfo.samplers; ++i)
    {
        if (!programs && s.textures[i] == c.last.textures[i]
            && memcmp(&s.samplers[i], &c.last.samplers[i], sizeof(render::Sampler)) == 0)
            continue;
        const SceGxmTexture texture = samplerTexture(s, i);
        sceGxmSetFragmentTexture(context, fp.units[i], &texture);
    }
    setFixedState(c, context, frame, d, first);
    c.last = s;
    c.valid = true;
    c.vertex = pr.vertex;
    c.fragment = pr.fragment;

    sceGxmSetVertexStream(context, 0, d.vertices);
    for (uint32_t i = 1; i < pr.vertex->streams; ++i)
        sceGxmSetVertexStream(context, i, d.streams[i - 1] ? d.streams[i - 1] : d.vertices);
    sceGxmDraw(context, primitiveType(s.primitive), SCE_GXM_INDEX_FORMAT_U16, d.indices ? d.indices : m_sequence, d.count);
}

// The same draw with precomputed objects: a vertex state when the vertex constants change, a fragment state when
// its constants, textures or samplers change, and a precomputed draw. Their memory and uniform buffers come from the
// recorder's pool and live until the frame is finished.
void FrameRenderer::drawPrecomputed(Recorder& r, const render::Frame& frame, uint32_t index)
{
    const render::DrawCall& d = frame.draws[index];
    ContextState& c = r.state;
    SceGxmContext* context = r.context;
    FramePool& pool = r.data;
    const DrawPrograms& pr = m_programs[index];
    const render::DrawState& s = d.state;
    const bool first = !c.valid;
    const bool programs = first || pr.vertex != c.vertex || pr.fragment != c.fragment;
    if (programs)
    {
        sceGxmSetVertexProgram(context, pr.vertex->program);
        sceGxmSetFragmentProgram(context, pr.fragment->program);
    }
    const uint32_t vp = pr.haze ? uint32_t(render::VpFixedHaze) : pr.near ? uint32_t(pr.near) : uint32_t(s.vertexProgram), fpId = pr.haze ? uint32_t(render::FpFixedHaze) : s.fragmentProgram;
    const render::VertexProgramInfo& vinfo = render::vertexProgram(render::VertexProgram(vp));
    const render::FragmentProgramInfo& finfo = render::fragmentProgram(render::FragmentProgram(fpId));
    int error = 0;

    if (programs || d.vertexConstants != c.vertexConstants)
    {
        auto* state = static_cast<SceGxmPrecomputedVertexState*>(r.words.allocate(sizeof(SceGxmPrecomputedVertexState)));
        void* memory = pr.vertex->stateSize ? pool.allocate(pr.vertex->stateSize, 16) : nullptr;
        error = sceGxmPrecomputedVertexStateInit(state, pr.vertex->program, memory);
        if (!error && pr.vertex->uniformBytes)
        {
            void* buffer = pool.allocate(pr.vertex->uniformBytes, 16);
            if (vinfo.fieldCount && d.vertexConstants != render::NoConstants)
                upload(buffer, vinfo.fields, vinfo.fieldCount, m_vertexPrograms[vp].fields,
                       frame.constants + d.vertexConstants);
            else
                memset(buffer, 0, pr.vertex->uniformBytes);
            sceGxmPrecomputedVertexStateSetDefaultUniformBuffer(state, buffer);
        }
        if (!error)
            sceGxmSetPrecomputedVertexState(context, state);
    }

    bool textures = programs || d.fragmentConstants != c.fragmentConstants;
    for (uint8_t i = 0; i < finfo.samplers && !textures; ++i)
        textures = s.textures[i] != c.last.textures[i]
                || memcmp(&s.samplers[i], &c.last.samplers[i], sizeof(render::Sampler)) != 0;
    if (!error && textures)
    {
        const FragmentProgram& fp = m_fragmentPrograms[fpId][variant(s)];
        auto* state = static_cast<SceGxmPrecomputedFragmentState*>(r.words.allocate(sizeof(SceGxmPrecomputedFragmentState)));
        void* memory = pr.fragment->stateSize ? pool.allocate(pr.fragment->stateSize, 16) : nullptr;
        error = sceGxmPrecomputedFragmentStateInit(state, pr.fragment->program, memory);
        for (uint8_t i = 0; i < finfo.samplers && !error; ++i)
        {
            const SceGxmTexture texture = samplerTexture(s, i);
            error = sceGxmPrecomputedFragmentStateSetTexture(state, fp.units[i], &texture);
        }
        if (!error && pr.fragment->uniformBytes)
        {
            void* buffer = pool.allocate(pr.fragment->uniformBytes, 16);
            if (finfo.fieldCount && d.fragmentConstants != render::NoConstants)
                upload(buffer, finfo.fields, finfo.fieldCount, fp.fields, frame.constants + d.fragmentConstants);
            else
                memset(buffer, 0, pr.fragment->uniformBytes);
            sceGxmPrecomputedFragmentStateSetDefaultUniformBuffer(state, buffer);
        }
        if (!error)
            sceGxmSetPrecomputedFragmentState(context, state);
    }

    SceGxmPrecomputedDraw* draw = nullptr;
    if (!error)
    {
        draw = static_cast<SceGxmPrecomputedDraw*>(r.words.allocate(sizeof(SceGxmPrecomputedDraw)));
        void* memory = pr.vertex->drawSize ? pool.allocate(pr.vertex->drawSize, 16) : nullptr;
        error = sceGxmPrecomputedDrawInit(draw, pr.vertex->program, memory);
        const void* streams[1 + render::MaxExtraStreams] = { d.vertices };
        for (uint32_t i = 1; i < pr.vertex->streams; ++i)
            streams[i] = d.streams[i - 1] ? d.streams[i - 1] : d.vertices;
        if (!error)
            error = sceGxmPrecomputedDrawSetAllVertexStreams(draw, streams);
    }
    if (error)
    {
        // Unbinds the precomputed states and draws this and the following draws immediately.
        logError("gxm: precomputed objects failed (0x%08x): immediate draws from now on", error);
        m_precomputed.store(false, std::memory_order_relaxed);
        r.precomputed = false;
        sceGxmSetPrecomputedVertexState(context, nullptr);
        sceGxmSetPrecomputedFragmentState(context, nullptr);
        c.reset(c.scaleX, c.scaleY);
        this->draw(r, frame, index);
        return;
    }
    c.vertexConstants = d.vertexConstants;
    c.fragmentConstants = d.fragmentConstants;
    setFixedState(c, context, frame, d, first);
    c.last = s;
    c.valid = true;
    c.vertex = pr.vertex;
    c.fragment = pr.fragment;

    sceGxmPrecomputedDrawSetParams(draw, primitiveType(s.primitive), SCE_GXM_INDEX_FORMAT_U16,
                                   d.indices ? d.indices : m_sequence, d.count);
    sceGxmDrawPrecomputed(context, draw);
}

// Setting debug_frame=N: the scenes and draws of frame N in the log, with the first vertex as the program places it.
static void traceFrame(const render::Frame& frame)
{
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& s = frame.scenes[i];
        logInfo("trace: scene %u color %p face %u depth %p %ux%u draws %u cleared %d (%.2f)", i,
                static_cast<const void*>(s.target.color), s.target.face, static_cast<const void*>(s.target.depth),
                s.width, s.height, s.drawCount, s.depthCleared, double(s.clearDepth));
        for (uint32_t n = 0; n < s.drawCount; ++n)
        {
            const render::DrawCall& d = frame.draws[s.firstDraw + n];
            const render::DrawState& t = d.state;
            const render::VertexLayout& l = render::layout(t.layout);
            const render::Viewport& v = frame.viewports[d.viewport];
            char vertex[160] = "";
            int at = 0;
            const uint32_t first = d.indices && d.count ? d.indices[0] : 0;
            float pos[3] = {};
            for (uint32_t e = 0; e < l.count && d.count; ++e)
            {
                const render::VertexElement& x = l.elements[e];
                const uint8_t* base = static_cast<const uint8_t*>(x.stream ? d.streams[x.stream - 1] : d.vertices);
                const uint32_t stride = x.stream ? l.extraStrides[x.stream - 1] : l.stride;
                if (!base)
                    continue;
                const uint8_t* q = base + first * stride + x.offset;
                if (x.usage == render::UsagePosition)
                    memcpy(pos, q, 12);
                if (x.usage == render::UsageColor)
                    at += snprintf(vertex + at, sizeof(vertex) - at, " c %02x%02x%02x%02x", q[3], q[2], q[1], q[0]);
                else if (at < 120)
                {
                    float f[2];
                    memcpy(f, q, 8);
                    at += snprintf(vertex + at, sizeof(vertex) - at, " %u:%.3g,%.3g", x.usage, double(f[0]), double(f[1]));
                }
            }
            float clip[4] = {};
            const float* c = d.vertexConstants != render::NoConstants ? frame.constants + d.vertexConstants : nullptr;
            if (c && t.vertexProgram == render::VpFixed)
                for (int k = 0; k < 4; ++k)
                    clip[k] = pos[0] * c[k] + pos[1] * c[4 + k] + pos[2] * c[8 + k] + c[12 + k];
            const auto* fx = reinterpret_cast<const render::FixedVertexConstants*>(c);
            logInfo("trace: %u.%u vp %u fp %u lay %u prim %u n %u tex %p %ux%u f%u bl %u/%u/%u mask %x at %u z %u%u%u cull %u "
                    "view %.0f,%.0f %.0fx%.0f z%.2f-%.2f%s clip %.3g %.3g %.3g %.3g dm %.0f,%.0f fm %.0f,%.0f %08x",
                    i, n, t.vertexProgram, t.fragmentProgram, t.layout, t.primitive, d.count,
                    static_cast<const void*>(t.textures[0]), t.textures[0] ? t.textures[0]->desc.width : 0,
                    t.textures[0] ? t.textures[0]->desc.height : 0, t.textures[0] ? unsigned(t.textures[0]->desc.format) : 0,
                    t.blendEnable, t.srcBlend, t.dstBlend, t.colorMask, t.alphaTest, t.depthEnable, t.depthWrite,
                    t.depthFunc, t.cullMode, double(v.x), double(v.y), double(v.width), double(v.height), double(v.minZ),
                    double(v.maxZ), vertex, double(clip[0]), double(clip[1]), double(clip[2]), double(clip[3]),
                    fx ? double(fx->diffuseMask[0]) : -1.0, fx ? double(fx->diffuseMask[3]) : -1.0,
                    fx ? double(fx->factorMask[0]) : -1.0, fx ? double(fx->factorMask[3]) : -1.0, 0u);
        }
    }
}

// Setting debug_layers=N: frames with more than N screens of blended layers, the data of those draws in a file (the
// eight first, 20 frames apart), to work out elsewhere what each layer brings to the picture.
static void dumpLayers(const render::Frame& frame, double screens)
{
    static const int from = Config::getInt("debug_layers", 0);
    static uint32_t files = 0, last = 0;
    if (!from || screens < from || files >= 8 || (files && frame.index < last + 20))
        return;
    char path[64];
    snprintf(path, sizeof(path), "ux0:data/bgevita/user/couches_%u.bin", files++);
    last = frame.index;
    FILE* f = fopen(path, "wb");
    if (!f)
        return;
    
    std::vector<const render::TextureStorage*> textures;
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& s = frame.scenes[i];
        for (uint32_t n = 0; n < s.drawCount; ++n)
        {
            const render::DrawCall& d = frame.draws[s.firstDraw + n];
            const render::DrawState& t = d.state;
            const render::VertexLayout& l = render::layout(t.layout);
            if (!t.blendEnable || !d.count || !d.vertices || d.vertexConstants == render::NoConstants || d.fragmentConstants == render::NoConstants
                || (t.vertexProgram != render::VpFixed && t.vertexProgram != render::VpFixedFog))
                continue;
            const render::TextureStorage* x = t.textures[0];
            const uint32_t words[] = { 0x55415244, i, n, s.width, s.height, uint32_t(uintptr_t(x)), t.vertexProgram, t.fragmentProgram, t.primitive, d.count,
                                       t.srcBlend, t.dstBlend, t.colorMask, t.alphaTest, t.depthEnable, t.depthWrite, t.depthFunc, t.cullMode, l.stride, l.count };
            fwrite(words, sizeof(words), 1, f);
            fwrite(l.elements, sizeof(render::VertexElement), l.count, f);
            fwrite(frame.constants + d.vertexConstants, sizeof(render::FixedVertexConstants), 1, f);
            fwrite(frame.constants + d.fragmentConstants, sizeof(render::FixedFragmentConstants), 1, f);
            fwrite(&t.samplers[0], sizeof(render::Sampler), 1, f);
            for (uint32_t k = 0; k < d.count; ++k)
                fwrite(static_cast<const uint8_t*>(d.vertices) + (d.indices ? d.indices[k] : k) * l.stride, l.stride, 1, f);
            if (x && !x->desc.target && std::find(textures.begin(), textures.end(), x) == textures.end())
                textures.push_back(x);
        }
    }
    for (const render::TextureStorage* x : textures)
    {
        const Texture* q = static_cast<const Texture*>(x);
        const uint32_t words[] = { 0x54584554, uint32_t(uintptr_t(x)), x->desc.width, x->desc.height, uint32_t(x->desc.format), x->desc.levels, q->bytes };
        fwrite(words, sizeof(words), 1, f);
        fwrite(q->data, 1, q->bytes, f);
    }
    const uint32_t sizes[] = { 0x20444e45, sizeof(render::VertexElement), sizeof(render::FixedVertexConstants), sizeof(render::FixedFragmentConstants), sizeof(render::Sampler) };
    fwrite(sizes, sizeof(sizes), 1, f);
    fclose(f);
    logInfo("LISTE couches de l'image %u dans %s (%.1f ecrans)", frame.index, path, screens);
}

// Setting debug_frame_every=N: every Nth frame, each draw on a short line, with the part of the screen its box covers.
static void listFrame(const render::Frame& frame)
{
    double blended = 0.0;
    logInfo("LISTE image %u : %u passes, %.0f s", frame.index, frame.sceneCount, double(sceKernelGetProcessTimeWide()) / 1.0e6);
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& s = frame.scenes[i];
        logInfo("LISTE P %u %ux%u %u %d", i, s.width, s.height, s.drawCount, s.depthCleared);
        for (uint32_t n = 0; n < s.drawCount; ++n)
        {
            const render::DrawCall& d = frame.draws[s.firstDraw + n];
            const render::DrawState& t = d.state;
            const float* c = d.vertexConstants != render::NoConstants ? frame.constants + d.vertexConstants : nullptr;
            // The area on the screen: the sum of the triangles', in tenths of a percent (what the chip fills), clipped roughly.
            double area = 0.0;
            char middle[200] = "";       // the faces over the middle of the picture: distance, side
            int written = 0;
            const render::VertexLayout& l = render::layout(t.layout);
            const render::VertexElement* e = nullptr;
            for (uint32_t k = 0; k < l.count; ++k)
                if (l.elements[k].usage == render::UsagePosition && !l.elements[k].stream)
                    e = &l.elements[k];
            if (e && c && d.vertices && (t.vertexProgram == render::VpFixed || t.vertexProgram == render::VpFixedFog))
            {
                float x[3] = {}, y[3] = {}, w[3] = {}, gx[3] = {}, gy[3] = {};
                bool ok[3] = {};
                const bool list = t.primitive == render::PrimitiveTriangles;
                for (uint32_t k = 0; k < d.count; ++k)
                {
                    const uint32_t v = d.indices ? d.indices[k] : k;
                    float q[3];
                    memcpy(q, static_cast<const uint8_t*>(d.vertices) + v * l.stride + e->offset, 12);
                    float h[4];
                    for (int j = 0; j < 4; ++j)
                        h[j] = q[0] * c[j] + q[1] * c[4 + j] + q[2] * c[8 + j] + c[12 + j];
                    const uint32_t at = list ? k % 3 : 2;
                    if (!list)
                        for (int j = 0; j < 2; ++j)
                            x[j] = x[j + 1], y[j] = y[j + 1], ok[j] = ok[j + 1], w[j] = w[j + 1], gx[j] = gx[j + 1], gy[j] = gy[j + 1];
                    w[at] = h[3], gx[at] = h[0], gy[at] = h[1];
                    ok[at] = h[3] > 0.05f;
                    x[at] = ok[at] ? std::min(1.0f, std::max(-1.0f, h[0] / h[3])) : 0.0f;
                    y[at] = ok[at] ? std::min(1.0f, std::max(-1.0f, h[1] / h[3])) : 0.0f;
                    if ((list ? at == 2 : k >= 2) && ok[0] && ok[1] && ok[2])
                    {
                        const float turn = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
                        area += t.cullMode == 1 ? std::fabs(turn) : 0.5 * std::fabs(turn);
                    }
                    if ((list ? at == 2 : k >= 2) && written < 150 && s.width == 960)
                    {
                        // Homogeneous edges: right also with a corner behind the camera.
                        const float e0 = gx[1] * gy[2] - gx[2] * gy[1], e1 = gx[2] * gy[0] - gx[0] * gy[2], e2 = gx[0] * gy[1] - gx[1] * gy[0];
                        if ((e0 > 0.0f && e1 > 0.0f && e2 > 0.0f) || (e0 < 0.0f && e1 < 0.0f && e2 < 0.0f))
                        {
                            const float depth = (e0 * w[0] + e1 * w[1] + e2 * w[2]) / (e0 + e1 + e2);
                            if (depth > 0.0f && depth < 3.0f)
                                written += snprintf(middle + written, sizeof(middle) - written, " %u:%.3f%c", k / 3, double(depth), e0 > 0.0f ? '+' : '-');
                        }
                    }
                }
                area *= 1000.0 / 8.0;
            }
            else
                area = -1.0;
            if (t.blendEnable && area > 0.0)
                blended += area / 1000.0 * (s.width * s.height) / (960.0 * 544.0);
            const auto name = [](const render::TextureStorage* x) { return unsigned(uintptr_t(x) >> 4 & 0xffff); };
            const bool fixed = t.fragmentProgram == render::FpFixedModulateFog && d.fragmentConstants != render::NoConstants;
            const float scale = fixed ? reinterpret_cast<const render::FixedFragmentConstants*>(frame.constants + d.fragmentConstants)->scale[0] : 0.0f;
            logInfo("LISTE %u.%u v%u f%u p%u n%u i%05x g%05x t%04x %ux%u f%u%s b%u/%u/%u m%x a%u z%u%u%u c%u A%.0f S%g", i, n, t.vertexProgram,
                    t.fragmentProgram, t.primitive, d.count, unsigned(uintptr_t(d.indices) >> 1 & 0xfffff), unsigned(uintptr_t(d.vertices) >> 2 & 0xfffff),
                    name(t.textures[0]), t.textures[0] ? t.textures[0]->desc.width : 0, t.textures[0] ? t.textures[0]->desc.height : 0,
                    t.textures[0] ? unsigned(t.textures[0]->desc.format) : 0, t.textures[0] && t.textures[0]->desc.target ? "C" : "",
                    t.blendEnable, t.srcBlend, t.dstBlend, t.colorMask, t.alphaTest, t.depthEnable, t.depthWrite, t.depthFunc, t.cullMode, area, double(scale));
            if (c && (t.vertexProgram == render::VpFixed || t.vertexProgram == render::VpFixedFog))
            {
                const auto& v = *reinterpret_cast<const render::FixedVertexConstants*>(c);
                const float* camera = v.view == render::NoConstants ? nullptr : frame.constants + v.view;
                logInfo("LISTE   vue %u.%u %s cam %.3f %.3f %.3f  objet %.3f %.3f %.3f", i, n, !camera ? "sans" : camera[27] == 0.0f ? "plate"
                        : camera[0] == 1.0f && camera[5] == 1.0f && camera[12] == 0.0f && camera[14] == 0.0f ? "identite" : "camera",
                        camera ? double(camera[12]) : 0.0, camera ? double(camera[13]) : 0.0, camera ? double(camera[14]) : 0.0,
                        double(v.worldView[12]), double(v.worldView[13]), double(v.worldView[14]));
            }
            if (written)
                logInfo("LISTE   milieu %u.%u%s", i, n, middle);
        }
    }
    dumpLayers(frame, blended);
}

static void writeSurface(const Texture* t, const char* path)
{
    FILE* f = fopen(path, "wb");
    if (!f)
        return;
    const uint32_t w = t->desc.width, h = t->desc.height, stride = alignUp(w, 8) * 4;
    uint8_t header[54] = { 'B', 'M' };
    const uint32_t words[] = { 54 + w * h * 4, 0, 54, 40, w, uint32_t(-int32_t(h)), 1u | 32u << 16, 0, w * h * 4 };
    memcpy(header + 2, words, sizeof(words));
    fwrite(header, 1, sizeof(header), f);
    for (uint32_t y = 0; y < h; ++y)
        fwrite(static_cast<const uint8_t*>(t->data) + y * stride, 1, w * 4, f);
    fclose(f);
}

// Setting debug_shot_every=S (seconds) with debug_shot_from=S: the picture as shot_<seconds>.bmp, for Vita3K, whose
// window stays black; each one makes the emulator slower for the rest of the run. The last surface of the screen's size is the picture.
static void timedShot(const render::Frame& frame)
{
    static const uint32_t every = uint32_t(Config::getInt("debug_shot_every", 0));
    static uint32_t due = uint32_t(Config::getInt("debug_shot_from", 0)), asked, second;
    static const Texture* picture;
    if (!every)
        return;
    const uint32_t now = uint32_t(sceKernelGetProcessTimeWide() / 1000000);
    if (!picture && now >= due)
    {
        for (uint32_t i = 0; i < frame.sceneCount; ++i)
        {
            const Texture* t = static_cast<const Texture*>(frame.scenes[i].target.color);
            if (t && !t->desc.cube && t->desc.width == 960 && t->desc.height == 544)
                picture = t;
        }
        asked = frame.index;
        second = now;
        due = now - now % every + every;
    }
    else if (picture && frame.index >= asked + 3)
    {
        char path[64];
        snprintf(path, sizeof(path), "ux0:data/bgevita/shot_%04u.bmp", unsigned(second));
        writeSurface(picture, path);
        picture = nullptr;
    }
}

// ---- GPU profile (setting debug_gpu_profile=1) ----------------------------------------------------------------------
// When every scene's vertex and fragment work ends, seen by a thread that watches notifications, and what the picture
// costs without some of its work: modes that take turns, eight frames each. At 2: nothing left out, every second, the
// frame alone, the picture between and the one after it apart, and the parts of a scene that smoke cuts.
namespace
{

enum : uint32_t { ProfileMarks = 96, ProfileBase = 256, ProfileModes = 8, ProfileScenes = 16, ProfileBlock = 8 };
const char* const s_profileNames[ProfileModes] = { "normale", "sans textures", "sommets seuls", "sans transparents",
                                                   "sans effets", "sans reflets", "couleur seule", "filtre simple" };
struct ProfileMark
{
    volatile unsigned int* vertexWord;
    volatile unsigned int* fragmentWord;
    uint32_t vertexValue, fragmentValue, submitted, vertexEnd;
    uint16_t width, height, draws;
    uint8_t  mode, scene, depth, skip, last;
};
ProfileMark             s_marks[ProfileMarks];
std::atomic<uint32_t>   s_markHead{0}, s_markTail{0};
struct ProfileSum { uint64_t vertex, fragment; uint32_t count, draws; uint16_t width, height; uint8_t depth; };
ProfileSum              s_profile[ProfileModes][ProfileScenes];
uint64_t                s_profileFrame[ProfileModes];       // first submit or previous end to last end
uint32_t                s_profileFrames[ProfileModes];
uint32_t                s_profileMode = 0;
bool                    s_profileSkip = false, s_profileClip = false;

int profileLevel()
{
    static const int level = Config::getInt("debug_gpu_profile", 0);
    return level;
}

bool profiling() { return profileLevel() != 0; }

const char* const s_pictureNames[3] = { "seule", "entre", "apres" };
uint32_t                s_profilePart = 0;              // level 2: scenes ended in this picture

void regionClip(SceGxmContext* context, uint32_t width, uint32_t height)
{
    if (s_profileClip)
        sceGxmSetRegionClip(context, SCE_GXM_REGION_CLIP_OUTSIDE, 0, 0, 31, 31);
    else
        sceGxmSetRegionClip(context, SCE_GXM_REGION_CLIP_NONE, 0, 0, width - 1, height - 1);
}

int profileThread(SceSize, void*)
{
    uint32_t vertexTail = 0, lastVertex = 0, lastFragment = 0, frameStart = 0, report = perf::now();
    for (;;)
    {
        const uint32_t head = s_markHead.load(std::memory_order_acquire);
        uint32_t tail = s_markTail.load(std::memory_order_relaxed);
        const uint32_t now = perf::now();
        while (vertexTail != head)
        {
            ProfileMark& m = s_marks[vertexTail % ProfileMarks];
            if (*m.vertexWord != m.vertexValue)
                break;
            m.vertexEnd = now;
            ++vertexTail;
        }
        while (tail != vertexTail)
        {
            ProfileMark& m = s_marks[tail % ProfileMarks];
            if (int32_t(*m.fragmentWord - m.fragmentValue) < 0)
                break;
            const auto later = [](uint32_t a, uint32_t b) { return int32_t(a - b) > 0 ? a : b; };
            const uint32_t v0 = later(lastVertex, m.submitted), f0 = later(lastFragment, m.vertexEnd);
            if (!m.scene)
                frameStart = later(lastFragment, m.submitted);
            if (!m.skip && m.scene < ProfileScenes)
            {
                ProfileSum& t = s_profile[m.mode][m.scene];
                t.vertex += uint32_t(m.vertexEnd - v0);
                t.fragment += int32_t(now - f0) > 0 ? now - f0 : 0;
                t.width = m.width; t.height = m.height; t.depth = m.depth; t.draws += m.draws;
                ++t.count;
                if (m.last)
                {
                    s_profileFrame[m.mode] += now - frameStart;
                    ++s_profileFrames[m.mode];
                }
            }
            lastVertex = m.vertexEnd;
            lastFragment = now;
            s_markTail.store(++tail, std::memory_order_release);
        }
        if (now - report > (profileLevel() == 2 ? 1000000u : 10000000u))
        {
            report = now;
            const double at = double(sceKernelGetProcessTimeWide()) / 1.0e6;
            for (uint32_t k = 0; k < (profileLevel() == 2 ? 3u : uint32_t(ProfileModes)); ++k)
            {
                if (profileLevel() == 2 && !s_profileFrames[k])
                    continue;
                char line[700];
                int n = snprintf(line, sizeof(line), "PROFILPUCE %.0f s %-17s %4u images %5.1f ms :", at, profileLevel() == 2 ? s_pictureNames[k] : s_profileNames[k],
                                 unsigned(s_profileFrames[k]),
                                 s_profileFrames[k] ? s_profileFrame[k] / 1000.0 / s_profileFrames[k] : 0.0);
                for (uint32_t i = 0; i < ProfileScenes; ++i)
                {
                    const ProfileSum& t = s_profile[k][i];
                    if (t.count && n < int(sizeof(line)) - 60)
                        n += snprintf(line + n, sizeof(line) - n, " [%ux%u%s %u d, s %.1f p %.1f]", t.width, t.height,
                                      t.depth ? "z" : "", unsigned(t.draws / t.count), t.vertex / 1000.0 / t.count,
                                      t.fragment / 1000.0 / t.count);
                }
                logInfo("%s", line);
            }
            memset(s_profile, 0, sizeof(s_profile));
            memset(s_profileFrame, 0, sizeof(s_profileFrame));
            memset(s_profileFrames, 0, sizeof(s_profileFrames));
        }
        sceKernelDelayThread(60);
    }
    return 0;
}

// The notifications of a scene about to end; fragment: the one the frame needs, or null.
void profileScene(SceGxmNotification* vertex, SceGxmNotification* fragment, const SceGxmNotification* done, uint32_t scene,
                  uint32_t width, uint32_t height, bool depth, uint32_t draws, bool last)
{
    const uint32_t head = s_markHead.load(std::memory_order_relaxed);
    while (head - s_markTail.load(std::memory_order_acquire) >= ProfileMarks - 1)
        sceKernelDelayThread(100);
    volatile unsigned int* words = sceGxmGetNotificationRegion() + ProfileBase + (head % ProfileMarks) * 2;
    vertex->address = words;
    vertex->value = head + 1;
    if (done)
        *fragment = *done;
    else
    {
        fragment->address = words + 1;
        fragment->value = head + 1;
    }
    ProfileMark& m = s_marks[head % ProfileMarks];
    m.vertexWord = vertex->address; m.vertexValue = vertex->value;
    m.fragmentWord = fragment->address; m.fragmentValue = fragment->value;
    m.submitted = perf::now();
    m.width = uint16_t(width); m.height = uint16_t(height); m.draws = uint16_t(draws);
    m.mode = uint8_t(s_profileMode); m.scene = uint8_t(scene > 255 ? 255 : scene); m.depth = depth; m.skip = s_profileSkip;
    m.last = last;
    s_markHead.store(head + 1, std::memory_order_release);
}

// Level 2: the end of a scene the picture's plan does not count.
void endPart(SceGxmContext* context, uint32_t width, uint32_t height, bool depth, uint32_t draws)
{
    if (profileLevel() != 2)
    {
        sceGxmEndScene(context, nullptr, nullptr);
        return;
    }
    SceGxmNotification vertex, fragment;
    profileScene(&vertex, &fragment, nullptr, s_profilePart++, width, height, depth, draws, false);
    sceGxmEndScene(context, &vertex, &fragment);
}

// Changes the draws of the frame for the mode whose turn it is.
void profileMode(const render::Frame& frame, int picture)
{
    static bool started = false;
    if (!started)
    {
        started = true;
        const SceUID id = sceKernelCreateThread("gpu_profile", profileThread, 70, 0x4000, 0, SCE_KERNEL_CPU_MASK_USER_2, nullptr);
        if (id >= 0)
            sceKernelStartThread(id, 0, nullptr);
    }
    if (profileLevel() == 2)
    {
        s_profileMode = uint32_t(picture);
        s_profilePart = 0;
        return;
    }
    s_profileMode = frame.index / ProfileBlock % ProfileModes;
    s_profileSkip = frame.index % ProfileBlock < 3;
    s_profileClip = s_profileMode == 2;
    uint32_t largest = 0;
    for (uint32_t i = 1; i < frame.sceneCount; ++i)
        if (frame.scenes[i].drawCount > frame.scenes[largest].drawCount)
            largest = i;
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& scene = frame.scenes[i];
        bool depth = false;
        for (uint32_t n = 0; n < scene.drawCount && !depth; ++n)
            depth = frame.draws[scene.firstDraw + n].state.depthEnable != 0;
        for (uint32_t n = 0; n < scene.drawCount; ++n)
        {
            render::DrawCall& d = frame.draws[scene.firstDraw + n];
            render::DrawState& s = d.state;
            if (s.vertexProgram == render::VpClear)
                continue;
            switch (s_profileMode)
            {
            case 1:
                for (const render::TextureStorage*& t : s.textures)
                    t = nullptr;
                break;
            case 3:
                if (depth && (s.alphaTest || s.blendEnable))
                    d.count = 0;
                break;
            case 4:
                if (!depth)
                    d.count = 0;
                break;
            case 5:
                if (depth && i != largest)
                    d.count = 0;
                break;
            case 6:
                if (s.vertexProgram == render::VpFixed || s.vertexProgram == render::VpFixedFog)
                    s.fragmentProgram = s.vertexProgram == render::VpFixed ? render::FpFixedColor : render::FpFixedColorFog;
                break;
            case 7:
                for (render::Sampler& p : s.samplers)
                {
                    p.filter = 0;
                    p.mip = uint8_t((p.mip & ~3) | ((p.mip & 3) == render::MipLinear ? 1 : p.mip & 3));
                }
                break;
            default:
                break;
            }
        }
    }
}

}

void FrameRenderer::planFrame(const render::Frame& frame, bool stretchDirect)
{
    timedShot(frame);
    static const uint32_t traced = uint32_t(Config::getInt("debug_frame", 0));
    if (traced && frame.index == traced)
        traceFrame(frame);
    static const uint32_t listed = uint32_t(Config::getInt("debug_frame_every", 0));
    if (listed && frame.index % listed == 0 && !m_checking && m_picture != 1)
        listFrame(frame);
    lighten(frame);
    if (profiling() && !m_checking)
        profileMode(frame, m_picture);
    // Three frames later (the GPU is done with it): the surfaces it drew to, as surf_<scene>.bmp.
    if (traced && frame.index == traced + 3)
        for (uint32_t i = 0; i < frame.sceneCount; ++i)
        {
            const Texture* t = static_cast<const Texture*>(frame.scenes[i].target.color);
            if (!t || t->desc.cube)
                continue;
            char path[64];
            snprintf(path, sizeof(path), "ux0:data/bgevita/surf_%02u.bmp", unsigned(i));
            writeSurface(t, path);
        }
    m_plan.resize(frame.sceneCount);
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& scene = frame.scenes[i];
        bool used = scene.target.depth && scene.depthCleared;
        for (uint32_t n = 0; n < scene.drawCount && scene.target.depth && !used; ++n)
            used = frame.draws[scene.firstDraw + n].state.depthEnable != 0;
        m_plan[i].depthUsed = used;
        m_plan[i].skipped = false;
        m_plan[i].deferred = false;
        m_plan[i].after = ~0u;
        m_plan[i].also = nullptr;
        m_plan[i].carriedTo = i;
    }

    // A scene of colour clears alone (the game clears the back buffer right after Present) moves to the start of
    // the next scene on its target when nothing in between samples that target and its depth clear is dead.
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& scene = frame.scenes[i];
        bool clears = scene.drawCount != 0;
        for (uint32_t n = 0; n < scene.drawCount && clears; ++n)
        {
            const render::DrawState& s = frame.draws[scene.firstDraw + n].state;
            clears = s.vertexProgram == render::VpClear && !s.depthEnable;
        }
        if (!clears)
            continue;
        uint32_t next = i + 1;
        while (next < frame.sceneCount && (frame.scenes[next].target.color != scene.target.color
                                           || frame.scenes[next].target.face != scene.target.face))
            ++next;
        if (next == frame.sceneCount)
            continue;
        bool sampled = false;
        for (uint32_t k = i + 1; k < next && scene.target.color && !sampled; ++k)
        {
            const render::Scene& between = frame.scenes[k];
            for (uint32_t n = 0; n < between.drawCount && !sampled; ++n)
                for (const render::TextureStorage* t : frame.draws[between.firstDraw + n].state.textures)
                    sampled = sampled || t == scene.target.color;
        }
        if (sampled)
            continue;
        if (scene.target.depth && scene.depthCleared)
        {
            bool dead = true;
            for (uint32_t k = i + 1; k < frame.sceneCount; ++k)
            {
                if (frame.scenes[k].target.depth == scene.target.depth && m_plan[k].depthUsed)
                {
                    dead = frame.scenes[k].depthCleared;
                    break;
                }
            }
            if (!dead)
                continue;
        }
        m_plan[i].skipped = true;
        m_plan[i].carriedTo = next;
        m_plan[i].depthUsed = false;
    }
    // A carried scene that is itself carried passes its clears on.
    for (uint32_t i = frame.sceneCount; i-- > 0;)
    {
        if (m_plan[i].skipped && m_plan[m_plan[i].carriedTo].skipped)
            m_plan[i].carriedTo = m_plan[m_plan[i].carriedTo].carriedTo;
    }

    // A stretched back buffer whose scenes need no depth is drawn to the display at its resolution: no offscreen
    // store and no scaling pass.
    Slot& slot = m_slots[frame.index % Slots];
    slot.direct = frame.width == 960 && frame.height == 544;
    if (!slot.direct && stretchDirect)
    {
        bool any = false, depth = false;
        for (uint32_t i = 0; i < frame.sceneCount; ++i)
        {
            if (frame.scenes[i].target.color || m_plan[i].skipped)
                continue;
            any = true;
            depth = depth || m_plan[i].depthUsed;
        }
        slot.direct = any && !depth;
    }
    fusePasses(frame, frame.width == 960 && frame.height == 544);
    joinSun(frame);
    foldCopies(frame);
    mergeEffect(frame);
}

namespace
{
bool samples(const render::Frame& frame, const render::Scene& s, const render::TextureStorage* texture);
bool clearsAll(const render::Frame& frame, const render::Scene& s);
bool readsTargetAlpha(uint8_t factor);
}

// The nine copies of one texel each into a row of sixteen (D3D_SunSampleQueue): where from, where to.
bool FrameRenderer::takeSun(const render::Frame& frame, const render::Scene& s, SunTaken* out) const
{
    const render::TextureStorage* to = s.target.color;
    if (!to || to->desc.width != 16 || to->desc.height != 1 || to->desc.cube || !s.drawCount || s.drawCount > SunPoints)
        return false;
    const render::TextureStorage* from = frame.draws[s.firstDraw].state.textures[0];
    if (!from || !from->desc.target || from->desc.cube || static_cast<const Texture*>(from)->drawnWidth)
        return false;
    out->to = to;
    out->count = s.drawCount;
    for (uint32_t n = 0; n < s.drawCount; ++n)
    {
        const render::DrawCall& d = frame.draws[s.firstDraw + n];
        if (d.count != 4 || d.state.vertexProgram != render::VpCScreen || d.state.fragmentProgram != render::FpCScreen
            || d.state.blendEnable || d.state.textures[0] != from || d.state.textures[1])
            return false;
        const float* v = static_cast<const float*>(d.vertices);
        const float x = (v[3] + v[13]) * 0.5f * from->desc.width, y = (v[4] + v[14]) * 0.5f * from->desc.height;
        const float at = ((v[0] + v[10]) * 0.5f + 1.0f) * 8.0f;
        if (!(x >= 0.0f && y >= 0.0f && at >= -0.25f && x < from->desc.width && y < from->desc.height && at < 15.5f)
            || std::fabs((v[13] - v[3]) * from->desc.width - 1.0f) > 0.01f || std::fabs((v[14] - v[4]) * from->desc.height - 1.0f) > 0.01f)
            return false;
        out->x[n] = uint16_t(x);
        out->y[n] = uint16_t(y);
        out->at[n] = uint16_t(at + 0.5f);
    }
    return true;
}


// A copy of what is drawn on a small target before the first part of the picture (up to scene a): one scene, from a clear.
bool FrameRenderer::copyShadow(const render::Frame& frame, uint32_t a, const render::TextureStorage* of, uint32_t at)
{
    uint32_t scene = ~0u;
    for (uint32_t k = 0; k < a; ++k)
        if (frame.scenes[k].target.color == of)
        {
            if (scene != ~0u || m_plan[k].skipped || m_plan[k].depthUsed || m_plan[k].also)
                return false;
            scene = k;
        }
    if (scene == ~0u || at >= MaxShadows || of->desc.cube || of->desc.width > 256 || of->desc.height > 256
        || static_cast<const Texture*>(of)->drawnWidth || !clearsAll(frame, frame.scenes[scene]))
        return false;
    for (uint32_t k = 0; k <= scene; ++k)       // none of the first part's draws from before it
        if ((k == a || (m_plan[k].skipped && m_plan[k].carriedTo == a)) && samples(frame, frame.scenes[k], of))
            return false;
    ShadowCopy& c = m_shadows[at];
    if (c.texture && (c.texture->desc.width != of->desc.width || c.texture->desc.height != of->desc.height || c.texture->desc.format != of->desc.format))
        return false;
    if (!c.texture)
        c.texture = static_cast<Texture*>(createTexture(of->desc));
    if (!c.texture)
        return false;
    c.of = of;
    c.scene = scene;
    return true;
}

void FrameRenderer::joinSun(const render::Frame& frame)
{
    m_shadowsUsed = 0;
    static const bool wanted = Config::getInt("join_sun", 1) != 0;
    m_sunScenes.clear();
    m_sunMerged = false;
    if (!wanted || (pf_gpu_old & 67108864))
        return;
    SunTaken taken;
    const render::TextureStorage* picture = nullptr;
    std::vector<uint32_t>& suns = m_sunScenes;
    for (uint32_t p = 0; p < frame.sceneCount; ++p)
    {
        if (m_plan[p].skipped || !takeSun(frame, frame.scenes[p], &taken))
            continue;
        const render::TextureStorage* from = frame.draws[frame.scenes[p].firstDraw].state.textures[0];
        if (!picture)
            picture = from;
        if (from == picture)
            suns.push_back(p);
    }
    if (suns.empty())
        return;
    if (!sunKeeps(frame, picture))
    {
        static uint32_t s_kept = 0;
        if (++s_kept % 1024 == 1)
            logInfo("gxm: the picture stays cut, its alpha is used after the sun (frame %u, %u times)", frame.index, s_kept);
        return suns.clear();
    }
    const auto on = [&](uint32_t i) { return !m_plan[i].skipped && frame.scenes[i].target.color == picture; };
    uint32_t a = suns.front();
    for (uint32_t i = 0; i < suns.front(); ++i)
        if (on(i))
            a = i;
    if (a == suns.front())
        return suns.clear();
    const auto close = [&](uint32_t part)
    {
        for (const uint32_t p : suns)
            if (p < part && m_plan[p].after == ~0u)
                m_plan[p].after = part;
    };
    // Each part of the picture goes with the next, up to the last.
    for (uint32_t b = a + 1; b < frame.sceneCount; ++b)
    {
        if (!on(b))
            continue;
        render::Scene& first = frame.scenes[a];
        render::Scene& rest = frame.scenes[b];
        const bool flat = !rest.target.depth;       // the last part tests no depth
        bool good = first.target.depth && (flat || first.target.depth == rest.target.depth) && !rest.depthCleared && first.width == rest.width
                    && first.height == rest.height && first.target.face == rest.target.face;
        const auto reads = [&](uint32_t part, const render::TextureStorage* t)
        {
            for (uint32_t k = 0; k <= part; ++k)
                if ((k == part || (m_plan[k].skipped && m_plan[k].carriedTo == part)) && samples(frame, frame.scenes[k], t))
                    return true;
            return false;
        };
        // What is drawn in between must not need the first part. Drawn over what the first part reads (the small shadow of
        // the next object), it waits for the whole picture, if nothing up to there reads it; otherwise the first part gets a
        // copy of what was there, drawn the same way.
        std::vector<uint32_t>& waits = m_sunWaits;
        waits.clear();
        uint32_t copies = m_shadowsUsed;
        for (uint32_t i = a + 1; i < b && good; ++i)
        {
            const render::Scene& q = frame.scenes[i];
            if (sunScene(i) || m_plan[i].skipped)
                continue;
            good = q.target.color && !samples(frame, q, picture) && (!m_plan[i].depthUsed || q.target.depth != first.target.depth);
            if (!good || !reads(a, q.target.color))
                continue;
            bool alone = !reads(b, q.target.color) && (!m_plan[i].depthUsed || q.depthCleared);
            for (uint32_t k = a + 1; k < b && alone; ++k)
                alone = k == i || m_plan[k].skipped || (!samples(frame, frame.scenes[k], q.target.color) && frame.scenes[k].target.color != q.target.color
                                                        && !samples(frame, q, frame.scenes[k].target.color));
            if (alone)
            {
                waits.push_back(i);
                continue;
            }
            bool known = false;
            for (uint32_t c = m_shadowsUsed; c < copies; ++c)
                known = known || m_shadows[c].of == q.target.color;
            if (known)
                continue;
            good = copyShadow(frame, a, q.target.color, copies);
            copies += good;
        }
        if (!good)
        {   // the points come before this part, after those already together
            static uint32_t s_cut = 0;
            if (!s_cut++)
                logInfo("gxm: the picture stays cut for the sun (frame %u, scenes %u and %u)", frame.index, a, b);
            if (s_cut % 1024 == 0)
                logInfo("gxm: the picture stayed cut for the sun %u times (frame %u, scenes %u and %u)", s_cut, frame.index, a, b);
            close(a);
            a = b;
            continue;
        }
        for (const uint32_t i : waits)
            m_plan[i].after = b;
        for (; m_shadowsUsed < copies; ++m_shadowsUsed)
        {
            const ShadowCopy& c = m_shadows[m_shadowsUsed];
            m_plan[c.scene].also = &c.texture->surfaces[0];
            for (uint32_t k = 0; k <= a; ++k)
                if (k == a || (m_plan[k].skipped && m_plan[k].carriedTo == a))
                    for (uint32_t n = 0; n < frame.scenes[k].drawCount; ++n)
                        for (const render::TextureStorage*& t : frame.draws[frame.scenes[k].firstDraw + n].state.textures)
                            if (t == c.of)
                                t = c.texture;
        }
        if (flat)
        {
            rest.target.depth = first.target.depth;
            for (uint32_t n = 0; n < rest.drawCount; ++n)
                frame.draws[rest.firstDraw + n].state.depthEnable = frame.draws[rest.firstDraw + n].state.depthWrite = 0;
        }
        for (uint32_t i = 0; i < a; ++i)
            if (m_plan[i].after == a)
                m_plan[i].after = b;
        rest.depthCleared = first.depthCleared;
        rest.clearDepth = first.clearDepth;
        for (uint32_t k = 0; k < a; ++k)
            if (m_plan[k].skipped && m_plan[k].carriedTo == a)
                m_plan[k].carriedTo = b;
        m_plan[b].depthUsed = m_plan[a].depthUsed || m_plan[b].depthUsed;
        m_plan[a].skipped = true;
        m_plan[a].carriedTo = b;
        m_plan[a].depthUsed = false;
        if (!m_sunJoined++)
            logInfo("gxm: the picture is no longer cut for the sun (frame %u, scenes %u and %u)", frame.index, a, b);
        a = b;
    }
    close(a);
    // What is drawn after the points leaves the distances as they were then: they are read once the picture is whole.
    for (uint32_t i = suns.front() + 1; i < frame.sceneCount; ++i)
        for (uint32_t n = 0; n < frame.scenes[i].drawCount && frame.scenes[i].target.color == picture; ++n)
        {
            render::DrawCall& d = frame.draws[frame.scenes[i].firstDraw + n];
            if (d.state.colorMask == 8 && !d.state.depthWrite)
                d.count = 0;
            d.state.colorMask &= 7;
        }
}

// Whether that may be done: nothing on the picture between two of the points' scenes, and nothing after them uses its alpha.
bool FrameRenderer::sunKeeps(const render::Frame& frame, const render::TextureStorage* picture) const
{
    bool used = true;
    for (const TargetAlpha& a : m_alpha)
        if (a.texture == picture)
            used = a.used;
    for (uint32_t i = m_sunScenes.front() + 1; i < frame.sceneCount && !used; ++i)
    {
        const render::Scene& s = frame.scenes[i];
        if (s.target.color != picture)
            continue;
        used = i < m_sunScenes.back();
        for (uint32_t n = 0; n < s.drawCount && !used; ++n)
        {
            const render::DrawState& d = frame.draws[s.firstDraw + n].state;
            used = d.blendEnable && (readsTargetAlpha(d.srcBlend) || readsTargetAlpha(d.dstBlend));
        }
    }
    return !used;
}

// The answer of the last picture the chip is done with; false: it is in the texture, as asked.
bool FrameRenderer::readSun(const render::TextureStorage* texture, void* data) const
{
    const uint32_t head = m_sunHead.load(std::memory_order_acquire);
    for (uint32_t k = 1; k <= 12 && k <= head; ++k)
    {
        const SunTaken& s = m_sunTaken[(head - k) % 16];
        if (s.to != texture || !finished(const_cast<FrameRenderer*>(this), s.frame))
            continue;
        if (!s.from)
            return false;
        uint32_t* out = static_cast<uint32_t*>(data);
        memset(out, 0, 16 * 4);
        for (uint32_t n = 0; n < s.count; ++n)
            out[s.at[n] & 15] = *reinterpret_cast<const uint32_t*>(s.from + s.y[n] * s.stride + s.x[n] * 4);
        return true;
    }
    return false;
}

// 0: every pass as the game asked for it (essai.txt, line "passes", to compare on the console).
extern "C" { int pf_fuse_passes = 1; }

namespace
{

// A quad over the whole target, from corners in clip space (x y z, stride floats apart, top left then bottom right third).
bool wholeTarget(const float* v, uint32_t stride, uint32_t width, uint32_t height)
{
    const float x = 1.0f / width, y = 1.0f / height;
    return v[0] <= -1.0f - 0.9f * x && v[1] >= 1.0f + 0.9f * y && v[2 * stride] >= 1.0f - 1.1f * x
        && v[2 * stride + 1] <= -1.0f + 1.1f * y;
}

bool clearsAll(const render::Frame& frame, const render::Scene& s)
{
    if (!s.drawCount)
        return false;
    const render::DrawCall& d = frame.draws[s.firstDraw];
    return d.state.vertexProgram == render::VpClear && d.state.colorMask == 0xf && d.count == 4
        && wholeTarget(static_cast<const float*>(d.vertices), 3, s.width, s.height);
}

bool samples(const render::Frame& frame, const render::Scene& s, const render::TextureStorage* texture)
{
    for (uint32_t n = 0; n < s.drawCount; ++n)
        for (const render::TextureStorage* t : frame.draws[s.firstDraw + n].state.textures)
            if (t == texture)
                return true;
    return false;
}

}

// Bits: 1 colour masks, 2 depth clears, 4 full-screen effects, 8 order and last effect as the game asked (essai.txt, line "puce").
extern "C" { int pf_gpu_old = 0; }
// 1: no picture between two of the game's (gamepad.c: a touch at the top of the screen, to compare).
extern "C" { volatile int pf_between_off = 0; }
// 1: a menu is open (inputbackend.c).
extern "C" { volatile int pf_menu = 0; }

namespace
{

bool readsTargetAlpha(uint8_t factor)
{
    return factor == 7 || factor == 8 || factor == 11;      // DESTALPHA, INVDESTALPHA, SRCALPHASAT
}

bool readsSourceAlpha(uint8_t factor)
{
    return factor == 5 || factor == 6 || (factor >= 11 && factor <= 13);
}

const render::FixedMultiFragmentConstants* multiConstants(const render::Frame& frame, const render::DrawCall& d)
{
    return d.fragmentConstants == render::NoConstants ? nullptr
         : reinterpret_cast<const render::FixedMultiFragmentConstants*>(frame.constants + d.fragmentConstants);
}

// No stage of the effect multiplies by the alpha of the colour so far or makes a dot product.
bool simpleStages(const render::FixedMultiFragmentConstants& m)
{
    for (int i = 0; i < 3; ++i)
        if (m.keepAlpha[i] != 0.0f || m.addAlpha[i] != 0.0f)
            return false;
    return m.dot[3] == 0.0f;
}

// The first texel over the second by its own alpha, and no more: the depth blur laid on.
bool mixes(const render::Frame& frame, const render::DrawCall& d, const render::FixedMultiFragmentConstants& m)
{
    if (d.vertexConstants == render::NoConstants || m.dot[3] != 0.0f)
        return false;
    const render::FixedVertexConstants& v = *reinterpret_cast<const render::FixedVertexConstants*>(frame.constants + d.vertexConstants);
    for (int k = 0; k < 4; ++k)
        if (m.textureMask[k] != 1.0f || m.addMask[k] != 0.0f || m.scale[k] != 1.0f || v.diffuseMask[k] != 0.0f || v.factorMask[k] != 0.0f)
            return false;
    if (m.keep[0] != 0.0f || m.keepAlpha[0] != 1.0f || m.add[0] != 1.0f || m.addAlpha[0] != -1.0f || m.bias[0] != 0.0f)
        return false;
    for (int k = 1; k < 3; ++k)
        if (m.keep[k] != 1.0f || m.keepAlpha[k] != 0.0f || m.add[k] != 0.0f || m.addAlpha[k] != 0.0f || m.bias[k] != 0.0f)
            return false;
    return true;
}

// The first texel, plus the second by the alpha of the colour, twice over: the veil laid over the picture.
bool addsTwice(const render::Frame& frame, const render::DrawCall& d, const render::FixedMultiFragmentConstants& m)
{
    const render::DrawState& s = d.state;
    if (d.vertexConstants == render::NoConstants || m.dot[3] != 0.0f || s.alphaTest || !s.textures[1] || s.textures[1] != s.textures[2]
        || memcmp(&s.samplers[1], &s.samplers[2], sizeof(render::Sampler)) != 0)
        return false;
    const render::FixedVertexConstants& v = *reinterpret_cast<const render::FixedVertexConstants*>(frame.constants + d.vertexConstants);
    for (int k = 0; k < 3; ++k)
        if (m.textureMask[k] != 1.0f || m.addMask[k] != 0.0f || m.scale[k] != 1.0f || v.diffuseMask[k] != 0.0f || v.factorMask[k] != 0.0f)
            return false;
    if (m.textureMask[3] != 0.0f || m.addMask[3] != 0.0f || m.scale[3] != 1.0f)
        return false;
    for (int k = 0; k < 3; ++k)
        if (m.keep[k] != 1.0f || m.keepAlpha[k] != 0.0f || m.add[k] != 0.0f || m.addAlpha[k] != (k < 2 ? 1.0f : 0.0f) || m.bias[k] != 0.0f)
            return false;
    const render::VertexLayout& l = render::layout(s.layout);
    const render::VertexElement* e[2] = {};
    for (uint32_t i = 0; i < l.count; ++i)
        if (l.elements[i].usage == render::UsageTex0 + 1 || l.elements[i].usage == render::UsageTex0 + 2)
            e[l.elements[i].usage - render::UsageTex0 - 1] = &l.elements[i];
    return e[0] && e[1] && e[0]->stream == e[1]->stream && e[0]->offset == e[1]->offset && e[0]->type == e[1]->type;
}

// Whether the alpha a draw outputs depends on the alpha of its texels (ff_f.cg, ff_multi_f.cg: the constants tell).
bool alphaUsesTexel(const render::Frame& frame, const render::DrawCall& d)
{
    switch (d.state.fragmentProgram)
    {
    case render::FpFixedTexture:
    case render::FpFixedProjected:
    case render::FpFixedTextureFog:
    case render::FpFixedProjectedFog:
    {
        if (d.fragmentConstants == render::NoConstants)
            return true;
        const render::FixedFragmentConstants& c = *reinterpret_cast<const render::FixedFragmentConstants*>(frame.constants + d.fragmentConstants);
        return c.textureMask[3] != 0.0f || c.addMask[3] != 0.0f;
    }
    default:
        return true;
    }
}

// Whether the colour a draw outputs depends on the alpha of its texels.
bool colorUsesAlpha(const render::Frame& frame, const render::DrawCall& d)
{
    switch (d.state.fragmentProgram)
    {
    case render::FpFixedTexture:
    case render::FpFixedProjected:
    case render::FpFixedTextureFog:
    case render::FpFixedProjectedFog:
    case render::FpFixedBlend:
    case render::FpFixedBlendProjected:
    case render::FpFixedMultiOne:
    case render::FpFixedMultiSimple:
    case render::FpFixedMultiSum:
    case render::FpFixedModulateFog:
    case render::FpFixedRamp:
    case render::FpCScreen:
        return false;
    case render::FpFixedMulti:
    {
        const render::FixedMultiFragmentConstants* m = multiConstants(frame, d);
        return !m || !simpleStages(*m);
    }
    default:
        return true;
    }
}

// The same triangles at the same place: the same pixels at the same depth.
bool sameSurface(const render::Frame& frame, const render::DrawCall& a, const render::DrawCall& b)
{
    return a.vertices == b.vertices && a.indices == b.indices && a.count == b.count && a.viewport == b.viewport
        && a.state.vertexProgram == b.state.vertexProgram && a.state.layout == b.state.layout
        && a.state.primitive == b.state.primitive && a.state.cullMode == b.state.cullMode
        && a.state.depthEnable == b.state.depthEnable && a.state.depthFunc == b.state.depthFunc
        && a.state.depthBias == b.state.depthBias
        && (a.state.vertexProgram == render::VpFixed || a.state.vertexProgram == render::VpFixedFog)
        && a.vertexConstants != render::NoConstants && b.vertexConstants != render::NoConstants
        && (a.vertexConstants == b.vertexConstants
            || memcmp(frame.constants + a.vertexConstants, frame.constants + b.vertexConstants, 64) == 0);
}

const render::VertexElement* element(const render::VertexLayout& l, uint8_t usage)
{
    for (uint32_t i = 0; i < l.count; ++i)
        if (l.elements[i].usage == usage && !l.elements[i].stream)
            return &l.elements[i];
    return nullptr;
}

// The draw covers the target pixel for pixel, with its first texture.
bool wholeScreen(const render::DrawCall& d, uint32_t width, uint32_t height)
{
    if (d.indices || d.count != 4 || d.state.primitive != render::PrimitiveStrip || !d.vertices)
        return false;
    const render::VertexLayout& l = render::layout(d.state.layout);
    const render::VertexElement* p = element(l, render::UsagePosition);
    const render::VertexElement* t = element(l, render::UsageTex0);
    if (!p || p->type != render::TypeFloat4 || !t || t->type != render::TypeFloat2)
        return false;
    bool corners[4] = {};
    for (int k = 0; k < 4; ++k)
    {
        float v[4], uv[2];
        memcpy(v, static_cast<const uint8_t*>(d.vertices) + k * l.stride + p->offset, 16);
        memcpy(uv, static_cast<const uint8_t*>(d.vertices) + k * l.stride + t->offset, 8);
        const bool right = v[0] > width * 0.5f, low = v[1] > height * 0.5f;
        if (std::fabs(v[0] - (right ? width - 0.5f : -0.5f)) > 0.01f || std::fabs(v[1] - (low ? height - 0.5f : -0.5f)) > 0.01f
            || v[3] != 1.0f || uv[0] != (right ? 1.0f : 0.0f) || uv[1] != (low ? 1.0f : 0.0f))
            return false;
        corners[(right ? 1 : 0) + (low ? 2 : 0)] = true;
    }
    return corners[0] && corners[1] && corners[2] && corners[3];
}

// A rectangle over every pixel, whatever it reads.
bool covers(const render::DrawCall& d, uint32_t width, uint32_t height)
{
    if (d.indices || d.count != 4 || d.state.primitive != render::PrimitiveStrip || !d.vertices)
        return false;
    const render::VertexLayout& l = render::layout(d.state.layout);
    const render::VertexElement* p = element(l, render::UsagePosition);
    if (!p || p->type != render::TypeFloat4)
        return false;
    bool corners[4] = {};
    for (int k = 0; k < 4; ++k)
    {
        float v[4];
        memcpy(v, static_cast<const uint8_t*>(d.vertices) + k * l.stride + p->offset, 16);
        const bool right = v[0] > width * 0.5f, low = v[1] > height * 0.5f;
        if ((right ? v[0] < width - 0.51f : v[0] > 0.0f) || (low ? v[1] < height - 0.51f : v[1] > 0.0f) || v[3] != 1.0f)
            return false;
        corners[(right ? 1 : 0) + (low ? 2 : 0)] = true;
    }
    return corners[0] && corners[1] && corners[2] && corners[3];
}

// FpFixedModulateFog without a doubled or fourfold colour: nothing to cut at white.
bool unscaled(const render::Frame& frame, const render::DrawCall& d)
{
    if (d.fragmentConstants == render::NoConstants)
        return false;
    const render::FixedFragmentConstants& c = *reinterpret_cast<const render::FixedFragmentConstants*>(frame.constants + d.fragmentConstants);
    return c.scale[0] == 1.0f && c.scale[1] == 1.0f && c.scale[2] == 1.0f && c.scale[3] == 1.0f;
}

// Texture coordinates 0 and 1 of the layout are the same data.
bool sameCoordinates(uint8_t layout)
{
    const render::VertexLayout& l = render::layout(layout);
    const render::VertexElement* e[2] = {};
    for (uint32_t i = 0; i < l.count; ++i)
        if (l.elements[i].usage == render::UsageTex0 || l.elements[i].usage == render::UsageTex1)
            e[l.elements[i].usage - render::UsageTex0] = &l.elements[i];
    return e[0] && e[1] && e[0]->stream == e[1]->stream && e[0]->offset == e[1]->offset && e[0]->type == e[1]->type;
}

}

void FrameRenderer::lighten(const render::Frame& frame)
{
    // Full-screen effects: the program reads four textures and has every term; most effects need far fewer.
    if (!(pf_gpu_old & 4) && render::g_fogPrograms)
    {
        for (uint32_t i = 0; i < frame.drawCount; ++i)
        {
            render::DrawCall& d = frame.draws[i];
            render::DrawState& s = d.state;
            if (s.fragmentProgram != render::FpFixedMulti || !d.count)
                continue;
            const render::FixedMultiFragmentConstants* m = multiConstants(frame, d);
            if (m && !(pf_gpu_old & 16) && mixes(frame, d, *m))
            {
                s.fragmentProgram = render::FpFixedMultiMix;
                for (uint32_t t = 2; t < render::MaxSamplers; ++t)
                {
                    s.textures[t] = nullptr;
                    memset(&s.samplers[t], 0, sizeof(s.samplers[t]));
                }
                ++m_lightEffects;
                continue;
            }
            if (m && !(pf_gpu_old & 524288) && addsTwice(frame, d, *m))
            {
                s.fragmentProgram = render::FpFixedMultiTwice;
                for (uint32_t t = 2; t < render::MaxSamplers; ++t)
                {
                    s.textures[t] = nullptr;
                    memset(&s.samplers[t], 0, sizeof(s.samplers[t]));
                }
                ++m_lightEffects;
                continue;
            }
            if (!m || !simpleStages(*m))
                continue;
            const bool one = m->add[1] == 0.0f && m->keep[2] == 1.0f && m->add[2] == 0.0f && m->bias[2] == 0.0f
                          && (m->add[0] == 0.0f || (s.textures[1] == s.textures[0] && sameCoordinates(s.layout)
                              && (memcmp(&s.samplers[1], &s.samplers[0], sizeof(render::Sampler)) == 0
                                  || (s.textures[0] && !(pf_gpu_old & 8) && !static_cast<const Texture*>(s.textures[0])->drawnWidth
                                      && s.textures[0]->desc.levels <= 1
                                      && wholeScreen(d, s.textures[0]->desc.width, s.textures[0]->desc.height)))));
            s.fragmentProgram = one ? render::FpFixedMultiOne : render::FpFixedMultiSimple;
            for (uint32_t t = 1; t < render::MaxSamplers && one; ++t)
            {
                s.textures[t] = nullptr;
                memset(&s.samplers[t], 0, sizeof(s.samplers[t]));
            }
            ++m_lightEffects;
        }
    }

    if (!(pf_gpu_old & 16) && render::g_fogPrograms)
    {
        static const bool on = Config::getInt("short_programs", 1) != 0;
        uint32_t seen = render::NoConstants;
        bool modulates = false;
        for (uint32_t i = 0; i < frame.drawCount && on; ++i)
        {
            render::DrawCall& d = frame.draws[i];
            render::DrawState& s = d.state;
            if (!d.count || d.fragmentConstants == render::NoConstants)
                continue;
            if (s.fragmentProgram == render::FpFixedProjectedFog)
            {   // The scenery drawn again for the blur of what is far: its alpha alone, the fog is not in it.
                const render::FixedFragmentConstants& m = *reinterpret_cast<const render::FixedFragmentConstants*>(frame.constants + d.fragmentConstants);
                ++m_ramps;
                if (s.colorMask == 8 && !s.alphaTest && !s.blendEnable && !s.factorOutput && !m_rampsOff && m.textureMask[3] == 1.0f
                    && m.addMask[3] == 0.0f && m.scale[3] == 1.0f)
                {
                    s.fragmentProgram = render::FpFixedRamp;
                    ++m_rampsShort;
                }
            }
            else if (s.fragmentProgram == render::FpFixedTextureFog && !s.alphaTest)
            {
                if (d.fragmentConstants != seen)
                {
                    seen = d.fragmentConstants;
                    const render::FixedFragmentConstants& m = *reinterpret_cast<const render::FixedFragmentConstants*>(frame.constants + seen);
                    modulates = true;
                    for (int k = 0; k < 4; ++k)
                        modulates = modulates && m.textureMask[k] == 1.0f && m.addMask[k] == 0.0f;
                }
                if (modulates)
                    s.fragmentProgram = render::FpFixedModulateFog;
            }
            else if (s.fragmentProgram == render::FpFixedMultiSimple && d.vertexConstants != render::NoConstants)
            {
                // Texels only, in shares of one: nothing to cut on the way.
                const render::FixedMultiFragmentConstants& m = *multiConstants(frame, d);
                const render::FixedVertexConstants& v = *reinterpret_cast<const render::FixedVertexConstants*>(frame.constants + d.vertexConstants);
                bool sum = true;
                for (int k = 0; k < 3; ++k)
                    sum = sum && m.textureMask[k] == 1.0f && m.addMask[k] == 0.0f && m.scale[k] == 1.0f && v.diffuseMask[k] == 0.0f
                          && v.factorMask[k] == 0.0f && m.keep[k] >= 0.0f && m.add[k] >= 0.0f && m.keep[k] + m.add[k] <= 1.001f
                          && (m.bias[k] == 0.0f);
                if (sum)
                    s.fragmentProgram = render::FpFixedMultiSum;
            }
        }
    }

    // The depth buffer cleared as a whole by a draw, before any other uses it: the scene starts with that depth, so
    // the scene before does not store its own and this one does not load it.
    for (uint32_t i = 0; i < frame.sceneCount && !(pf_gpu_old & 2); ++i)
    {
        render::Scene& s = frame.scenes[i];
        if (!s.target.depth || s.depthCleared)
            continue;
        for (uint32_t n = 0; n < s.drawCount; ++n)
        {
            render::DrawCall& d = frame.draws[s.firstDraw + n];
            if (!d.count || !d.state.depthEnable)
                continue;
            const float* v = static_cast<const float*>(d.vertices);
            if (d.state.vertexProgram == render::VpClear && d.state.depthWrite && d.state.depthFunc == 8 && d.count == 4
                && wholeTarget(v, 3, s.width, s.height))
            {
                s.depthCleared = true;
                s.clearDepth = v[2];
                if (d.state.colorMask)
                    d.state.depthEnable = d.state.depthWrite = 0;
                else
                    d.count = 0;
                ++m_lightDepths;
            }
            break;
        }
    }

    // Opaque scenery that keeps the target's alpha: to the chip a partial colour mask is a blend with what is behind,
    // so nothing hidden is skipped. Where nothing uses the target's alpha, it is written too and the draw is opaque.
    if (pf_gpu_old & 1)
        return;
    m_alpha.clear();
    m_alphaCopies.clear();
    std::vector<const render::DrawCall*>& paired = m_maskPairs;     // masks read by a draw of the same surface
    paired.clear();
    const auto entry = [this](const render::TextureStorage* t) -> uint32_t
    {
        for (uint32_t i = 0; i < m_alpha.size(); ++i)
            if (m_alpha[i].texture == t)
                return i;
        m_alpha.push_back(TargetAlpha{ t, t && t->alphaUsed, false, false, false });
        return uint32_t(m_alpha.size() - 1);
    };
    // An alpha from before this frame, that may have been left undefined, and is used.
    const auto use = [this, &frame](uint32_t index, const render::DrawState& s, bool read)
    {
        TargetAlpha& a = m_alpha[index];
        static std::vector<uint32_t> s_reasons;
        const uint32_t why = s.fragmentProgram | uint32_t(s.srcBlend & 31) << 8 | uint32_t(s.dstBlend & 31) << 13 | uint32_t(s.colorMask & 15) << 18
                           | uint32_t(s.blendEnable != 0) << 22 | uint32_t(s.alphaTest != 0) << 23 | uint32_t(read) << 24
                           | (a.texture && a.texture->desc.width == 960 ? 1u << 25 : 0u);
        if (!a.used && a.texture && perf::enabled() && s_reasons.size() < 40
            && std::find(s_reasons.begin(), s_reasons.end(), why) == s_reasons.end() && (s_reasons.push_back(why), true))
            logInfo("gxm: frame %u uses the alpha of a %ux%u target: program %u, blend %u/%u/%u, mask %u, test %u, factor %u",
                    frame.index, a.texture->desc.width, a.texture->desc.height, s.fragmentProgram, s.blendEnable, s.srcBlend,
                    s.dstBlend, s.colorMask, s.alphaTest, s.factorOutput);
        a.used = true;
        // Written alone, the alpha matters from now on, not what it was.
        if (read && !a.late && !a.renewed && a.texture && a.texture->alphaOpen)
        {
            a.late = true;
            static uint32_t s_late = 0;
            if (++s_late <= 24)
                logInfo("gxm: frame %u reads the old alpha of a %ux%u target: programs %u %u, blend %u/%u/%u, mask %u, test %u, factor %u, kept %u",
                        frame.index, a.texture->desc.width, a.texture->desc.height, s.vertexProgram, s.fragmentProgram, s.blendEnable,
                        s.srcBlend, s.dstBlend, s.colorMask, s.alphaTest, s.factorOutput, a.texture->alphaUsed);
        }
    };
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& scene = frame.scenes[i];
        const uint32_t to = entry(scene.target.color);
        if (clearsAll(frame, scene))
            m_alpha[to].renewed = true;
        const render::DrawCall* mask = nullptr;     // writes the alpha alone; read yet by a draw of the same surface
        bool maskRead = false;
        for (uint32_t n = 0; n <= scene.drawCount && !(pf_gpu_old & 8); ++n)
        {
            const render::DrawCall* d = n < scene.drawCount ? &frame.draws[scene.firstDraw + n] : nullptr;
            if (d && !d->count)
                continue;
            const bool writes = d && d->state.colorMask == 8 && !d->state.blendEnable;
            const bool reads = d && d->state.blendEnable && (readsTargetAlpha(d->state.srcBlend) || readsTargetAlpha(d->state.dstBlend));
            if (reads && mask && !d->state.alphaTest && sameSurface(frame, *d, *mask))
            {
                if (!maskRead)
                    paired.push_back(mask);
                maskRead = true;
                if (d->state.colorMask & 8)
                    mask = nullptr;
                continue;
            }
            // A mask nothing reads does not count; a later frame that reads it is told by use().
            if (reads)
                use(to, d->state, true);
            mask = writes && !d->state.alphaTest && d->state.depthEnable && d->state.depthFunc == 4 ? d : nullptr;
            maskRead = false;
        }
        for (uint32_t n = 0; n < scene.drawCount; ++n)
        {
            const render::DrawCall& d = frame.draws[scene.firstDraw + n];
            const render::DrawState& s = d.state;
            if (!d.count)
                continue;
            // Written alone (the alpha mask materials, the depth blur): meant to be read.
            if ((pf_gpu_old & 8)
                && (s.colorMask == 8 || (s.blendEnable && (readsTargetAlpha(s.srcBlend) || readsTargetAlpha(s.dstBlend)))))
                use(to, s, true);
            for (const render::TextureStorage* t : s.textures)
            {
                if (!t || !t->desc.target)
                    continue;
                const uint32_t from = entry(t);
                if (colorUsesAlpha(frame, d)
                    || ((s.alphaTest || s.factorOutput || (s.blendEnable && (readsSourceAlpha(s.srcBlend) || readsSourceAlpha(s.dstBlend))))
                        && ((pf_gpu_old & 8) || alphaUsesTexel(frame, d))))
                    use(from, s, true);
                else if (s.colorMask & 8)
                {
                    m_alphaCopies.emplace_back(from, to);
                    if (!m_alpha[from].renewed && t->alphaOpen && scene.target.color)
                        m_alpha[to].copiesOld = true;
                }
            }
        }
    }
    for (bool again = true; again;)
    {
        again = false;
        for (const auto& c : m_alphaCopies)
            if (m_alpha[c.second].used && !m_alpha[c.first].used)
                again = m_alpha[c.first].used = true;
    }
    for (const TargetAlpha& a : m_alpha)
    {
        if (!a.texture)
            continue;
        if (a.used && (a.late || a.copiesOld))
        {
            if (++m_alphaLate <= 8 || m_alphaLate % 256 == 0)
                logError("gxm: frame %u uses an alpha left out in an earlier one (%u times)", frame.index, m_alphaLate);
            a.texture->alphaUsed = true;    // kept from now on
        }
        if (a.renewed || a.texture->alphaUsed)
            a.texture->alphaOpen = false;
    }
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& scene = frame.scenes[i];
        const bool open = !m_alpha[entry(scene.target.color)].used;
        for (uint32_t n = 0; n < scene.drawCount; ++n)
        {
            render::DrawState& s = frame.draws[scene.firstDraw + n].state;
            if (open && !(pf_gpu_old & 8) && s.colorMask == 8 && !s.blendEnable && !s.depthWrite
                && std::find(paired.begin(), paired.end(), &frame.draws[scene.firstDraw + n]) == paired.end())
            {
                frame.draws[scene.firstDraw + n].count = 0;
                ++m_lightDraws;
                continue;
            }
            // The depth blur writes how far each surface is into the alpha just after it: what the surface leaves there is
            // written over wherever it is seen.
            if (!open && !(pf_gpu_old & 8) && s.colorMask == 7 && !s.blendEnable && s.depthEnable && s.depthWrite && s.depthFunc == 4
                && frame.draws[scene.firstDraw + n].count)
            {
                const render::DrawCall& d = frame.draws[scene.firstDraw + n];
                for (uint32_t k = n + 1; k < scene.drawCount && k < n + 12; ++k)
                {
                    const render::DrawCall& e = frame.draws[scene.firstDraw + k];
                    if (!e.count)
                        continue;
                    if (e.state.blendEnable && (readsTargetAlpha(e.state.srcBlend) || readsTargetAlpha(e.state.dstBlend)))
                        break;
                    const bool same = sameSurface(frame, e, d);
                    if (same && e.state.colorMask == 8 && !e.state.blendEnable && !e.state.alphaTest)
                    {
                        s.colorMask = 0xf;
                        s.lightened = 1;
                        ++m_lightDraws;
                        break;
                    }
                    if (!same && (e.state.depthWrite || e.state.vertexProgram == render::VpClear))
                        break;
                }
            }
            if (s.blendEnable && s.srcBlend == 2 && s.dstBlend == 1)    // ONE, ZERO: no blend (water)
            {
                s.blendEnable = 0;
                s.lightened = 1;
                ++m_lightDraws;
            }
            if (!open || s.colorMask != 7)
                continue;
            s.colorMask = 0xf;
            s.lightened = 1;
            ++m_lightDraws;
            if (scene.target.color)
                scene.target.color->alphaOpen = true;
        }
    }
    if (perf::enabled() && ++m_lightFrames == 300)
    {
        logInfo("perf: distances for the blur per frame: %.1f draws, %.1f of them short", m_ramps / 300.0, m_rampsShort / 300.0);
        m_ramps = m_rampsShort = 0;
        logInfo("perf: lightened per frame: %.1f draws, %.2f depth clears, %.2f effects", m_lightDraws / 300.0,
                m_lightDepths / 300.0, m_lightEffects / 300.0);
        m_lightDraws = m_lightDepths = m_lightEffects = m_lightFrames = 0;
    }
}

void FrameRenderer::check(const render::Frame& frame, const SceGxmColorSurface* display, SceGxmSyncObject* displaySync,
                          bool stretchDirect)
{
    clockShots(frame, display, displaySync, stretchDirect);
    static const uint32_t every = uint32_t(Config::getInt("debug_gpu_check", 0));
    static const int fault = Config::getInt("debug_gpu_fault", 0);    // 1: a draw left out, 2: the old way against itself
    static uint32_t s_frames = 0, s_wrongFrames = 0, s_scenes = 0;
    static const uint32_t from = uint32_t(Config::getInt("debug_gpu_from", 1100));      // after the menu: the pauses hide its keys
    static const uint32_t until = uint32_t(Config::getInt("debug_gpu_until", 0));
    if (!every || (until && frame.index > until) || frame.index < from || frame.index % every || !frame.sceneCount || frame.width != 960 || frame.height != 544)
        return;
    const int kind = Config::getInt("debug_gpu_smoke", 0);
    // 7: the depth blur laid on the picture itself, recorded both ways (essai.txt, "flous"): the one left out for each.
    const auto depthBlur = [&frame](uint32_t i, bool half) -> render::DrawCall*
    {
        const render::Scene& s = frame.scenes[i];
        render::DrawCall* d = &frame.draws[s.firstDraw];
        const render::TextureStorage* t = s.drawCount == 1 && s.target.color && d->state.textures[0] == s.target.color
                                              ? d->state.textures[1] : nullptr;
        return t && t->desc.width == (half ? 480 : 960) ? d : nullptr;
    };
    bool blurred = false;
    for (uint32_t i = 0; i < frame.sceneCount && kind == 7; ++i)
        blurred = blurred || depthBlur(i, true);
    bool sun = false;
    SunTaken points = {};
    uint32_t sunAt = 0;
    for (uint32_t i = 0; i < frame.sceneCount && kind >= 10 && kind <= 12; ++i)
        if (!sun && takeSun(frame, frame.scenes[i], &points))
            sun = true, sunAt = i;
    if (kind && !(kind >= 16 ? m_sheetOn : kind == 15 ? m_smokeNextOn : kind == 14 ? m_ramps != 0 : kind == 13 ? m_sheetOn : kind >= 10 ? sun : kind == 9 ? true : kind == 8 ? m_smokeNear : kind == 7 ? blurred : kind == 6 ? m_smokeNextOn : kind == 5 ? !m_foldedNow.empty() : kind == 4 ? m_lightOn : m_smokeOn))           // only where there is some
        return;
    struct Picture { const uint8_t* data; uint32_t width, height, stride; bool display; };
    std::vector<Picture> pictures;
    pictures.push_back(Picture{ static_cast<const uint8_t*>(sceGxmColorSurfaceGetData(display)), 960, 544,
                                sceGxmColorSurfaceGetStrideInPixels(display) * 4, true });
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const Texture* t = static_cast<const Texture*>(frame.scenes[i].target.color);
        if (!t || t->desc.cube)
            continue;
        const uint8_t* data = static_cast<const uint8_t*>(t->data);
        bool known = false;
        for (const Picture& p : pictures)
            known = known || p.data == data;
        if (!known)
            pictures.push_back(Picture{ data, t->desc.width, t->desc.height, alignUp(uint32_t(t->desc.width), 8u) * 4, false });
    }
    const std::vector<render::DrawCall> draws(frame.draws, frame.draws + frame.drawCount);
    const std::vector<render::Scene> scenes(frame.scenes, frame.scenes + frame.sceneCount);
    const auto restore = [&]
    {
        memcpy(static_cast<void*>(frame.draws), draws.data(), draws.size() * sizeof(render::DrawCall));
        memcpy(static_cast<void*>(frame.scenes), scenes.data(), scenes.size() * sizeof(render::Scene));
    };
    std::vector<std::vector<uint8_t>> before(pictures.size()), again(pictures.size());
    const int old = pf_gpu_old;
    m_checking = true;
    // Twice as asked first: a picture that changes on its own (it reads what the frame before left) is not compared.
    std::vector<bool> steady(pictures.size(), true);
    // debug_gpu_truth: against the game's own order; then "tri" is the order of alpha-tested draws alone, as before.
    // 2: "tri" is the new way with the alpha-tested draws left among the opaque ones.
    static const int truth = Config::getInt("debug_gpu_truth", 0);
    static uint32_t s_sorted = 0;
    for (int pass = 0; pass < (truth ? 4 : 3); ++pass)
    {
        const bool sorted = truth && pass == 2;
        pf_gpu_old = pass < 2 ? (truth ? 63 : 31) | 131072 | 524288 | 1048576 : sorted ? (truth == 2 ? 64 : 31) : fault == 2 ? 31 : 0;
        // debug_gpu_smoke: smoke at half size against full size, and both pictures in files; without it, always full size.
        static const int smoke = Config::getInt("debug_gpu_smoke", 0);
        // 3: the short programs of the smoke against the long ones, at the size it has. 4: the light alone (findLight). 5: the copies alone (foldCopies). 6: the second run of smoke. 8: the smoke the view is in. 9: the veils (layerScene). 13: the sheets of mist. 14: the distances for the blur.
        m_sheetsOff = smoke == 13 && pass < 2;
        m_rampsOff = smoke == 14 && pass < 2;
        // 15: full size against now, and a third picture (_0): the second run laid plainly.
        m_nextPlain = smoke == 15 && !pass;
        // 16: full size (_0), then twice as now (_1, with the depths it read, _2).
        pf_gpu_old = smoke ? (pass < 2 || fault == 2 ? (smoke >= 16 ? (pass ? 0 : 256) : smoke == 15 ? (pass ? 256 : 0) : smoke == 13 || smoke == 14 ? 0 : smoke == 3 ? 8192 : smoke == 4 ? 2097152 : smoke == 5 ? 1048576 : smoke >= 10 ? 67108864 : smoke == 9 ? 33554432 : smoke == 8 ? 16777216 : smoke == 6 ? 4194304 : smoke == 7 ? 0 : 256) : 0) : pf_gpu_old | 256;
        for (uint32_t i = 0; i < frame.sceneCount && smoke == 7; ++i)
            if (render::DrawCall* d = depthBlur(i, pass < 2))
                d->count = 0;
        // 12: the answers: the game's own way, the copies as they were, the points read once the picture is whole.
        if (kind == 12)
            pf_gpu_old = !pass ? 67108864 | 1 | 8 : pass == 1 ? 67108864 : 0;
        // 11: how far everything is when the points are asked for, against the end: nothing of the picture after them.
        for (uint32_t i = 0, past = 0; i < frame.sceneCount && (kind == 11 || kind == 12) && pass < 2; ++i)
        {
            past = past || frame.scenes[i].target.color == points.to;
            for (uint32_t n = 0; n < frame.scenes[i].drawCount && past && frame.scenes[i].target.depth
                                 && frame.scenes[i].target.color == frame.draws[scenes[sunAt].firstDraw].state.textures[0]; ++n)
                frame.draws[frame.scenes[i].firstDraw + n].count = 0;
        }
        if (pass == 2 && fault == 1)
        {   // the largest of the fullest scene: one from the middle was seen or not, as the view had it
            const render::Scene* full = &scenes[0];
            for (uint32_t k = 1; k < frame.sceneCount; ++k)
                if (scenes[k].drawCount > full->drawCount)
                    full = &scenes[k];
            render::DrawCall* most = &frame.draws[full->firstDraw];
            for (uint32_t k = 1; k < full->drawCount; ++k)
                if (frame.draws[full->firstDraw + k].count > most->count)
                    most = &frame.draws[full->firstDraw + k];
            most->count = 0;
        }
        drawFrame(frame, display, displaySync, stretchDirect);
        waitRecorders();
        sceGxmFinish(m_context);
        if (sun && kind == 12)
        {
            static uint8_t s_far[3][SunPoints];
            static uint32_t s_points = 0, s_hides = 0, s_game = 0, s_before = 0, s_least = 0;
            const Texture* picture = static_cast<const Texture*>(draws[scenes[sunAt].firstDraw].state.textures[0]);
            const uint8_t* shot = static_cast<const uint8_t*>(m_sunMerged ? sceGxmColorSurfaceGetData(display) : picture->data);
            const uint32_t stride = (m_sunMerged ? sceGxmColorSurfaceGetStrideInPixels(display) : alignUp(uint32_t(picture->desc.width), 8u)) * 4;
            for (uint32_t n = 0; n < points.count; ++n)
                s_far[pass][n] = shot[points.y[n] * stride + points.x[n] * 4 + 3];
            char line[160];
            int to = 0;
            for (uint32_t n = 0; n < points.count && pass == 2; ++n)
            {
                const bool game = s_far[0][n] > VIT_gi_SunThreshold, was = s_far[1][n] > VIT_gi_SunThreshold, now = s_far[2][n] > VIT_gi_SunThreshold;
                ++s_points;
                s_hides += now;
                s_game += now != game;
                s_before += now != was;
                s_least += s_far[2][n] != s_far[1][n];
                to += snprintf(line + to, sizeof(line) - to, " %u/%u/%u", s_far[0][n], s_far[1][n], s_far[2][n]);
            }
            if (pass == 2)
                logInfo("REPONSE: image %u, %s, seuil %d, jeu/avant/maintenant%s ; en tout %u points, %u caches, %u autres que le jeu, %u autres qu'avant (%u distances)",
                        frame.index, m_sunMerged ? "lue a l'ecran" : m_sunScenes.empty() ? "coupee" : "apres l'image", VIT_gi_SunThreshold, line, s_points, s_hides, s_game, s_before, s_least);
        }
        else if (sun)
        {   // the answer the sun gets, and how far everything is, either way
            const Texture* t = static_cast<const Texture*>(points.to);
            const Texture* picture = nullptr;
            for (uint32_t i = 0; i < frame.sceneCount; ++i)
                if (frame.scenes[i].target.color == points.to)
                    picture = static_cast<const Texture*>(scenes[i].drawCount ? draws[scenes[i].firstDraw].state.textures[0] : nullptr);
            const uint8_t* shot = static_cast<const uint8_t*>(m_sunMerged ? sceGxmColorSurfaceGetData(display) : picture->data);
            const uint32_t stride = (m_sunMerged ? sceGxmColorSurfaceGetStrideInPixels(display) : alignUp(uint32_t(picture->desc.width), 8u)) * 4;
            char line[80];
            int to = 0;
            for (uint32_t n = 0; n < points.count; ++n)
                to += snprintf(line + to, sizeof(line) - to, " %u", m_sunMerged ? shot[points.y[n] * stride + points.x[n] * 4 + 3]
                                                                                : static_cast<const uint8_t*>(t->data)[points.at[n] * 4 + 3]);
            char where[200];
            to = 0;
            for (uint32_t n = 0; n < points.count; ++n)
                to += snprintf(where + to, sizeof(where) - to, " %u,%u>%u=%u", points.x[n], points.y[n], points.at[n],
                               shot[points.y[n] * stride + points.x[n] * 4 + 3]);
            if (!pass)
                logInfo("SOLEIL: image %u, points%s ; memoire %08x %08x %08x", frame.index, where, reinterpret_cast<const uint32_t*>(t->data)[0],
                        reinterpret_cast<const uint32_t*>(t->data)[1], reinterpret_cast<const uint32_t*>(t->data)[8]);
            static std::vector<uint8_t> s_far;
            s_far.resize(960 * 544);
            uint32_t apart = 0, most = 0, filled = 0, later = 0, hides = 0, turned = 0;
            for (uint32_t y = 0; y < 544; ++y)
                for (uint32_t x = 0; x < 960; ++x)
                {
                    const uint8_t a = shot[y * stride + x * 4 + 3];
                    uint8_t& b = s_far[y * 960 + x];
                    if (!pass)
                        b = a;
                    apart += a != b;
                    most = std::max(most, uint32_t(std::abs(int(a) - int(b))));
                    filled += a != 0;
                    hides += int(a) > VIT_gi_SunThreshold;
                    turned += y < 543 && (int(a) > VIT_gi_SunThreshold) != (int(b) > VIT_gi_SunThreshold);
                }
            // Draws that change it on the picture after the points: they would be seen now, not before.
            bool past = false;
            for (const render::Scene& q : scenes)
            {
                past = past || q.target.color == points.to;
                for (uint32_t n = 0; n < q.drawCount && past && q.target.color == picture; ++n)
                    later += frame.draws[q.firstDraw + n].count && (frame.draws[q.firstDraw + n].state.colorMask & 8);
            }
            logInfo("SOLEIL: image %u, passe %d, %s :%s ; distances : %u remplies, %u differentes, ecart %u ; seuil %d : %u cachent, %u changent d'avis ; %u dessins",
                    frame.index, pass, m_sunMerged ? "lu a l'ecran" : !m_sunScenes.empty() ? "apres l'image" : "au milieu", line, filled, apart, most,
                    VIT_gi_SunThreshold, hides, turned, later);
        }
        restore();
        uint32_t wrongPictures = 0;
        for (size_t p = 0; p < pictures.size(); ++p)
        {
            const Picture& q = pictures[p];
            if (pass >= 2 && m_unwrittenNow && q.data == static_cast<const Texture*>(m_unwrittenNow)->data)
                continue;
            bool folded = false;
            for (const render::TextureStorage* t : m_foldedNow)
                folded = folded || q.data == static_cast<const Texture*>(t)->data;
            if (pass >= 2 && folded)
                continue;
            std::vector<uint8_t> now(q.stride * q.height);
            memcpy(now.data(), q.data, now.size());
            if (!pass)
            {
                if (q.display && kind >= 15)
                {
                    char path[64];
                    snprintf(path, sizeof(path), "ux0:data/bgevita/user/fumee_%u_0.bin", frame.index);
                    if (FILE* f = fopen(path, "wb"))
                    {
                        fwrite(now.data(), 1, now.size(), f);
                        fclose(f);
                    }
                }
                before[p].swap(now);
                continue;
            }
            uint32_t wrong = 0, most = 0, lit = 0;
            uint32_t steps[5] = {};
            if (q.display && Config::getInt("debug_gpu_pictures", Config::getInt("debug_gpu_smoke", 0)) && (pass == 1 || pass == (truth ? 3 : 2)))
            {
                char path[64];
                snprintf(path, sizeof(path), "ux0:data/bgevita/user/fumee_%u_%d.bin", frame.index, pass);
                if (FILE* f = fopen(path, "wb"))
                {
                    fwrite(now.data(), 1, now.size(), f);
                    if (kind >= 16 && pass == 1 && m_laidDepths[1])
                    {
                        fwrite(m_laidDepths[0], 1, 480 * 288 * 4, f);
                        fwrite(m_laidDepths[1], 1, 960 * 544 * 4, f);
                        fwrite(m_laidColour, 1, 480 * 272 * 4, f);
                    }
                    if (kind < 16 && pass == 2 && m_smoke)
                    {
                        fwrite(m_smoke->color->data, 1, m_smoke->color->bytes, f);
                        for (size_t k = 1; k < pictures.size(); ++k)
                            if (pictures[k].width == 960 && pictures[k].height == 544)
                                fwrite(pictures[k].data, 1, pictures[k].stride * 544, f);
                    }
                    fclose(f);
                }
            }
            for (uint32_t y = 0; y < q.height; ++y)
                for (uint32_t x = 0; x < q.width; ++x)
                {
                    const uint8_t* a = &before[p][y * q.stride + x * 4];
                    const uint8_t* b = &now[y * q.stride + x * 4];
                    uint32_t far = 0;
                    for (int c = 0; c < 3; ++c)
                        far = std::max(far, uint32_t(std::abs(int(a[c]) - int(b[c]))));
                    if (far && pass >= 2)
                    {
                        const uint8_t* e = &again[p][y * q.stride + x * 4];
                        uint32_t other = 0;
                        for (int c = 0; c < 3; ++c)
                            other = std::max(other, uint32_t(std::abs(int(e[c]) - int(b[c]))));
                        far = std::min(far, other);
                    }
                    wrong += far != 0;
                    ++steps[far > 16 ? 4 : far > 8 ? 3 : far > 4 ? 2 : far > 2 ? 1 : 0];
                    lit += (a[0] | a[1] | a[2]) != 0;
                    most = std::max(most, far);
                }
            if (pass == 1)
            {
                steady[p] = wrong == 0;
                if (wrong)
                    logInfo("PUCE: image %u, %s %ux%u change d'elle-meme (%u pixels)", frame.index,
                            q.display ? "ecran" : "cible", q.width, q.height, wrong);
                again[p].swap(now);
                continue;
            }
            // The back buffer texture is not drawn when the display is (fusePasses), in either way.
            logInfo("PUCE%s: image %u, %s %ux%u, %u pixels non noirs, %u differents, ecart %u%s", sorted ? " tri" : "", frame.index,
                    q.display ? "ecran" : "cible", q.width, q.height, lit, wrong, most, steady[p] ? "" : " (instable)");
            if (q.display && Config::getInt("debug_gpu_smoke", 0))
                logInfo("PUCE FUMEE: image %u, %.0f ecrans, ecart <=2 : %u, <=4 : %u, <=8 : %u, <=16 : %u, plus : %u", frame.index,
                        m_smokeScreens, steps[0], steps[1], steps[2], steps[3], steps[4]);
            wrongPictures += most > 1;
        }
        if (sorted)
            s_sorted += wrongPictures != 0;
        else if (pass >= 2)
        {
            ++s_frames;
            s_scenes += frame.sceneCount;
            s_wrongFrames += wrongPictures != 0;
            logInfo("PUCE: %u images comparees, %u passes, %u images FAUSSES (tri seul %u)", s_frames, s_scenes, s_wrongFrames, s_sorted);
        }
    }
    m_checking = false;
    pf_gpu_old = old;
}

void FrameRenderer::fusePasses(const render::Frame& frame, bool direct)
{
    m_toDisplay = nullptr;
    if (!pf_fuse_passes || frame.sceneCount < 2)
        return;
    // The last scene only copies the back buffer (a texture) to the display, pixel for pixel, and the back buffer
    // starts the frame with a whole clear: its scenes draw to the display and the copy goes. Its texture then keeps an
    // older picture, which no later frame may read (Present leaves a back buffer undefined, D3DSWAPEFFECT_DISCARD).
    const uint32_t last = frame.sceneCount - 1;
    const render::Scene& copy = frame.scenes[last];
    const render::DrawCall* d = copy.drawCount == 1 ? &frame.draws[copy.firstDraw] : nullptr;
    const render::TextureStorage* back = d ? d->state.textures[0] : nullptr;
    const float* v = d ? static_cast<const float*>(d->vertices) : nullptr;
    if (direct && !copy.target.color && d && back && d->state.vertexProgram == render::VpCScreen && !d->state.blendEnable
        && !d->state.alphaTest && d->count == 4 && back->desc.target && !back->desc.cube
        && back->desc.width == copy.width && back->desc.height == copy.height
        && wholeTarget(v, 5, copy.width, copy.height) && v[3] == 0.0f && v[4] == 0.0f && v[13] == 1.0f && v[14] == 1.0f)
    {
        uint32_t first = last;
        bool read = false, drawn = false;       // a frame of clears alone keeps its copy: the next may show it again
        for (uint32_t i = last; i-- > 0;)
        {
            const render::Scene& s = frame.scenes[i];
            if (s.target.color == back)
                first = i;
            for (uint32_t n = 0; n < s.drawCount && s.target.color == back && !drawn; ++n)
                drawn = frame.draws[s.firstDraw + n].state.vertexProgram != render::VpClear;
            read = read || samples(frame, frame.scenes[i], back);
        }
        if (first < last && drawn && !read && clearsAll(frame, frame.scenes[first]))
        {
            m_toDisplay = back;
            m_plan[last].skipped = true;
            m_plan[last].depthUsed = false;
            if (!m_fused++)
                logInfo("gxm: the back buffer is drawn straight to the display (frame %u)", frame.index);
        }
    }
    if (m_toDisplay)
        m_stale = m_toDisplay;
    for (uint32_t i = 0; m_stale && !m_toDisplay && i < frame.sceneCount; ++i)
    {
        const bool target = frame.scenes[i].target.color == m_stale;
        if (samples(frame, frame.scenes[i], m_stale) || (target && !clearsAll(frame, frame.scenes[i])))
        {
            if (++m_staleReads <= 8 || m_staleReads % 256 == 0)
                logError("gxm: frame %u reads a back buffer that went to the display (%u times)", frame.index, m_staleReads);
            break;
        }
        if (target)
            m_stale = nullptr;
    }
    // A scene without depth right before another on the same target: its draws start that one, which saves a load and
    // a store of the whole picture.
    for (uint32_t i = 0; i < last; ++i)
    {
        if (m_plan[i].skipped || m_plan[i].depthUsed || !frame.scenes[i].target.color)
            continue;
        uint32_t next = i + 1;
        while (next < last && m_plan[next].skipped)
            ++next;
        const render::Scene& a = frame.scenes[i];
        const render::Scene& b = frame.scenes[next];
        if (m_plan[next].skipped || b.target.color != a.target.color || b.target.face != a.target.face)
            continue;
        m_plan[i].skipped = true;
        m_plan[i].carriedTo = next;
    }
    for (uint32_t i = frame.sceneCount; i-- > 0;)
        if (m_plan[i].skipped && m_plan[m_plan[i].carriedTo].skipped && m_plan[i].carriedTo != i)
            m_plan[i].carriedTo = m_plan[m_plan[i].carriedTo].carriedTo;
}

namespace
{

// What a whole-screen draw makes of each texel t: min(1, t * scale) + add, the same for every pixel.
struct Effect { float scale[3], add[3]; };


float unit(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }

bool readEffect(const render::Frame& frame, const render::DrawCall& d, Effect* out)
{
    const render::DrawState& s = d.state;
    if (d.vertexConstants == render::NoConstants || d.fragmentConstants == render::NoConstants)
        return false;
    const render::FixedVertexConstants& v = *reinterpret_cast<const render::FixedVertexConstants*>(frame.constants + d.vertexConstants);
    const render::FixedMultiFragmentConstants& m = *reinterpret_cast<const render::FixedMultiFragmentConstants*>(frame.constants + d.fragmentConstants);
    const render::VertexLayout& l = render::layout(s.layout);
    const render::VertexElement* e = element(l, render::UsageColor);
    float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    if (e && e->type == render::TypeColor)
    {
        const uint8_t* q = static_cast<const uint8_t*>(d.vertices) + e->offset;
        for (int k = 1; k < 4; ++k)
            if (memcmp(q, q + k * l.stride, 4) != 0)
                return false;
        color[0] = q[2] / 255.0f, color[1] = q[1] / 255.0f, color[2] = q[0] / 255.0f, color[3] = q[3] / 255.0f;
    }
    for (int k = 0; k < 4; ++k)
        color[k] = (1.0f + (color[k] - 1.0f) * v.diffuseMask[k]) * (1.0f + (v.factor[k] - 1.0f) * v.factorMask[k]);
    const bool blend = s.fragmentProgram == render::FpFixedBlend, multi = s.fragmentProgram == render::FpFixedMultiOne;
    for (int k = 0; k < 3; ++k)
    {
        const auto value = [&](float t)
        {
            float c = blend ? color[k] + (t - color[k]) * color[3]
                            : t * (color[k] * m.textureMask[k] * m.scale[k] + m.addMask[k]) + color[k] * (1.0f - m.textureMask[k]) * m.scale[k];
            c = unit(c);
            if (!multi)
                return c;
            c = unit(c * m.keep[0] + t * m.add[0] + m.biasColor[k] * m.bias[0]);
            return unit(c * m.keep[1] + m.biasColor[k] * m.bias[1]);
        };
        // The slope between two values that are not cut.
        int first = -1, last = -1;
        for (int t = 0; t < 256; ++t)
        {
            const float y = value(t / 255.0f);
            if (y > 0.0f && y < 1.0f)
                first = first < 0 ? t : first, last = t;
        }
        if (first < 0 || last - first < 32)
            return false;
        const float a = value(first / 255.0f), b = value(last / 255.0f);
        float scale = (b - a) * 255.0f / float(last - first);
        // With a cut before the last subtraction the last value may lie on the flat part.
        const int middle = first + (last - first) / 2;
        const float half = (value(middle / 255.0f) - a) * 255.0f / float(middle - first);
        if (half > scale + 1e-4f)
            scale = half;
        if (std::fabs(scale - 1.0f) < 1e-4f)
            scale = 1.0f;
        const float add = a - scale * float(first) / 255.0f;
        if (scale < 0.0f || scale > 2.0f || std::fabs(add) > 1.0f)
            return false;
        for (int t = 0; t < 256; ++t)
            if (std::fabs(unit(unit(t / 255.0f * scale) + add) - value(t / 255.0f)) > 0.6f / 255.0f)
                return false;
        out->scale[k] = scale;
        out->add[k] = std::fabs(add) < 1e-4f ? 0.0f : add;
    }
    return true;
}

}

// A whole-screen effect drawn alone into a texture that is only copied, texel for texel, by one later draw: the effect is
// drawn where the copy goes, and the texture is not written. A copy that scales or adds becomes blended quads after it. The
// last copies first: what they fold is then copied in turn.
void FrameRenderer::foldCopies(const render::Frame& frame)
{
    static const bool on = Config::getInt("merge_effects", 1) != 0;
    m_foldedNow.clear();
    if (!m_checking)
        for (size_t k = m_folded.size(); k--;)
        {
            bool done = false;
            for (uint32_t i = 0; i < frame.sceneCount && !done; ++i)
            {
                const bool target = frame.scenes[i].target.color == m_folded[k];
                if (samples(frame, frame.scenes[i], m_folded[k]) && !m_foldOff)
                {
                    logError("gxm: frame %u reads a copy that was not written: copies are no longer folded", frame.index);
                    m_foldOff = true;
                }
                done = target || m_foldOff;
            }
            if (done)
                m_folded.erase(m_folded.begin() + k);
        }
    if (!on || m_foldOff || (pf_gpu_old & (8 | 1048576)))
        return;
    const auto plain = [](const render::DrawCall& d)
    {
        const render::DrawState& s = d.state;
        return (s.vertexProgram == render::VpFixedMulti || s.vertexProgram == render::VpFixedScreen) && !s.blendEnable && !s.alphaTest
            && !s.depthEnable && (s.colorMask & 7) == 7;
    };
    // A quad over a whole target, for the copies that change what they copy.
    render::DrawCall quad = {};
    bool whole = false;
    for (uint32_t i = 0; i < frame.sceneCount && !whole; ++i)
        if (clearsAll(frame, frame.scenes[i]) && frame.scenes[i].width == 960 && frame.scenes[i].height == 544)
            quad = frame.draws[frame.scenes[i].firstDraw], whole = true;
    std::vector<uint32_t> rooms;
    for (uint32_t w = frame.sceneCount ? frame.sceneCount - 1 : 0; w-- > 0;)
    {
        const render::Scene& from = frame.scenes[w];
        const render::TextureStorage* t = from.target.color;
        if (m_plan[w].skipped || m_plan[w].depthUsed || !t || t == m_toDisplay || t->desc.cube || t->desc.width != from.width
            || t->desc.height != from.height || static_cast<const Texture*>(t)->drawnWidth || (m_picture && !m_perPicture[w] && !m_twice[w]))
            continue;
        // The effect: the one draw that is not a clear, after them.
        render::DrawCall* effect = nullptr;
        bool good = true;
        for (uint32_t i = 0; i <= w && good; ++i)
            for (uint32_t n = 0; n < frame.scenes[i].drawCount && good && (i == w || (m_plan[i].skipped && m_plan[i].carriedTo == w)); ++n)
            {
                render::DrawCall& d = frame.draws[frame.scenes[i].firstDraw + n];
                if (!d.count)
                    continue;
                good = !effect && (d.state.vertexProgram == render::VpClear || (plain(d) && covers(d, from.width, from.height)));
                if (d.state.vertexProgram != render::VpClear)
                    effect = &d;
            }
        static const bool told = Config::getInt("debug_fold", 0) != 0;
        const auto tell = [&](int why, const render::DrawCall* d)
        {
            static uint32_t s_told[10] = {};
            if (!told || s_told[why]++ % 200)
                return;
            const render::DrawState& s = d->state;
            const float* v = static_cast<const float*>(d->vertices);
            logInfo("PLI: image %u scene %u non %d : v%u f%u b%u a%u z%u m%x n%u t%d%d", frame.index, w, why, s.vertexProgram, s.fragmentProgram, s.blendEnable,
                    s.alphaTest, s.depthEnable, s.colorMask, d->count, s.textures[0] ? int(s.textures[0]->desc.width) : 0, s.textures[1] != nullptr);
            const uint32_t stride = render::layout(s.layout).stride / 4;
            for (int k = 0; k < 4 && d->count == 4; ++k)
                logInfo("PLI:   %.3f %.3f %.3f %.3f | %08x | %.5f %.5f %.5f %.5f", v[k * stride], v[k * stride + 1], v[k * stride + 2], v[k * stride + 3],
                        reinterpret_cast<const uint32_t*>(v)[k * stride + 4], v[k * stride + 5], v[k * stride + 6], stride > 7 ? v[k * stride + 7] : 0.0f,
                        stride > 8 ? v[k * stride + 8] : 0.0f);
        };
        if (!good || !effect)
        {
            for (uint32_t n = 0; n < from.drawCount && from.drawCount < 4; ++n)
                if (frame.draws[from.firstDraw + n].count)
                    tell(1 + int(n), &frame.draws[from.firstDraw + n]);
            continue;
        }
        // The copy: the one draw of the frame that reads the texture.
        render::DrawCall* copy = nullptr;
        uint32_t at = 0;
        for (uint32_t i = 0; i < frame.sceneCount && good; ++i)
        {
            if (i != w && !m_plan[i].skipped && frame.scenes[i].target.color == t)
                good = false;
            for (uint32_t n = 0; n < frame.scenes[i].drawCount && good; ++n)
            {
                render::DrawCall& d = frame.draws[frame.scenes[i].firstDraw + n];
                bool reads = false;
                for (const render::TextureStorage* q : d.state.textures)
                    reads = reads || q == t;
                if (!reads || !d.count)
                    continue;
                good = !copy && i > w;
                copy = &d;
                at = i;
            }
        }
        if (!good || !copy)
            continue;
        const uint32_t to = m_plan[at].skipped ? m_plan[at].carriedTo : at;
        const render::Scene& into = frame.scenes[to];
        Effect f;
        if (into.width != from.width || into.height != from.height || into.target.color == t || !plain(*copy) || !wholeScreen(*copy, into.width, into.height)
            || copy->state.textures[0] != t || copy->state.textures[1]
            || (copy->state.fragmentProgram != render::FpFixedTexture && copy->state.fragmentProgram != render::FpFixedMultiOne
                && copy->state.fragmentProgram != render::FpFixedBlend)
            || !readEffect(frame, *copy, &f))
        {
            tell(6, copy);
            continue;
        }
        int why = 7;
        // What the copy changes, as mergeEffect does it; 128/255 doubled is the game's "unchanged": one step more in the brightest.
        bool scales = false, sums = false, shrinks = true, plus = false, minus = false;
        for (int k = 0; k < 3; ++k)
        {
            scales = scales || std::fabs(f.scale[k] - 1.0f) >= 0.005f;
            sums = sums || std::fabs(f.add[k]) >= 0.002f;
            shrinks = shrinks && f.scale[k] <= 1.0f;
            plus = plus || f.add[k] > 0.0f;
            minus = minus || f.add[k] < 0.0f;
        }
        for (int k = 0; k < 3; ++k)
            good = good && (!scales || shrinks || f.scale[k] >= 1.0f);
        good = good && !(sums && plus && minus);
        // One quad does both where all channels are scaled alike: it adds its colour and keeps its alpha of what is there.
        const bool both = scales && sums && shrinks && plus && f.scale[0] == f.scale[1] && f.scale[0] == f.scale[2];
        const size_t quads = both ? 1 : size_t(scales) + size_t(sums);
        // The effect stays where it is, before all of the scene it is carried to: what comes there before the copy is colour
        // clears, which it covers. The quads take their places and the copy's.
        std::vector<render::DrawCall*> places;
        for (uint32_t i = 0; i <= at && good; ++i)
        {
            if ((m_plan[i].skipped ? m_plan[i].carriedTo : i) != to)
                continue;
            for (uint32_t n = 0; n < frame.scenes[i].drawCount && good; ++n)
            {
                render::DrawCall& d = frame.draws[frame.scenes[i].firstDraw + n];
                if (&d == copy)
                    break;
                if (!d.count)
                    continue;
                good = d.state.vertexProgram == render::VpClear && (!d.state.colorMask || !d.state.depthEnable);
                if (good && d.state.colorMask)
                    places.push_back(&d);
            }
        }
        places.push_back(copy);
        const size_t taken = size_t(std::count(rooms.begin(), rooms.end(), copy->vertexConstants));
        good = good && quads <= places.size() && (!quads || (whole && taken + quads <= 2));
        if (told && frame.index % 100 == 0)
            logInfo("PLI: image %u scene %u vers %u : fois %.4f %.4f %.4f plus %.4f %.4f %.4f, places %u, %s", frame.index, w, to, f.scale[0],
                    f.scale[1], f.scale[2], f.add[0], f.add[1], f.add[2], unsigned(places.size()), good ? "oui" : "non");
        // The alpha is another one: nobody may look at it.
        if (good && (copy->state.colorMask & 8) && !copy->state.lightened)
        {
            why = 8;
            good = (!into.target.color || into.target.color == m_toDisplay);
            for (uint32_t i = 0; i < frame.sceneCount && good; ++i)
                for (uint32_t n = 0; n < frame.scenes[i].drawCount && good && frame.scenes[i].target.color == into.target.color; ++n)
                {
                    const render::DrawCall& d = frame.draws[frame.scenes[i].firstDraw + n];
                    good = !d.count || !d.state.blendEnable || (!readsTargetAlpha(d.state.srcBlend) && !readsTargetAlpha(d.state.dstBlend));
                }
        }
        // What the effect reads is still there at the copy, and is not what the copy draws to.
        if (good)
            why = 9;
        for (const render::TextureStorage* q : effect->state.textures)
            for (uint32_t i = w; i <= to && good && q; ++i)
                good = m_plan[i].skipped || frame.scenes[i].target.color != q;
        if (!good)
        {
            tell(why, copy);
            continue;
        }
        const uint16_t viewport = copy->viewport;
        effect->viewport = viewport;
        effect->state.colorMask = copy->state.colorMask;
        effect->state.lightened = copy->state.lightened;
        // The matrix of a draw in screen coordinates is not read: room for the colours of two quads.
        const uint32_t constants = copy->vertexConstants;
        const uint32_t room = uint32_t(reinterpret_cast<render::FixedVertexConstants*>(frame.constants + constants)->worldView - frame.constants);
        for (render::DrawCall* d : places)
            d->count = 0;
        for (size_t k = 0; k < quads; ++k)
        {
            const bool scale = scales && !k;
            const uint32_t colour = room + uint32_t(taken + k) * 8;
            render::DrawCall& d = *places[places.size() - quads + k];
            d = quad;
            d.viewport = viewport;
            float* q = frame.constants + colour;
            memset(q, 0, 16);
            for (int c = 0; c < 3; ++c)
                q[4 + c] = both || !scale ? std::fabs(f.add[c]) : shrinks ? f.scale[c] : f.scale[c] - 1.0f;
            q[7] = both ? f.scale[0] : 1.0f;
            d.fragmentConstants = colour;
            d.state.colorMask = 7;
            d.state.depthEnable = d.state.depthWrite = 0;
            d.state.blendEnable = 1;
            d.state.srcBlend = both ? 2 : !scale ? (plus ? 2 : 2 | 0x80) : shrinks ? 1 : 9;     // ONE ; ZERO or DESTCOLOR
            d.state.dstBlend = both ? 5 : scale && shrinks ? 3 : 2;                             // SRCALPHA ; SRCCOLOR ; ONE
            rooms.push_back(constants);
        }
        for (uint32_t i = 0; i <= w; ++i)
            if (i == w || (m_plan[i].skipped && m_plan[i].carriedTo == w))
            {
                for (uint32_t n = 0; n < frame.scenes[i].drawCount; ++n)
                    if (&frame.draws[frame.scenes[i].firstDraw + n] != effect)
                        frame.draws[frame.scenes[i].firstDraw + n].count = 0;
                m_plan[i].skipped = true;
                m_plan[i].carriedTo = to;
            }
        m_foldedNow.push_back(t);
        if (!m_checking && std::find(m_folded.begin(), m_folded.end(), t) == m_folded.end())
            m_folded.push_back(t);
        static uint32_t s_folds = 0;
        if (!s_folds++)
            logInfo("gxm: a copy of the whole screen saved (frame %u, scene %u into %u)", frame.index, w, to);
    }
}

// The game draws its picture into a texture and copies it to the back buffer through a last effect (contrast, brightness
// or none), then draws the interface on it. The copy stores and reads the whole picture again; here the effect is made on
// the picture itself by one or two blended quads and everything is one scene.
void FrameRenderer::mergeEffect(const render::Frame& frame)
{
    static const bool on = Config::getInt("merge_effects", 1) != 0;
    m_unwrittenNow = nullptr;
    if (m_unwritten && !m_checking)
        for (uint32_t i = 0; i < frame.sceneCount && m_unwritten; ++i)
        {
            const bool target = frame.scenes[i].target.color == m_unwritten;
            if (samples(frame, frame.scenes[i], m_unwritten) || (target && !clearsAll(frame, frame.scenes[i])))
            {
                logError("gxm: frame %u reads a picture that was not written: effects are no longer merged", frame.index);
                m_mergeOff = true;
                m_unwritten = nullptr;
            }
            else if (target)
                m_unwritten = nullptr;
        }
    if (!on || m_mergeOff || (pf_gpu_old & 8) || frame.sceneCount < 2)
        return;
    static uint32_t s_refused[16] = {};
    const auto refuse = [&frame, this](uint32_t why)
    {
        if (++s_refused[why & 15] == 1 || s_refused[why & 15] % 1024 == 0)
        {
            logInfo("gxm: last effect not merged, reason %u (frame %u, %u times)", why, frame.index, s_refused[why & 15]);
            for (uint32_t i = 0; i < frame.sceneCount; ++i)
            {
                const render::Scene& q = frame.scenes[i];
                const render::DrawState* f = q.drawCount ? &frame.draws[q.firstDraw].state : nullptr;
                logInfo("gxm:   scene %u: %ux%u target %x depth %x%s, %u draws (first %u/%u, second %u/%u), %s %u", i, q.width, q.height,
                        unsigned(uintptr_t(q.target.color)) & 0xffffffu, unsigned(uintptr_t(q.target.depth)) & 0xffffffu,
                        q.depthCleared ? " cleared" : "", q.drawCount, f ? f->vertexProgram : 0, f ? f->fragmentProgram : 0,
                        q.drawCount > 1 ? f[0].vertexProgram * 0 + frame.draws[q.firstDraw + 1].state.vertexProgram : 0,
                        q.drawCount > 1 ? frame.draws[q.firstDraw + 1].state.fragmentProgram : 0,
                        m_plan[i].skipped ? "carried to" : "drawn", m_plan[i].skipped ? m_plan[i].carriedTo : i);
            }
        }
    };
    uint32_t e = frame.sceneCount - 1;
    while (e && m_plan[e].skipped)
        --e;
    render::Scene& last = frame.scenes[e];
    if (m_plan[e].skipped || !(last.target.color ? last.target.color == m_toDisplay : m_slots[frame.index % Slots].direct))
        return refuse(1);
    // The first two draws of the scene and of those carried to it: the clear, then the effect.
    render::DrawCall *clear = nullptr, *effect = nullptr, *depthClear = nullptr;
    bool depthTested = false, alpha = false;
    for (uint32_t i = 0; i <= e; ++i)
    {
        if (i != e && !(m_plan[i].skipped && m_plan[i].carriedTo == e))
            continue;
        const render::Scene& s = frame.scenes[i];
        for (uint32_t n = 0; n < s.drawCount; ++n)
        {
            render::DrawCall& d = frame.draws[s.firstDraw + n];
            if (!d.count)
            {
                if (!depthClear && d.state.vertexProgram == render::VpClear && d.state.depthFunc == 8 && d.state.depthWrite && !d.state.colorMask)
                    depthClear = &d;
                continue;
            }
            if (!clear)
                clear = &d;
            else if (!effect)
                effect = &d;
            else
            {
                depthTested = depthTested || d.state.depthEnable;
                alpha = alpha || (d.state.blendEnable && (readsTargetAlpha(d.state.srcBlend) || readsTargetAlpha(d.state.dstBlend)));
            }
        }
    }
    if (!clear || !effect || clear->state.vertexProgram != render::VpClear || clear->count != 4
        || !wholeTarget(static_cast<const float*>(clear->vertices), 3, last.width, last.height))
        return refuse(2);
    const render::DrawState& s = effect->state;
    const render::TextureStorage* picture = s.textures[0];
    if (!picture || !picture->desc.target || picture->desc.cube || picture->desc.width != last.width || picture->desc.height != last.height
        || static_cast<const Texture*>(picture)->drawnWidth || s.blendEnable || s.alphaTest || s.depthEnable || (s.colorMask & 7) != 7)
        return refuse(3);
    Effect f = { { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f } };
    const bool fixed = s.vertexProgram == render::VpFixedMulti || s.vertexProgram == render::VpFixedScreen;
    if (s.vertexProgram == render::VpCScreen && s.fragmentProgram == render::FpCScreen)
    {
        const float* v = static_cast<const float*>(effect->vertices);
        if (effect->count != 4 || !wholeTarget(v, 5, last.width, last.height) || v[3] != 0.0f || v[4] != 0.0f || v[13] != 1.0f || v[14] != 1.0f)
            return refuse(4);
    }
    else if (fixed && (s.fragmentProgram == render::FpFixedTexture || s.fragmentProgram == render::FpFixedMultiOne || s.fragmentProgram == render::FpFixedBlend))
    {
        if (!wholeScreen(*effect, last.width, last.height))
            return refuse(5);
        if (!readEffect(frame, *effect, &f))
            return refuse(6);
    }
    else
    {
        static uint32_t s_shown = 0;
        const render::FixedMultiFragmentConstants* m = s.vertexProgram == render::VpFixedMulti ? multiConstants(frame, *effect) : nullptr;
        if (m && s_shown < 6 && frame.index % 400 == 0)
        {
            ++s_shown;
            const float* v = static_cast<const float*>(effect->vertices);
            logInfo("gxm: last effect: program %u layout %u count %u ; keep %.3f %.3f %.3f add %.3f %.3f %.3f bias %.3f %.3f %.3f "
                    "alpha %.2f %.2f %.2f/%.2f %.2f %.2f mask %.2f scale %.2f sum %.2f", s.fragmentProgram, s.layout, effect->count,
                    m->keep[0], m->keep[1], m->keep[2], m->add[0], m->add[1], m->add[2], m->bias[0], m->bias[1], m->bias[2],
                    m->keepAlpha[0], m->keepAlpha[1], m->keepAlpha[2], m->addAlpha[0], m->addAlpha[1], m->addAlpha[2],
                    m->textureMask[0], m->scale[0], m->addMask[0]);
            for (uint32_t t = 0; t < render::MaxSamplers; ++t)
                if (s.textures[t])
                    logInfo("gxm:   texture %u: %ux%u target %u same %u", t, s.textures[t]->desc.width, s.textures[t]->desc.height,
                            s.textures[t]->desc.target, s.textures[t] == s.textures[0]);
            char line[400];
            int at = 0;
            const uint32_t stride = render::layout(s.layout).stride / 4;
            for (uint32_t k = 0; k < stride * 4 && at < 370; ++k)
                at += snprintf(line + at, sizeof(line) - at, "%s%.4g", k % stride ? " " : " | ", double(v[k]));
            logInfo("gxm:   vertices%s", line);
        }
        return refuse(7);
    }
    // The scene that draws the picture: one, whole, and nothing drawn after it but this one.
    uint32_t w = e;
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& q = frame.scenes[i];
        if (q.target.color == picture && !m_plan[i].skipped)
        {
            if (w != e || i > e)
                return refuse(8);
            w = i;
        }
        for (uint32_t n = 0; n < q.drawCount; ++n)
        {
            const render::DrawCall& d = frame.draws[q.firstDraw + n];
            for (const render::TextureStorage* t : d.state.textures)
                if (t == picture && &d != effect && d.count && !sunScene(i))
                    return refuse(9);
        }
    }
    if (w == e)
        return refuse(8);
    uint32_t start = w;
    for (uint32_t i = 0; i < w && start == w; ++i)
        if (m_plan[i].skipped && m_plan[i].carriedTo == w)
            start = i;
    // Scenes in between (a second small shadow) come before the picture now, or after everything where the picture reads
    // what they draw over.
    bool before = false, after = false;
    for (uint32_t i = w + 1; i < e; ++i)
    {
        const render::Scene& q = frame.scenes[i];
        if (m_plan[i].skipped)
            continue;
        if (!q.target.color || q.target.color == last.target.color || m_plan[i].depthUsed || samples(frame, q, last.target.color)
            || q.target.color == picture)
            return refuse(10);
        for (uint32_t k = 0; k <= e; ++k)
        {
            const uint32_t to = m_plan[k].skipped ? m_plan[k].carriedTo : k;
            if (to == w)
                after = after || samples(frame, frame.scenes[k], q.target.color);
            else if (to == e)
                before = before || samples(frame, frame.scenes[k], q.target.color);
        }
    }
    if (before && after)
        return refuse(10);
    for (uint32_t i = 0; i < w; ++i)        // waiting for the picture (joinSun): now for this scene
        if (m_plan[i].after == w && !m_plan[i].skipped && !sunScene(i))
            for (uint32_t k = 0; k <= e; ++k)
                if ((m_plan[k].skipped ? m_plan[k].carriedTo : k) == e && samples(frame, frame.scenes[k], frame.scenes[i].target.color))
                    return refuse(10);
    render::Scene& main = frame.scenes[w];
    if (!clearsAll(frame, frame.scenes[start]) || !main.depthCleared || !main.target.depth || !m_plan[w].depthUsed
        || main.width != last.width || main.height != last.height || alpha)
        return refuse(11);
    const bool clearDepth = last.depthCleared && depthTested;
    if (depthTested && !last.depthCleared)
        return refuse(12);
    // Quads: the scale, then the sum; the clear and the effect give their places.
    bool scales = false, shrinks = true, sums = false, plus = false, minus = false;
    for (int k = 0; k < 3; ++k)
    {
        scales = scales || f.scale[k] != 1.0f;
        shrinks = shrinks && f.scale[k] <= 1.0f;
        sums = sums || f.add[k] != 0.0f;
        plus = plus || f.add[k] > 0.0f;
        minus = minus || f.add[k] < 0.0f;
    }
    for (int k = 0; k < 3; ++k)
        if (scales && !shrinks && f.scale[k] < 1.0f)
            return refuse(13);
    if (plus && minus)
        return refuse(13);
    const int quads = int(scales) + int(sums);
    const float* corners = static_cast<const float*>(clear->vertices);
    if (clearDepth && !depthClear && quads > 1)
        return refuse(14);
    if (clearDepth && !depthClear && corners[2] != last.clearDepth)
    {
        // The same corners at the depth asked for; one set, never changed: the chip may be reading it.
        float at[12];
        for (int k = 0; k < 4; ++k)
            at[k * 3] = corners[k * 3], at[k * 3 + 1] = corners[k * 3 + 1], at[k * 3 + 2] = last.clearDepth;
        if (m_depthQuadSet[0] == 0.0f)
        {
            memcpy(m_depthQuadSet, at, sizeof(at));
            memcpy(m_depthQuad, at, sizeof(at));
        }
        if (memcmp(m_depthQuadSet, at, sizeof(at)) != 0)
            return refuse(14);
        corners = m_depthQuad;
    }
    if (quads && !fixed)
        return refuse(15);

    float* room = fixed ? reinterpret_cast<render::FixedVertexConstants*>(frame.constants + effect->vertexConstants)->worldView : nullptr;
    const uint32_t roomAt = fixed ? uint32_t(room - frame.constants) : 0;
    const render::DrawCall quad = *clear;
    render::DrawCall* places[2] = { clear, effect };
    int used = 0;
    const auto place = [&](const float* color, uint8_t source, uint8_t target)
    {
        render::DrawCall& d = *places[used];
        d = quad;
        float* q = room + used * 8;
        memset(q, 0, 16);
        q[4] = color[0], q[5] = color[1], q[6] = color[2], q[7] = 1.0f;
        d.fragmentConstants = roomAt + used * 8;
        d.state.colorMask = 7;
        d.state.depthEnable = d.state.depthWrite = 0;
        d.state.blendEnable = 1;
        d.state.srcBlend = source;
        d.state.dstBlend = target;
        ++used;
    };
    if (scales)
    {
        const float more[3] = { f.scale[0] - 1.0f, f.scale[1] - 1.0f, f.scale[2] - 1.0f };
        if (shrinks)
            place(f.scale, 1, 3);       // ZERO, SRCCOLOR
        else
            place(more, 9, 2);          // DESTCOLOR, ONE
    }
    if (sums)
    {
        const float part[3] = { std::fabs(f.add[0]), std::fabs(f.add[1]), std::fabs(f.add[2]) };
        place(part, plus ? 2 : 2 | 0x80, 2);    // ONE, ONE
    }
    if (clearDepth && depthClear)
        depthClear->count = 4;
    else if (clearDepth)
    {
        render::DrawCall& d = *places[used++];
        d = quad;
        d.vertices = corners;
        d.state.colorMask = 0;
        d.state.depthEnable = d.state.depthWrite = 1;
        d.state.depthFunc = 8;
    }
    while (used < 2)
        places[used++]->count = 0;
    for (uint32_t i = w + 1; i < e && after; ++i)
        m_plan[i].deferred = !m_plan[i].skipped;
    for (uint32_t i = 0; i < w; ++i)
        if (m_plan[i].after == w)
            m_plan[i].after = e;
    last.depthCleared = true;
    last.clearDepth = main.clearDepth;
    last.target.depth = main.target.depth;
    m_plan[e].depthUsed = true;
    for (uint32_t i = 0; i < w; ++i)
        if (m_plan[i].skipped && m_plan[i].carriedTo == w)
            m_plan[i].carriedTo = e;
    m_plan[w].skipped = true;
    m_plan[w].carriedTo = e;
    m_plan[w].depthUsed = false;
    m_unwrittenNow = picture;
    if (!m_checking)
        m_unwritten = picture;
    if (!m_sunScenes.empty() && frame.draws[frame.scenes[m_sunScenes[0]].firstDraw].state.textures[0] == picture)
    {
        // The points are read from the display's buffer: what comes on the picture now leaves its alpha as it is.
        for (const uint32_t p : m_sunScenes)
        {
            m_plan[p].skipped = true;
            m_plan[p].carriedTo = p;
        }
        m_sunMerged = true;
        for (uint32_t i = w + 1; i <= e; ++i)
            for (uint32_t n = 0; n < frame.scenes[i].drawCount && (i == e || (m_plan[i].skipped && m_plan[i].carriedTo == e)); ++n)
                frame.draws[frame.scenes[i].firstDraw + n].state.colorMask &= 7;
    }
    if (!m_merged++)
        logInfo("gxm: the last effect is made on the picture itself (frame %u, scale %.3f, sum %.3f)", frame.index,
                double(f.scale[0]), double(f.add[0]));
}

static float seenArea(const float (&h)[3][4]);

// About how many screens a draw of blended quads in the fog covers, from eight of them; 0 for anything else.
static float quadsArea(const render::Frame& frame, const render::DrawCall& d)
{
    const render::DrawState& s = d.state;
    if (!s.blendEnable || s.depthWrite || !s.depthEnable || s.vertexProgram != render::VpFixedFog || s.primitive != render::PrimitiveTriangles
        || d.indices || d.vertexConstants == render::NoConstants || d.count < 6)
        return 0.0f;
    const render::VertexLayout& l = render::layout(s.layout);
    const render::VertexElement* e = nullptr;
    for (uint32_t k = 0; k < l.count; ++k)
        if (l.elements[k].usage == render::UsagePosition && !l.elements[k].stream)
            e = &l.elements[k];
    if (!e)
        return 0.0f;
    const float* c = frame.constants + d.vertexConstants;
    const uint32_t quads = d.count / 6, looked = std::min(8u, quads);
    float seen = 0.0f;
    for (uint32_t n = 0; n < looked; ++n)
        for (uint32_t half = 0; half < 2; ++half)
        {
            float h[3][4];
            for (uint32_t k = 0; k < 3; ++k)
            {
                float q[3];
                memcpy(q, static_cast<const uint8_t*>(d.vertices) + (n * quads / looked * 6 + half * 3 + k) * l.stride + e->offset, 12);
                for (int j = 0; j < 4; ++j)
                    h[k][j] = q[0] * c[j] + q[1] * c[4 + j] + q[2] * c[8 + j] + c[12 + j];
            }
            seen += seenArea(h);
        }
    return seen * quads / looked;
}

bool FrameRenderer::layerScene(const render::Frame& frame, uint32_t scene)
{
    static const bool on = Config::getInt("draw_layers", 1) != 0;
    ScenePlan& p = m_plan[scene];
    const render::Scene& target = frame.scenes[scene];
    if (!on || (pf_gpu_old & 8) || !p.depthUsed || !target.depthCleared || p.orderCount < 8
        || !static_cast<const Depth*>(target.target.depth)->stencil)
        return false;
    uint32_t* order = m_order.data() + p.firstOrder;
    std::vector<uint32_t>& out = m_layered;
    out.clear();
    m_held.clear();
    m_layers.clear();
    m_bases.clear();
    m_veils.clear();
    // Scenery that blends and writes its depth (a sky's clouds, edges that fade) waits with the layers too, in its order among
    // them: what is drawn after it hides the sky before it is coloured. It takes no notice of the marks, only of the depth: in
    // front of a wall the game draws later, its edge shows that wall and no longer what was there before.
    static const bool veils = Config::getInt("draw_veils", 1) != 0;
    const bool veiled = veils && !(pf_gpu_old & 33554432);
    uint32_t mark = 0;
    bool open = false;          // something blended since the last draw that hides
    float smoke = 0.0f;         // screens of it among the layers that wait, up to the first asked of them
    size_t asked = 0;
    const auto flush = [&]
    {
        out.insert(out.end(), m_held.begin(), m_held.end());
        out.insert(out.end(), m_layers.begin(), m_layers.end());
        m_held.clear();
        m_layers.clear();
        m_veils.clear();
        open = false;
        smoke = 0.0f;
        asked = 0;
    };
    for (uint32_t n = 0; n < p.orderCount; ++n)
    {
        const uint32_t index = order[n];
        const render::DrawCall& d = frame.draws[index];
        const render::DrawState& s = d.state;
        if (!d.count)
            continue;
        bool own = false;
        for (const render::TextureStorage* t : s.textures)
            own = own || (t && t == target.target.color);
        // Scenery that leaves the alpha to a draw of its own, just after it (how far it is, for the depth blur), hides all the same.
        const bool writes = s.depthEnable && s.depthWrite, solid = !s.blendEnable && (s.colorMask == 0xf || (veiled && s.colorMask == 7));
        const bool nearer = s.depthFunc == 2 || s.depthFunc == 4;
        enum { Fixed, Hides, Holes, Layer, Veil } kind = Fixed;
        if (s.vertexProgram == render::VpClear || own || mark >= 126)
            kind = Fixed;
        else if (writes && solid && nearer)
            kind = s.alphaTest ? Holes : Hides;
        else if (writes && s.depthFunc == 4)
        {
            // Writes the depth that is there already where the same surface was drawn before.
            for (size_t b = m_bases.size(), tries = 0; b-- > 0 && tries < 16 && kind == Fixed; ++tries)
                if (sameSurface(frame, d, frame.draws[m_bases[b]]))
                    kind = Layer;
            if (kind == Fixed && veiled && (s.colorMask == 8 ? !s.blendEnable : s.blendEnable && s.dstBlend != 1) && !s.depthBias)
                kind = Veil;
        }
        else if (!writes && (!s.depthEnable || nearer || s.depthFunc == 8))
            kind = Layer;
        // Smoke goes on a small target only while nothing drawn after it hides it (findSmoke): with enough of it waiting,
        // it is drawn before this, as it was when this stayed in place.
        if (kind == Veil || ((kind == Hides || kind == Holes) && s.colorMask != 0xf))
        {
            for (; asked < m_layers.size() && smoke < 1.0f; ++asked)
                smoke += quadsArea(frame, frame.draws[m_layers[asked]]);
            if (smoke >= 1.0f)
                flush();
        }
        if (kind == Hides || kind == Holes || kind == Veil)
        {
            if (open)
                ++mark;
            open = false;
        }
        m_marks[index] = uint16_t(mark | (writes && kind != Layer ? 0x100 : 0));
        switch (kind)
        {
        case Hides:
            for (uint32_t held : m_held)
                if (frame.draws[held].vertices == d.vertices && frame.draws[held].indices == d.indices)
                {
                    out.insert(out.end(), m_held.begin(), m_held.end());
                    m_held.clear();
                    break;
                }
            for (uint32_t veil : m_veils)
                if (frame.draws[veil].vertices == d.vertices && frame.draws[veil].indices == d.indices)
                {
                    flush();
                    break;
                }
            out.push_back(index);
            if (s.depthFunc == 4)
                m_bases.push_back(index);
            break;
        case Holes:
            // In its place: moved past a later opaque draw, a few pixels at the same depth change hands, for no
            // measured gain (bit 64: moved, to compare).
            (pf_gpu_old & 64 ? m_held : out).push_back(index);
            break;
        case Layer:
            // Alpha-tested draws go no further than the next layer: past it, a few pixels at the same depth as a later
            // opaque draw changed hands.
            if (!(pf_gpu_old & 128))
            {
                out.insert(out.end(), m_held.begin(), m_held.end());
                m_held.clear();
            }
            m_layers.push_back(index);
            open = true;
            ++m_layerMoved;
            break;
        case Veil:
            out.insert(out.end(), m_held.begin(), m_held.end());
            m_held.clear();
            m_layers.push_back(index);
            m_veils.push_back(index);
            m_bases.push_back(index);
            ++m_veilMoved;
            break;
        case Fixed:
            if (veiled && Config::getInt("debug_fold", 0) == 2 && !(frame.index % 600) && m_picture != 2)
                logInfo("FIXE: image %u scene %u rang %u : melange %u %u/%u masque %x, alpha %u, profondeur %u/%u/%u biais %u, programme %u/%u, sommets %u, marque %u",
                        frame.index, scene, n, s.blendEnable, s.srcBlend, s.dstBlend, s.colorMask, s.alphaTest, s.depthEnable, s.depthWrite, s.depthFunc,
                        s.depthBias, s.vertexProgram, s.fragmentProgram, d.count, mark);
            flush();
            out.push_back(index);
            ++m_layerFixed;
            break;
        }
    }
    flush();
    memcpy(order, out.data(), out.size() * sizeof(uint32_t));
    p.orderCount = uint32_t(out.size());
    return true;
}

namespace
{

enum SortClass
{
    SortFixed,          // stays in place; no draw moves across it
    SortOpaque,
    SortDiscard
};

SortClass sortClass(const render::DrawCall& d, const render::TextureStorage* target)
{
    if (!d.count)
        return SortOpaque;
    const render::DrawState& s = d.state;
    // D3DCMP_LESS 2, D3DCMP_LESSEQUAL 4.
    if (s.vertexProgram == render::VpClear || s.blendEnable || s.colorMask != 0xf || s.lightened || !s.depthEnable || !s.depthWrite
        || (s.depthFunc != 2 && s.depthFunc != 4))
        return SortFixed;
    for (const render::TextureStorage* t : s.textures)
        if (t && t == target)
            return SortFixed;
    return s.alphaTest ? SortDiscard : SortOpaque;
}

// Hidden-surface pass of a draw: 2 alpha-tested, 1 blended, 0 opaque.
uint32_t hsrPass(const render::DrawState& s)
{
    return s.alphaTest ? 2 : s.blendEnable ? 1 : 0;
}

uint32_t flushTransitions(const render::Frame& frame, const uint32_t* order, uint32_t count)
{
    uint32_t transitions = 0, previous = 0;
    for (uint32_t n = 0; n < count; ++n)
    {
        const uint32_t pass = hsrPass(frame.draws[order[n]].state);
        transitions += previous == 2 && pass < 2;
        previous = pass;
    }
    return transitions;
}

uint64_t geometryBit(const void* vertices)
{
    return uint64_t(1) << ((uintptr_t(vertices) >> 4) & 63);
}

}

void FrameRenderer::sortScene(const render::Frame& frame, uint32_t scene)
{
    const ScenePlan& p = m_plan[scene];
    if (p.skipped || p.orderCount < 2 || layerScene(frame, scene))
        return;
    uint32_t* order = m_order.data() + p.firstOrder;
    const bool timed = perf::enabled();
    const uint32_t before = timed ? flushTransitions(frame, order, p.orderCount) : 0;
    if (m_drawSort && p.depthUsed && !(pf_gpu_old & 32))
    {
        const render::TextureStorage* target = frame.scenes[scene].target.color;
        m_held.clear();
        uint64_t held = 0;
        uint32_t out = 0;
        for (uint32_t n = 0; n < p.orderCount; ++n)
        {
            const uint32_t index = order[n];
            const render::DrawCall& d = frame.draws[index];
            const SortClass c = sortClass(d, target);
            if (c == SortDiscard)
            {
                m_held.push_back(index);
                held |= geometryBit(d.vertices);
                continue;
            }
            bool release = c == SortFixed;
            // The same geometry drawn again stays after its alpha-tested draw.
            if (!release && (held & geometryBit(d.vertices)))
            {
                for (uint32_t h : m_held)
                {
                    const render::DrawCall& e = frame.draws[h];
                    if (e.vertices == d.vertices && e.indices == d.indices && e.count == d.count)
                    {
                        release = true;
                        break;
                    }
                }
            }
            if (release)
            {
                for (uint32_t h : m_held)
                    order[out++] = h;
                m_held.clear();
                held = 0;
            }
            order[out++] = index;
        }
        for (uint32_t h : m_held)
            order[out++] = h;
        m_held.clear();
    }
    if (!timed)
        return;
    const uint32_t after = flushTransitions(frame, order, p.orderCount);
    SortStats& s = m_sortStats;
    s.allBefore += before;
    s.allAfter += after;
    if (p.orderCount > s.largest)
    {
        uint32_t discards = 0;
        for (uint32_t n = 0; n < p.orderCount; ++n)
            discards += frame.draws[order[n]].state.alphaTest ? 1 : 0;
        s.largest = p.orderCount;
        s.largestDiscards = discards;
        s.largestBefore = before;
        s.largestAfter = after;
    }
}

// ---- How long the chip takes per picture (setting frame_between) ----------------------------------------------------

// Setting smoke_clock: the mist laid in turn with the long program everywhere and with the two quick ones; 30 pictures of each,
// the chip's time of each in the log, and now and then the three pictures in files (clockShots).
namespace
{
uint32_t                s_clockTurn = 0;
bool                    s_clockDrew = false;
int                     s_clockForce = 0;       // while checking
std::atomic<uint32_t>   s_clockUs[3], s_clockCount[3];

int clockMode()
{
    static const int order[4] = { 0, 1, 0, 2 };
    return order[s_clockTurn / 30 % 4];
}
}

namespace
{

struct PictureMark { SceGxmNotification done, before; uint32_t submitted; uint32_t entry; bool between; int clock; };   // before: the scenes but the last
const uint32_t PictureMarks = 8;
PictureMark             s_pictures[PictureMarks];
std::atomic<uint32_t>   s_pictureHead{0};
std::atomic<uint32_t>   s_frameUs{0}, s_betweenUs{0};       // averages; a frame that follows a picture between is s_afterUs
std::atomic<uint32_t>   s_afterUs{0};
SceGxmNotification      s_before = {};                      // of the picture being drawn; no address: it has one scene
SceUID                  s_pictureReady = -1;

bool timePictures()
{
    static const bool on = Config::getInt("frame_between", 1) != 0;
    return on;
}

void average(std::atomic<uint32_t>& value, uint32_t us)
{
    const uint32_t old = value.load(std::memory_order_relaxed);
    value.store(old ? (old * 7 + us) / 8 : us, std::memory_order_relaxed);
}

}

int FrameRenderer::pictureThread(unsigned int, void*)
{
    uint32_t tail = 0, lastEnd = perf::now();
    bool after = false;
    for (;;)
    {
        sceKernelWaitSema(s_pictureReady, 1, nullptr);
        PictureMark m = s_pictures[tail++ % PictureMarks];
        uint32_t start = int32_t(m.submitted - lastEnd) > 0 ? m.submitted : lastEnd, earlier = 0;
        if (m.before.address)
        {
            sceGxmNotificationWait(&m.before);
            const uint32_t end = perf::now();
            if (int32_t(end - start) > 0)
                earlier = end - start, start = end;
        }
        sceGxmNotificationWait(&m.done);
        const uint32_t now = perf::now();
        // The buffer the last scene draws into leaves the screen when the entry two before this one is through: the chip
        // waits for it.
        const uint32_t freed = m.entry >= 2 ? g_displayEnds[(m.entry - 2) % 16].load(std::memory_order_acquire) : start;
        if (int32_t(freed - start) > 0 && int32_t(now - freed) > 0)
            start = freed;
        const uint32_t us = std::min<uint32_t>(earlier + (now - start), 100000u);
        average(m.between ? s_betweenUs : after ? s_afterUs : s_frameUs, us);
        if (m.clock >= 0 && !m.between && !after)
        {
            s_clockUs[m.clock].fetch_add(us, std::memory_order_relaxed);
            s_clockCount[m.clock].fetch_add(1, std::memory_order_relaxed);
        }
        after = m.between;
        lastEnd = now;
    }
    return 0;
}

// The end of a picture: done is the frame's own notification, or set here for the picture between.
void FrameRenderer::pictureEnd(SceGxmNotification* done, bool between)
{
    if (s_pictureReady < 0)
    {
        s_pictureReady = sceKernelCreateSema("gpu_pictures", 0, 0, PictureMarks, nullptr);
        const SceUID id = sceKernelCreateThread("gpu_pictures", reinterpret_cast<SceKernelThreadEntry>(&FrameRenderer::pictureThread),
                                                70, 0x2000, 0, SCE_KERNEL_CPU_MASK_USER_2, nullptr);
        if (id >= 0)
            sceKernelStartThread(id, 0, nullptr);
    }
    const uint32_t head = s_pictureHead.load(std::memory_order_relaxed);
    if (between)
    {
        done->address = sceGxmGetNotificationRegion() + 200 + head % PictureMarks;
        done->value = head + 1;
    }
    PictureMark& m = s_pictures[head % PictureMarks];
    m.done = *done;
    m.submitted = m_pictureStart;
    m.entry = g_displayQueued;
    m.before = s_before;
    s_before.address = nullptr;
    m.between = between;
    m.clock = -1;
    if (s_clockDrew && !between)
    {
        if (s_clockTurn % 30 >= 3)      // the first ones after a change: the chip may still be on those before
            m.clock = clockMode();
        if (++s_clockTurn % 240 == 0)
        {
            double ms[3];
            uint32_t n[3];
            for (int k = 0; k < 3; ++k)
            {
                n[k] = s_clockCount[k].exchange(0, std::memory_order_relaxed);
                ms[k] = s_clockUs[k].exchange(0, std::memory_order_relaxed) / 1000.0 / std::max(n[k], 1u);
            }
            logInfo("CHRONO: puce partout %.2f ms (%u), aux bords %.2f (%u), nulle part %.2f (%u)", ms[0], n[0], ms[1], n[1], ms[2], n[2]);
        }
    }
    s_clockDrew = false;
    s_pictureHead.store(head + 1, std::memory_order_release);
    sceKernelSignalSema(s_pictureReady, 1);
}

bool FrameRenderer::betweenFits()
{
    static bool on = false;
    static uint32_t held = 0, frames = 0;
    static const uint32_t budget = uint32_t(Config::getInt("frame_between_ms10", 335)) * 100;    // of two refreshes, 33.3 ms
    const uint32_t frame = s_frameUs.load(std::memory_order_relaxed), after = s_afterUs.load(std::memory_order_relaxed),
                   between = s_betweenUs.load(std::memory_order_relaxed);
    ++frames;
    // Scenes that do not depend on the picture (reflections, blurs) are drawn once for both: the last try tells what
    // the second picture costs next to the first, in 256ths. One that failed: again when the frame got lighter, or
    // after a while.
    static uint32_t failedAt = 0, failures = 0, triedAt = 0, share = 220;
    // A second without a frame is a loading: what failed before it was another place. Without this the logos and the
    // menu, tried and failed at the start, kept the second picture away for the first forty seconds of a game.
    static uint64_t seenAt = 0;
    const uint64_t at = sceKernelGetProcessTimeWide();
    if (seenAt && at - seenAt > 1000000 && failures)
    {
        logInfo("ENTREDEUX: image %u, chargement, %u echecs oublies", frames, failures);
        failures = failedAt = 0;
    }
    seenAt = at;
    // Smoke drawn once for both pictures: a screen of it at the whole size takes the chip about 0.9 ms (worked out from
    // the length of its program), and the second picture does without.
    uint32_t second = uint32_t(uint64_t(frame) * share / 256);
    const bool smoke = m_smokeOn && m_smokeScreens > 0.0 && !(pf_gpu_old & 32768) && m_smokeTargets[0].patch;
    // What failed in the smoke says nothing of the place without it.
    static bool smokeSeen = false;
    if (smokeSeen && !smoke)
        failures = failedAt = 0;
    smokeSeen = smoke;
    if (smoke)
        second = frame - std::min(frame * 6 / 10, uint32_t(m_smokeScreens * 900.0 / (m_smoke->part * m_smoke->part)));
    const uint32_t both = on ? after + between : frame + second;
    if (frames - held < (on ? 12u : 15u + std::min(failures, 5u) * 30u))    // let the averages follow
        return on;
    // Two pictures that keep up with the screen take its two refreshes, waiting included: over the budget by a hair is
    // no reason to stop. Late is: pictures that missed their refresh, about one frame in five or more.
    static uint32_t lateSeen = 0, late = 0;
    const uint32_t lateNow = g_displayLate.load(std::memory_order_relaxed);
    late = on ? late - late / 32 + (lateNow != lateSeen ? 2048 : 0) : 0;       // 65536: every frame
    lateSeen = lateNow;
    bool now = on ? both <= budget || late < 13000 : both && both <= budget - 1500;
    // The frame got heavier since the try that failed.
    if (!on && failedAt && frames - held <= 30)
        failedAt = std::max(failedAt, frame);
    if (!on && now && failedAt && frame * 10 > failedAt * 9)
        now = frames - held > 150u << std::min(failures, 3u);
    if (on && between && after && !smoke)
        share = std::min(256u, std::max(128u, uint32_t(uint64_t(after) * 256 / between)));
    if (on && now && frames - held > 300)
        failures = failedAt = 0;
    if (now != on)
    {
        if (on)
        {
            failedAt = triedAt;
            ++failures;
        }
        else
            triedAt = frame;
        on = now;
        held = frames;
        s_afterUs = s_betweenUs = s_frameUs = 0;
        static uint32_t s_changes = 0;
        if (++s_changes <= 200)
            logInfo("ENTREDEUX: image %u, %s : seule %.1f ms, a deux %.1f + %.1f, part %u, echecs %u, retards %u%%", frames,
                    on ? "active" : "arrete", frame / 1000.0, between / 1000.0, after / 1000.0, share, failures, late * 100 / 65536);
    }
    if (frames % 300 == 0)
        logInfo("ENTREDEUX: puce %.1f ms seule ; %.1f + %.1f ms a deux ; %s", frame / 1000.0, between / 1000.0, after / 1000.0,
                on ? "active" : "arretee");
    return on;
}

// ---- The picture between two of the game's (setting frame_between) --------------------------------------------------

namespace
{

// Row vectors, as Direct3D: out = a * b.
void product(const float* a, const float* b, float* out)
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + a[r * 4 + 3] * b[12 + c];
}

// The inverse of a rotation (with scale) and translation.
bool inverse(const float* m, float* out)
{
    const float c0 = m[5] * m[10] - m[6] * m[9], c1 = m[6] * m[8] - m[4] * m[10], c2 = m[4] * m[9] - m[5] * m[8];
    const float det = m[0] * c0 + m[1] * c1 + m[2] * c2;
    if (!(det > 1e-12f || det < -1e-12f))
        return false;
    const float d = 1.0f / det;
    out[0] = c0 * d;
    out[1] = (m[2] * m[9] - m[1] * m[10]) * d;
    out[2] = (m[1] * m[6] - m[2] * m[5]) * d;
    out[4] = c1 * d;
    out[5] = (m[0] * m[10] - m[2] * m[8]) * d;
    out[6] = (m[2] * m[4] - m[0] * m[6]) * d;
    out[8] = c2 * d;
    out[9] = (m[1] * m[8] - m[0] * m[9]) * d;
    out[10] = (m[0] * m[5] - m[1] * m[4]) * d;
    for (int i = 0; i < 3; ++i)
        out[12 + i] = -(m[12] * out[i] + m[13] * out[4 + i] + m[14] * out[8 + i]);
    out[3] = out[7] = out[11] = 0.0f;
    out[15] = 1.0f;
    return true;
}

float square(float x) { return x * x; }

const float FarMove = 6.0f;         // further than this in one frame of the game (metres): not the same object
const float CutMove = 10.0f;        // the camera: another shot
const float CutTurn = 0.80f;        // cosine
const float CutStep = 3.0f, CutSwing = 0.17f;     // the same from one frame to the next beyond twice what it did before

}

bool FrameRenderer::between(const render::Frame& frame, const SceGxmColorSurface* display, SceGxmSyncObject* displaySync)
{
    static const int mode = Config::getInt("frame_between", 1);
    m_picture = 0;
    if (!mode || m_checking || pf_between_off)
        return false;
    BetweenStats& stats = m_betweenStats;
    if (++stats.frames == 300)
    {
        logInfo("ENTREDEUX: sur 300 images du jeu, %u intermediaires, %u immobiles, %u coupures, %u puce pleine ; dessins suivis %u, "
                "retrouves %u", stats.drawn, stats.still, stats.cuts, stats.busy, stats.followed, stats.matched);
        stats = BetweenStats();
    }
    // What this frame drew, for the next one, and where each draw was half way.
    m_seenNow.clear();
    m_viewsNow.clear();
    m_moved.clear();
    m_placeOf.clear();
    m_places.clear();
    m_sought.clear();
    std::fill(std::begin(m_placeHash), std::end(m_placeHash), ~0u);
    m_keptConstants.clear();
    m_backs.clear();
    const bool follows = m_seenFrame && frame.index == m_seenFrame + 1 && frame.width == 960 && frame.height == 544
                         && frame.sceneCount;
    m_seenFrame = frame.index;

    // Scenes that show what the camera sees are drawn for both pictures: the screen's and those made from them.
    m_perPicture.assign(frame.sceneCount, 0);
    std::vector<const render::TextureStorage*>& screens = m_screens;
    screens.clear();
    uint32_t largest = 0;
    if (frame.sceneCount)
    {
        for (uint32_t i = 1; i < frame.sceneCount; ++i)
            if (frame.scenes[i].drawCount > frame.scenes[largest].drawCount)
                largest = i;
        screens.push_back(frame.scenes[frame.sceneCount - 1].target.color);
        screens.push_back(frame.scenes[largest].target.color);
    }
    const auto shown = [&screens](const render::TextureStorage* t)
    {
        return std::find(screens.begin(), screens.end(), t) != screens.end();
    };
    for (bool again = true; again;)
    {
        again = false;
        for (uint32_t i = 0; i < frame.sceneCount; ++i)
        {
            if (m_perPicture[i])
                continue;
            const render::Scene& s = frame.scenes[i];
            bool per = shown(s.target.color);
            for (uint32_t n = 0; n < s.drawCount && !per; ++n)
                for (const render::TextureStorage* t : frame.draws[s.firstDraw + n].state.textures)
                    per = per || (t && t->desc.target && shown(t));
            if (!per)
                continue;
            m_perPicture[i] = 1;
            if (!shown(s.target.color))
                screens.push_back(s.target.color);
            again = true;
        }
    }
    // A target drawn over after something here has read it: what was there is drawn again for the second picture.
    m_twice.assign(frame.sceneCount, 0);
    for (bool again = true; again;)
    {
        again = false;
        for (uint32_t j = 1; j < frame.sceneCount; ++j)
        {
            const render::TextureStorage* t = frame.scenes[j].target.color;
            if (m_perPicture[j] || m_twice[j] || !t)
                continue;
            bool read = false;
            for (uint32_t i = 0; i < j && !read; ++i)
                read = (m_perPicture[i] || m_twice[i]) && samples(frame, frame.scenes[i], t);
            for (uint32_t i = 0; i < frame.sceneCount && read; ++i)
                if (!m_perPicture[i] && !m_twice[i] && frame.scenes[i].target.color == t)
                    m_twice[i] = 1, again = true;
        }
    }

    bool moves = false, cut = !follows;
    uint32_t view = render::NoConstants, viewIndex = 0, last = render::NoConstants;
    float back[16] = {};            // from this frame's camera space to the frame before's, for what stands still
    bool backKnown = false, eyes = false;
    // What the game sorts to blend it (small plants, flowers, sparks) comes with no camera, already in the space of the eye,
    // but it stands in the world: it goes the way of the last camera seen. Left where it was, it jumped every other picture.
    // Not with thick smoke, drawn once for both pictures (sameSmoke).
    float world[16] = {};
    bool worldKnown = false, mainSeen = false;
    const bool sorted = !(pf_gpu_old & 1073741824) && !(m_smokeOn && !(pf_gpu_old & 32768) && m_smokeTargets[0].patch);
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        const render::Scene& scene = frame.scenes[i];
        view = render::NoConstants;
        if (!m_perPicture[i])
            continue;
        for (uint32_t n = 0; n < scene.drawCount; ++n)
        {
            const render::DrawCall& d = frame.draws[scene.firstDraw + n];
            if (!d.count || d.vertexConstants == render::NoConstants || d.vertexConstants == last
                || (d.state.vertexProgram != render::VpFixed && d.state.vertexProgram != render::VpFixedFog))
                continue;
            last = d.vertexConstants;
            render::FixedVertexConstants& v = *reinterpret_cast<render::FixedVertexConstants*>(frame.constants + last);
            if (v.view == render::NoConstants)
                continue;
            const float* camera = frame.constants + v.view;
            const float* projection = camera + 16;
            if (projection[11] == 0.0f)     // flat: the screen's own
                continue;
            if (v.view != view)
            {
                view = v.view;
                viewIndex = uint32_t(m_viewsNow.size());
                SeenView s;
                s.target = scene.target.color;
                memcpy(s.camera, camera, 64);
                memcpy(s.projection, projection, 64);
                m_viewsNow.push_back(s);
                backKnown = false;
                bool eye = true;
                for (int k = 0; k < 16; ++k)
                    eye = eye && camera[k] == (k % 5 ? 0.0f : 1.0f);
                float inverted[16];
                if (viewIndex < m_seenViews.size() && m_seenViews[viewIndex].target == s.target && inverse(camera, inverted))
                {
                    product(inverted, m_seenViews[viewIndex].camera, back);
                    const float far = square(back[12]) + square(back[13]) + square(back[14]);
                    // In a room another shot is a step and a turn away. A camera that moves has gathered speed; one that was
                    // still, or slow, is somewhere else.
                    // A ship in space goes further than that in every frame, always the same way.
                    const float (&step)[3] = m_seenViews[viewIndex].step;
                    const bool steady = square(back[12] - step[0]) + square(back[13] - step[1]) + square(back[14] - step[2])
                                        < square(0.3f) * far;
                    memcpy(m_viewsNow.back().step, back + 12, sizeof(step));
                    bool shot = (far > square(CutMove) && !steady) || back[0] < CutTurn || back[5] < CutTurn || back[10] < CutTurn;
                    if (i == largest && !eye && !mainSeen)
                    {
                        mainSeen = true;
                        const SeenView& was = m_seenViews[viewIndex];
                        const float pace = std::sqrt(far);
                        const float turn = std::acos(std::min(1.0f, std::max(-1.0f, 0.5f * (back[0] + back[5] + back[10] - 1.0f))));
                        shot = shot || (pace > CutStep + 2.0f * was.pace && !steady) || turn > CutSwing + 2.0f * was.turn
                               || (pace > 0.2f * CutStep + 2.0f * was.pace && !steady && turn > 0.3f * CutSwing + 2.0f * was.turn);
                        if (shot && !cut)
                            logInfo("ENTREDEUX: autre plan, image %u : %.2f m et %.1f degres (avant %.2f et %.1f)", frame.index,
                                    pace, turn * 57.3f, was.pace, was.turn * 57.3f);
                        // Kept after another shot too: a camera that starts fast is only once taken for one.
                        m_viewsNow.back().pace = std::min(pace, CutMove), m_viewsNow.back().turn = std::min(turn, 2.0f * CutSwing);
                    }
                    if (shot)
                        cut = true;
                    else
                    {
                        backKnown = true;
                        BackView b;
                        b.view = v.view;
                        memcpy(b.back, back, 64);
                        m_backs.push_back(b);
                    }
                    moves = moves || far > 1e-7f || back[0] < 0.9999999f || back[5] < 0.9999999f || back[10] < 0.9999999f;
                    if (!eye)
                    {
                        memcpy(world, back, 64);
                        worldKnown = backKnown;
                    }
                }
                eyes = eye;
                if (eye && sorted && worldKnown)
                {
                    memcpy(back, world, 64);
                    backKnown = true;
                }
            }
            Seen now;
            now.indices = d.indices ? d.indices : static_cast<const uint16_t*>(d.who);
            now.count = d.count;
            now.target = scene.target.color;
            now.view = viewIndex;
            now.taken = false;
            now.rank = uint32_t(m_seenNow.size());
            memcpy(now.worldView, v.worldView, 64);
            if (now.indices)
                m_seenNow.push_back(now);
            if (cut || !backKnown)
                continue;
            ++stats.followed;
            // Sorted triangles that come with where their own objects were (soft.c): nothing more moves them.
            const bool own = eyes && sorted && d.between && !d.indices;
            uint32_t hash = viewIndex + (own ? 0x10000u : 0u), words[16];
            memcpy(words, v.worldView, 64);
            for (uint32_t w : words)
                hash = (hash ^ w) * 0x9E3779B1u;
            uint32_t& head = m_placeHash[hash >> 24];
            uint32_t at = head;
            while (at != ~0u && (m_places[at].view != viewIndex || m_places[at].own != own || memcmp(m_places[at].worldView, v.worldView, 64)))
                at = m_places[at].next;
            if (at == ~0u)
            {
                at = uint32_t(m_places.size());
                Place place;
                place.view = viewIndex;
                place.next = head;
                place.known = place.matched = place.whole = place.own = own;
                place.projection = projection;
                memcpy(place.worldView, v.worldView, 64);
                if (own)
                    memcpy(place.before, v.worldView, 64);
                m_places.push_back(place);
                head = at;
            }
            m_moved.push_back(last);
            m_placeOf.push_back(at);
            Place& place = m_places[at];
            // Where it was if it did not move by itself; then the same draw of the frame before nearest to that.
            if (!place.known)
                product(v.worldView, back, place.before);
            place.known = true;
            m_sought.push_back({at, now});
        }
    }
    // One plant among others of the same model that was hidden the frame before must not start from its neighbour: what
    // stands still first takes its own, and the others choose among those left.
    static uint32_t s_looked = 0, s_saved = 0;
    m_claims.clear();
    if (!(pf_gpu_old & 134217728))
        for (const Sought& w : m_sought)
        {
            const float (&before)[16] = m_places[w.place].before;
            if (w.what.indices)
                for (auto s = std::lower_bound(m_seen.begin(), m_seen.end(), w.what); s != m_seen.end() && !(w.what < *s); ++s)
                    s->taken = s->taken || (square(s->worldView[12] - before[12]) + square(s->worldView[13] - before[13])
                                            + square(s->worldView[14] - before[14]) < square(0.02f));
        }
    // As a menu's wheel opens, each slot passes by the places of the others, and the nearest is not itself. The same number of
    // copies of a model, and not most of them turned at once: each is the one the game drew at the same rank. When the slots
    // of the codes' spiral move on by one, all together, it is the nearest again, letters being followed so.
    if (pf_menu && !(pf_gpu_old & 1073741824))
    {
        const auto before = [](const Seen& x, const Seen& y) { return x < y || (!(y < x) && x.rank < y.rank); };
        m_ranks.clear();
        for (uint32_t k = 0; k < m_sought.size(); ++k)
            if (m_sought[k].what.indices)
                m_ranks.push_back(k);
        std::sort(m_ranks.begin(), m_ranks.end(), [&](uint32_t x, uint32_t y) { return before(m_sought[x].what, m_sought[y].what); });
        m_leaps.assign(m_ranks.size(), 0);
        for (size_t from = 0, to; from < m_ranks.size(); from = to)
        {
            const Seen& model = m_sought[m_ranks[from]].what;
            for (to = from + 1; to < m_ranks.size() && !(model < m_sought[m_ranks[to]].what); ++to) {}
            const auto range = std::equal_range(m_seen.begin(), m_seen.end(), model);
            bool same = to - from > 1 && size_t(range.second - range.first) == to - from;
            size_t leaps[2] = { 0, 0 };         // one way, the other
            for (size_t k = from; same && k < to; ++k)
            {
                const float* const a = range.first[k - from].worldView;
                const float* const b = m_sought[m_ranks[k]].what.worldView;
                same = square(a[12] - b[12]) + square(a[13] - b[13]) + square(a[14] - b[14]) < square(FarMove);
                bool leap = false;
                float way = 0.0f;
                for (int row = 0; row < 12 && same; row += 4)
                {
                    const float dot = a[row] * b[row] + a[row + 1] * b[row + 1] + a[row + 2] * b[row + 2];
                    const float aa = square(a[row]) + square(a[row + 1]) + square(a[row + 2]);
                    const float bb = square(b[row]) + square(b[row + 1]) + square(b[row + 2]);
                    same = dot > 0.0f && dot * dot >= 0.5f * aa * bb;
                    leap = leap || dot * dot < 0.915f * aa * bb;
                    way += a[row] * b[row + 1] - a[row + 1] * b[row];
                }
                m_leaps[k] = leap;
                if (leap)
                    ++leaps[way > 0.0f];
            }
            same = same && 2 * (leaps[0] + leaps[1]) <= to - from;
            // A wheel that opens turns as many slots one way as the other. Else it is the light of the slot chosen that went
            // to another at once, and those it passed in the order: they stay. One each way can be both: it stays if a copy
            // was turned so already.
            const bool even = leaps[0] == leaps[1], opens = even && leaps[0] > 1;
            const auto there = [&](const float* b)
            {
                for (auto s = range.first; s != range.second; ++s)
                {
                    bool alike = true;
                    for (int row = 0; row < 12 && alike; row += 4)
                    {
                        const float* const a = s->worldView + row;
                        const float dot = a[0] * b[row] + a[1] * b[row + 1] + a[2] * b[row + 2];
                        alike = dot > 0.0f && dot * dot > 0.98f * (square(a[0]) + square(a[1]) + square(a[2]))
                                                                * (square(b[row]) + square(b[row + 1]) + square(b[row + 2]));
                    }
                    if (alike)
                        return true;
                }
                return false;
            };
            for (size_t k = from; same && k < to; ++k)
            {
                Place& place = m_places[m_sought[m_ranks[k]].place];
                if (place.matched)
                    continue;
                if (m_leaps[k] && !opens && (!even || there(place.worldView)))
                {
                    place.matched = true;
                    continue;
                }
                memcpy(place.before, range.first[k - from].worldView, 64);
                place.matched = place.whole = true;
                moves = moves || memcmp(place.before, place.worldView, 64);
            }
        }
    }
    for (const Sought& w : m_sought)
    {
        {
            const Seen& now = w.what;
            Place& place = m_places[w.place];
            if (place.matched)
            {
                ++stats.matched;
                continue;
            }
            float (&before)[16] = place.before;
            // Copies of one model at the same place, only turned (the slots of the inventory's wheel): the one turned the
            // same way. The turn weighs little, so that two copies apart are still told by their places.
            const Seen* best = nullptr;
            // How far what stands still goes here before the eye: what goes with a fast camera hardly moves there instead.
            const float apparent = square(before[12] - now.worldView[12]) + square(before[13] - now.worldView[13])
                                   + square(before[14] - now.worldView[14]);
            float nearest = square(FarMove), closest = 1e30f;
            bool other = false;
            if (now.indices)
                for (auto s = std::lower_bound(m_seen.begin(), m_seen.end(), now); s != m_seen.end() && !(now < *s); ++s)
                {
                    float far = square(s->worldView[12] - before[12]) + square(s->worldView[13] - before[13])
                                + square(s->worldView[14] - before[14]);
                    const float* from = before;
                    const float ride = square(s->worldView[12] - now.worldView[12]) + square(s->worldView[13] - now.worldView[13])
                                       + square(s->worldView[14] - now.worldView[14]);
                    if (!s->taken && apparent > 1.0f && ride < far && ride < 0.06f * apparent)
                        far = ride, from = now.worldView;
                    if (far >= square(FarMove))
                        continue;
                    if (s->taken && far >= square(0.02f))
                    {
                        other = true;
                        continue;
                    }
                    float score = far;
                    if (!(pf_gpu_old & 65536))
                        for (int k = 0; k < 12; ++k)
                            if ((k & 3) != 3)
                                score += square(s->worldView[k] - from[k]) * (1.0f / 16.0f);
                    if (score < closest)
                        closest = score, nearest = far, best = &*s;
                }
            ++s_looked;
            if (other && !best && ++s_saved % 500 == 1)
                logInfo("ENTREDEUX: %u dessins laisses en place au lieu de partir du voisin, sur %u (image %u)", s_saved, s_looked, frame.index);
            if (best)
            {
                // The same model drawn twice at one place counts for one.
                for (auto s = std::lower_bound(m_seen.begin(), m_seen.end(), now); &*s != best; ++s)
                    if (!memcmp(s->worldView, best->worldView, 64))
                    {
                        best = &*s;
                        break;
                    }
                ++stats.matched;
                place.matched = true;
                m_claims.push_back({ closest, w.place, uint32_t(best - m_seen.data()), nearest });
            }
        }
    }
    // Two copies never start from the same one: slots that appear as the wheel opens started from the slot beside, and
    // overlapped it. The nearest takes it; the other has just appeared and stays where it is.
    std::stable_sort(m_claims.begin(), m_claims.end(), [](const Claim& x, const Claim& y) { return x.score < y.score; });
    m_claimed.assign(m_seen.size(), 0);
    for (const Claim& c : m_claims)
    {
        // Another view of the same object (another projection) is not another copy.
        if (m_claimed[c.seen] && m_places[m_claimed[c.seen] - 1].view == m_places[c.place].view && !(pf_gpu_old & 134217728))
            continue;
        if (!m_claimed[c.seen])
            m_claimed[c.seen] = c.place + 1;
        const Seen* best = &m_seen[c.seen];
        float (&before)[16] = m_places[c.place].before;
        // Turned by a lot: half way between two such matrices is not a turn, only the place is taken.
        // In a menu less is a lot: the light that shows the slot chosen goes from one to the next at once (22.5 degrees), and
        // was seen between the two.
        const float alike = pf_menu && !(pf_gpu_old & 1073741824) ? 0.915f : 0.75f;
        bool turned = false;
        float moved = c.nearest;
        for (int row = 0; row < 3 && !turned; ++row)
        {
            const float* a = best->worldView + row * 4;
            const float* b = before + row * 4;
            const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            const float aa = a[0] * a[0] + a[1] * a[1] + a[2] * a[2], bb = b[0] * b[0] + b[1] * b[1] + b[2] * b[2];
            turned = dot <= 0.0f || dot * dot < alike * aa * bb;
            moved += square(a[0] - b[0]) + square(a[1] - b[1]) + square(a[2] - b[2]);
        }
        if (turned && alike > 0.9f)      // another slot of the spiral, from its other end: it has just appeared
            continue;
        memcpy(turned ? before + 12 : before, turned ? best->worldView + 12 : best->worldView, turned ? 16 : 64);
        m_places[c.place].whole = !turned;
        moves = moves || moved > 1e-7f;
    }
    std::sort(m_seenNow.begin(), m_seenNow.end(), [](const Seen& x, const Seen& y) { return x < y || (!(y < x) && x.rank < y.rank); });
    m_seen.swap(m_seenNow);
    m_seenViews.swap(m_viewsNow);
    const auto restore = [&]
    {
        for (size_t k = m_moved.size(); k--;)       // backwards: the first copy kept is the frame's own
        {
            render::FixedVertexConstants& v = *reinterpret_cast<render::FixedVertexConstants*>(frame.constants + m_moved[k]);
            memcpy(v.wvp, &m_keptConstants[k * 18], 64);
            memcpy(v.texMatrix + 8, &m_keptConstants[k * 18 + 16], 8);
        }
    };
    // Thick smoke is as dear in both pictures: the one between goes at once, not when the chip is already late. Drawn once
    // for both (sameSmoke) it is not, and betweenFits judges.
    static const double thick = Config::getInt("smoke_between", 30);
    const bool once = !(pf_gpu_old & 32768) && m_smokeTargets[0].patch;
    m_smokeThick = thick > 0.0 && !once && !(pf_gpu_old & 512) && m_smokeOn && m_smokeScreens >= (m_smokeThick ? thick * 0.65 : thick);
    const bool room = mode == 2 || (!m_smokeThick && betweenFits());
    // Somebody who moves where they stand, before a camera that does not.
    for (uint32_t i = 0; i < frame.sceneCount && !moves && !cut; ++i)
        for (uint32_t n = 0; n < frame.scenes[i].drawCount && m_perPicture[i] && !moves; ++n)
        {
            const render::DrawCall& d = frame.draws[frame.scenes[i].firstDraw + n];
            moves = d.between && d.indices && d.count;
        }
    if (cut || !moves || m_moved.empty() || !room)
    {
        ++(cut ? stats.cuts : !moves || m_moved.empty() ? stats.still : stats.busy);
        return false;
    }
    m_smokePace = 0.0f;
    for (Place& place : m_places)       // before becomes the matrix of the picture between
    {
        float middle[16];
        for (int k = 0; k < 16; ++k)
            middle[k] = 0.5f * (place.before[k] + place.worldView[k]);
        product(middle, place.projection, place.before);
        if (!m_smokeWas && !m_smokeOn)
            continue;
        // How far things go on the screen from this picture to the frame's own: their middle and half a unit each way. A
        // little off the screen too: of a character walking past the camera only a foot is seen.
        float now[16];
        product(place.worldView, place.projection, now);
        for (int k = 0; k < 4; ++k)
        {
            float at[2][2];
            bool seen = true;
            for (int m = 0; m < 2 && seen; ++m)
            {
                const float* q = m ? now : place.before;
                float c[4];
                for (int n = 0; n < 4; ++n)
                    c[n] = q[12 + n] + (k ? 0.5f * q[(k - 1) * 4 + n] : 0.0f);
                seen = c[3] > 0.1f && std::fabs(c[0]) < c[3] * 4.0f && std::fabs(c[1]) < c[3] * 4.0f;
                if (seen)
                    at[m][0] = c[0] / c[3] * 480.0f, at[m][1] = c[1] / c[3] * 272.0f;
            }
            if (seen)
                m_smokePace = std::max(m_smokePace, square(at[1][0] - at[0][0]) + square(at[1][1] - at[0][1]));
        }
    }
    m_smokePace = std::sqrt(m_smokePace);
    for (size_t k = 0; k < m_moved.size(); ++k)
    {
        render::FixedVertexConstants& v = *reinterpret_cast<render::FixedVertexConstants*>(frame.constants + m_moved[k]);
        m_keptConstants.insert(m_keptConstants.end(), v.wvp, v.wvp + 16);
        m_keptConstants.insert(m_keptConstants.end(), v.texMatrix + 8, v.texMatrix + 10);
        memcpy(v.wvp, m_places[m_placeOf[k]].before, 64);
        v.texMatrix[8] += v.shadowStep[0];      // the third input is 1 for two coordinates (texPad)
        v.texMatrix[9] += v.shadowStep[1];
    }
    ++stats.drawn;
    m_keptDraws.assign(frame.draws, frame.draws + frame.drawCount);
    m_keptScenes.assign(frame.scenes, frame.scenes + frame.sceneCount);
    // Texts and characters that move come with their own vertices for this picture; the draws are put back after it.
    // A pose goes with its object's turn: the frame's own where that has the frame's own. m_moved is in the draws' order.
    size_t at = 0;
    if (!(pf_gpu_old & 1073741824))
        for (uint32_t i = 0; i < frame.sceneCount; ++i)
            for (uint32_t n = 0; n < frame.scenes[i].drawCount && m_perPicture[i]; ++n)
            {
                render::DrawCall& d = frame.draws[frame.scenes[i].firstDraw + n];
                if (at < m_moved.size() && m_moved[at] == d.vertexConstants)
                    ++at;
                const bool follows3d = at && m_moved[at - 1] == d.vertexConstants;
                if (!d.between || !d.count || (follows3d ? !m_places[m_placeOf[at - 1]].whole : d.indices != nullptr))
                    continue;
                // A texture thrown on it from a place of the frame's own (the iris on an eye) stays where it falls there.
                uint32_t stream = 0;
                const uint8_t apart = render::texApartLayout(d.state.layout, &stream);
                if (stream)
                {
                    d.state.layout = apart;
                    d.streams[stream - 1] = d.vertices;
                }
                d.vertices = static_cast<const uint8_t*>(d.vertices) + size_t(d.between) * render::layout(d.state.layout).stride;
            }
    m_picture = 1;
    drawFrame(frame, display, displaySync, false);
    waitRecorders();
    memcpy(static_cast<void*>(frame.draws), m_keptDraws.data(), m_keptDraws.size() * sizeof(render::DrawCall));
    memcpy(static_cast<void*>(frame.scenes), m_keptScenes.data(), m_keptScenes.size() * sizeof(render::Scene));
    restore();
    m_picture = 2;
    // debug_between=n: every n frames, two frames in a row, the picture between (1) and the frame's own (2) in files.
    static const uint32_t shownEvery = uint32_t(Config::getInt("debug_between", 0));
    if (shownEvery && frame.index % shownEvery < 2)
    {
        for (int pass = 1; pass < 3; ++pass)
        {
            if (pass == 2)
            {
                m_checking = true;
                drawFrame(frame, display, displaySync, false);
                waitRecorders();
                memcpy(static_cast<void*>(frame.draws), m_keptDraws.data(), m_keptDraws.size() * sizeof(render::DrawCall));
                memcpy(static_cast<void*>(frame.scenes), m_keptScenes.data(), m_keptScenes.size() * sizeof(render::Scene));
                m_checking = false;
                m_smokeDrawn = SmokeDrawn();
            }
            sceGxmFinish(m_context);
            char path[64];
            snprintf(path, sizeof(path), "ux0:data/bgevita/user/entre_%u_%d.bin", frame.index, pass);
            if (FILE* f = fopen(path, "wb"))
            {
                fwrite(sceGxmColorSurfaceGetData(display), 1, sceGxmColorSurfaceGetStrideInPixels(display) * 4 * 544, f);
                fclose(f);
            }
        }
        for (const Sought& w : m_sought)
            if (const Place& q = m_places[w.place]; !q.matched)
                logInfo("ENTRE: pas retrouve, %u sommets, modele %p, vue %u, a %.1f %.1f %.1f", w.what.count, w.what.indices, w.what.view,
                        q.worldView[12], q.worldView[13], q.worldView[14]);
        logInfo("ENTRE: image %u, dessins suivis %u, retrouves %u", frame.index, stats.followed, stats.matched);
    }
    // debug_gpu_once=n: every n frames the frame's own picture in files, with smoke drawn for it (1) and with that of the
    // picture between (2).
    static const uint32_t compared = uint32_t(Config::getInt("debug_gpu_once", 0));
    if (compared && frame.index % compared == 0 && m_smokeDrawn.frame == frame.index)
    {
        const int old = pf_gpu_old;
        m_checking = true;
        for (int pass = 2; pass > 0; --pass)        // shared first: the other draws over it
        {
            pf_gpu_old = pass == 2 ? old : old | 32768;
            drawFrame(frame, display, displaySync, false);
            waitRecorders();
            sceGxmFinish(m_context);
            memcpy(static_cast<void*>(frame.draws), m_keptDraws.data(), m_keptDraws.size() * sizeof(render::DrawCall));
            memcpy(static_cast<void*>(frame.scenes), m_keptScenes.data(), m_keptScenes.size() * sizeof(render::Scene));
            char path[64];
            snprintf(path, sizeof(path), "ux0:data/bgevita/user/fumee_%u_%d.bin", frame.index, pass);
            if (FILE* f = fopen(path, "wb"))
            {
                fwrite(sceGxmColorSurfaceGetData(display), 1, sceGxmColorSurfaceGetStrideInPixels(display) * 4 * 544, f);
                fclose(f);
            }
        }
        logInfo("FUMEE UNE FOIS: image %u, %.0f ecrans a 1/%u, %.0f pixels au plus, camera du decor : %.4f %.4f, %.3f %.3f %.3f m",
                frame.index, m_smokeScreens, m_smoke->part, m_smokePace, m_backs[0].back[0], m_backs[0].back[5], m_backs[0].back[12], m_backs[0].back[13],
                m_backs[0].back[14]);
        pf_gpu_old = old;
        m_checking = false;
        m_smokeDrawn = SmokeDrawn();
    }
    return true;
}

bool FrameRenderer::initSmoke(const SceGxmProgram* vertex, SceGxmShaderPatcherId vertexId, const SceGxmShaderPatcherId* depthIds,
                              SceGxmShaderPatcherId id, const unsigned int* depthUnits, unsigned int unit)
{
    const SceGxmProgramParameter* position = sceGxmProgramFindParameterByName(vertex, "aPosition");
    m_smokeStretch = sceGxmProgramFindParameterByName(vertex, "uStretch");
    if (!position || !m_smokeStretch)
        return false;
    SceGxmVertexAttribute a;
    memset(&a, 0, sizeof(a));
    a.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    a.componentCount = 2;
    a.regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(position));
    const SceGxmVertexStream stream = { 8, SCE_GXM_INDEX_SOURCE_INDEX_16BIT };
    SceGxmBlendInfo over;
    memset(&over, 0, sizeof(over));
    over.colorMask = uint8_t(SCE_GXM_COLOR_MASK_R | SCE_GXM_COLOR_MASK_G | SCE_GXM_COLOR_MASK_B);
    over.colorFunc = over.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    over.colorSrc = over.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    over.colorDst = over.alphaDst = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    if (sceGxmShaderPatcherCreateVertexProgram(m_patcher, vertexId, &a, 1, &stream, 1, &m_smokeVertex) < 0
        || sceGxmShaderPatcherCreateFragmentProgram(m_patcher, id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                    SCE_GXM_MULTISAMPLE_NONE, &over, vertex, &m_smokePut) < 0)
        return false;
    for (int k = 0; k < 2; ++k)
    {
        SmokeTarget& s = m_smokeTargets[k];
        if (k && Config::getInt("smoke_quarter", 75) <= 0)
            continue;                   // not asked for: no memory for it
        s.part = k ? 4 : 2;
        s.depthUnit = depthUnits[k];
        const uint16_t width = uint16_t(960 / s.part), height = uint16_t(544 / s.part);
        render::TextureDesc desc = { texture::FormatARGB8888, 1, false, true, width, height };
        s.depth = static_cast<Depth*>(createDepth(width, height));
        s.color = s.depth ? static_cast<Texture*>(createTexture(desc)) : nullptr;
        if (!s.color || sceGxmShaderPatcherCreateFragmentProgram(m_patcher, depthIds[k], SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                                 SCE_GXM_MULTISAMPLE_NONE, nullptr, vertex, &s.depths) < 0)
            return false;
        sceGxmTextureSetMinFilter(&s.color->texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&s.color->texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&s.color->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&s.color->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
        renderTarget(width, height);
    }
    // The run after the first (smoke_next): its own colour and depth; without the latter, the first one's, not stored.
    if (Config::getInt("smoke_next", 3) > 0)
    {
        render::TextureDesc desc = { texture::FormatARGB8888, 1, false, true, 480, 272 };
        m_smokeNext = m_smokeTargets[0];
        m_smokeNext.color = static_cast<Texture*>(createTexture(desc));
        if (Depth* own = m_smokeNext.color ? static_cast<Depth*>(createDepth(480, 272)) : nullptr)
            m_smokeNext.depth = own;
        if (m_smokeNext.color)
        {
            sceGxmTextureSetMinFilter(&m_smokeNext.color->texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&m_smokeNext.color->texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&m_smokeNext.color->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&m_smokeNext.color->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
        }
    }
    m_smokeCorners = m_depthQuad + 16;      // after the twelve of m_depthQuad, in the same mapped block
    static const float corners[8] = { -1.0f, 1.0f, 1.0f, 1.0f, -1.0f, -1.0f, 1.0f, -1.0f };
    memcpy(m_smokeCorners, corners, sizeof(corners));
    m_smokeUnit = unit;
    m_smoke = &m_smokeTargets[0];
    return true;
}

// Laid on the picture with an eye on the depth of both: around what stands before the smoke, the nearest in depth of the
// four small pixels, not their mix (smoke_f.cg, EDGES).
bool FrameRenderer::initSmokeEdges(SmokeTarget& s, const SceGxmProgram* vertex, SceGxmShaderPatcherId vertexId,
                                   const SceGxmProgram* fragment, SceGxmShaderPatcherId id)
{
    const SceGxmProgramParameter* position = sceGxmProgramFindParameterByName(vertex, "aPosition");
    static const char* const names[3] = { "uTex", "uDepth", "uFull" };
    for (int k = 0; k < 3; ++k)
    {
        const SceGxmProgramParameter* q = sceGxmProgramFindParameterByName(fragment, names[k]);
        if (!q || !position)
            return false;
        s.edgeUnits[k] = sceGxmProgramParameterGetResourceIndex(q);
    }
    SceGxmVertexAttribute a;
    memset(&a, 0, sizeof(a));
    a.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    a.componentCount = 2;
    a.regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(position));
    const SceGxmVertexStream stream = { 8, SCE_GXM_INDEX_SOURCE_INDEX_16BIT };
    SceGxmBlendInfo over;
    memset(&over, 0, sizeof(over));
    over.colorMask = uint8_t(SCE_GXM_COLOR_MASK_R | SCE_GXM_COLOR_MASK_G | SCE_GXM_COLOR_MASK_B);
    over.colorFunc = over.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    over.colorSrc = over.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    over.colorDst = over.alphaDst = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    return sceGxmShaderPatcherCreateVertexProgram(m_patcher, vertexId, &a, 1, &stream, 1, &s.edgeVertex) >= 0
           && sceGxmShaderPatcherCreateFragmentProgram(m_patcher, id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                       SCE_GXM_MULTISAMPLE_NONE, &over, vertex, &s.edges) >= 0;
}

// What tells where the edges are, and the programs that look for them only there; half the size alone.
bool FrameRenderer::initSmokeMask(const SceGxmProgram* vertex,
                                  const std::function<const SceGxmProgram*(const char*, SceGxmShaderPatcherId*)>& registerProgram)
{
    SmokeTarget& first = m_smokeTargets[0];
    const auto program = [&](const char* name, const SceGxmProgram* over, std::initializer_list<const char*> samplers, unsigned int* units) -> SceGxmFragmentProgram*
    {
        SceGxmShaderPatcherId id = nullptr;
        const SceGxmProgram* p = registerProgram(name, &id);
        if (!p)
            return nullptr;
        for (const char* s : samplers)
        {
            const SceGxmProgramParameter* q = sceGxmProgramFindParameterByName(p, s);
            if (!q)
                return nullptr;
            *units++ = sceGxmProgramParameterGetResourceIndex(q);
        }
        SceGxmBlendInfo blend;
        memset(&blend, 0, sizeof(blend));
        blend.colorMask = uint8_t(SCE_GXM_COLOR_MASK_R | SCE_GXM_COLOR_MASK_G | SCE_GXM_COLOR_MASK_B);
        blend.colorFunc = blend.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
        blend.colorSrc = blend.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
        blend.colorDst = blend.alphaDst = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
        SceGxmFragmentProgram* out = nullptr;
        return sceGxmShaderPatcherCreateFragmentProgram(m_patcher, id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                                                        over ? &blend : nullptr, over ? over : vertex, &out) >= 0 ? out : nullptr;
    };
    m_smokeLowProgram = program("smoke_low_f", nullptr, { "uTex" }, &m_smokeLowUnit);
    m_smokeMaskProgram = program("smoke_mask_f", nullptr, { "uTex", "uDepth" }, m_smokeMaskUnits);
    SceGxmShaderPatcherId plainId = nullptr;
    const SceGxmProgram* plain = registerProgram("smoke_plain_v", &plainId);
    const SceGxmProgramParameter* position = plain ? sceGxmProgramFindParameterByName(plain, "aPosition") : nullptr;
    if (!position)
        return false;
    SceGxmVertexAttribute a;
    memset(&a, 0, sizeof(a));
    a.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    a.componentCount = 2;
    a.regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(position));
    const SceGxmVertexStream stream = { 8, SCE_GXM_INDEX_SOURCE_INDEX_16BIT };
    if (sceGxmShaderPatcherCreateVertexProgram(m_patcher, plainId, &a, 1, &stream, 1, &m_smokePlainVertex) < 0)
        return false;
    m_smokePlainProgram = program("smoke_plain_f", plain, { "uTex", "uDepth" }, m_smokePlainUnits);
    if (!m_smokeLowProgram || !m_smokeMaskProgram || !m_smokePlainProgram)
        return false;
    render::TextureDesc desc = { texture::FormatARGB8888, 1, false, true, 240, 136 };
    for (SmokeTarget* s : { &first, &m_smokeNext })
    {
        if (!s->color || !s->edges)
            continue;
        s->mask = static_cast<Texture*>(createTexture(desc));
        if (!s->mask)
            return false;
        sceGxmTextureSetMinFilter(&s->mask->texture, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&s->mask->texture, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetUAddrMode(&s->mask->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&s->mask->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    }
    m_smokeStencil = static_cast<Depth*>(createDepth(960, 544));
    if (!m_smokeStencil || !m_smokeStencil->stencil)
        return false;
    m_smokeLow = static_cast<Depth*>(createDepth(480, 272));
    renderTarget(240, 136);
    return m_smokeLow != nullptr;
}

bool FrameRenderer::initSmokePatch(SmokeTarget& s, const SceGxmProgram* vertex, SceGxmShaderPatcherId vertexId,
                                   const SceGxmProgram* fragment, SceGxmShaderPatcherId id)
{
    const SceGxmProgramParameter* position = sceGxmProgramFindParameterByName(vertex, "aPosition");
    s.patchReach = sceGxmProgramFindParameterByName(vertex, "uReach");
    static const char* const names[3] = { "uTex", "uDepth", "uFull" };
    for (int k = 0; k < 3; ++k)
    {
        const SceGxmProgramParameter* q = sceGxmProgramFindParameterByName(fragment, names[k]);
        if (!q || !position || !s.patchReach)
            return false;
        s.patchUnits[k] = sceGxmProgramParameterGetResourceIndex(q);
    }
    const uint16_t width = uint16_t(960 / s.part), height = uint16_t(544 / s.part);
    render::TextureDesc desc = { texture::FormatARGB8888, 1, false, true, width, height };
    s.again = static_cast<Texture*>(createTexture(desc));
    if (s.part == 4 && !(s.againDepth = static_cast<Depth*>(createDepth(width, height))))
        return false;
    if (!s.again)
        return false;
    sceGxmTextureSetMinFilter(&s.again->texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&s.again->texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&s.again->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&s.again->texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    SceGxmVertexAttribute a;
    memset(&a, 0, sizeof(a));
    a.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    a.componentCount = 2;
    a.regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(position));
    const SceGxmVertexStream stream = { 8, SCE_GXM_INDEX_SOURCE_INDEX_16BIT };
    return sceGxmShaderPatcherCreateVertexProgram(m_patcher, vertexId, &a, 1, &stream, 1, &s.patchVertex) >= 0
           && sceGxmShaderPatcherCreateFragmentProgram(m_patcher, id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                       SCE_GXM_MULTISAMPLE_NONE, nullptr, vertex, &s.patch) >= 0;
}

// The smoke of the picture between serves the frame's own as it is: the game puts its particles in the space of the
// camera, so they stand at the same place in both pictures. One seen through a camera that moved is drawn again.
bool FrameRenderer::sameSmoke(const render::Frame& frame, uint32_t scene, const ScenePlan& p) const
{
    // Too far for the search around an edge (smoke_f.cg, PATCH): the shape of what has moved would be seen.
    if (m_picture != 2 || (pf_gpu_old & 32768) || !m_smoke->patch || m_smokePace > 16.0f)
        return false;
    // Still on the small target, and all of it.
    const SmokeDrawn now = { frame.index, scene, m_smoke->part, p.smokeCount, m_order[p.firstOrder + p.smokeFirst],
                             m_order[p.firstOrder + p.smokeFirst + p.smokeCount - 1] };
    if (memcmp(&now, &m_smokeDrawn, sizeof(now)))
    {
        static uint32_t refused = 0;
        if (m_smokeDrawn.frame == now.frame && ((pf_gpu_old & 2048) || refused++ < 20))
            logInfo("FUMEE REFAITE: image %u/%u, scene %u/%u, taille 1/%u 1/%u, dessins %u/%u, du %u au %u / du %u au %u", now.frame,
                    m_smokeDrawn.frame, now.scene, m_smokeDrawn.scene, now.part, m_smokeDrawn.part, now.count, m_smokeDrawn.count,
                    now.first, now.last, m_smokeDrawn.first, m_smokeDrawn.last);
        return false;
    }
    uint32_t still = render::NoConstants;
    for (uint32_t n = 0; n < p.smokeCount; ++n)
    {
        const render::DrawCall& d = frame.draws[m_order[p.firstOrder + p.smokeFirst + n]];
        if (d.vertexConstants == render::NoConstants)
            return false;
        const uint32_t view = reinterpret_cast<const render::FixedVertexConstants*>(frame.constants + d.vertexConstants)->view;
        if (view == still && n)
            continue;
        const auto b = std::find_if(m_backs.begin(), m_backs.end(), [view](const BackView& v) { return v.view == view; });
        if (view == render::NoConstants || b == m_backs.end())
            return false;
        for (int k = 0; k < 16; ++k)
            if (std::fabs(b->back[k] - (k % 5 ? 0.0f : 1.0f)) > 1e-6f)
                return false;
        still = view;
    }
    return true;
}

// Beside the picture with some room to spare: the picture between and the frame's own are not at quite the same place.
static bool beside(const render::Frame& frame, const render::DrawCall& d)
{
    const render::DrawState& s = d.state;
    const render::VertexLayout& l = render::layout(s.layout);
    const render::VertexElement* e = nullptr;
    for (uint32_t k = 0; k < l.count; ++k)
        if (l.elements[k].usage == render::UsagePosition && !l.elements[k].stream)
            e = &l.elements[k];
    if (!e || d.vertexConstants == render::NoConstants || d.count > 400
        || (s.vertexProgram != render::VpFixed && s.vertexProgram != render::VpFixedFog))
        return false;
    const float* c = frame.constants + d.vertexConstants;
    unsigned out = 31;      // left, right, under, over, behind: a side every vertex is past
    for (uint32_t k = 0; k < d.count && out; ++k)
    {
        const uint32_t v = d.indices ? d.indices[k] : k;
        float q[3];
        memcpy(q, static_cast<const uint8_t*>(d.vertices) + v * l.stride + e->offset, 12);
        const float x = q[0] * c[0] + q[1] * c[4] + q[2] * c[8] + c[12], y = q[0] * c[1] + q[1] * c[5] + q[2] * c[9] + c[13],
                    w = q[0] * c[3] + q[1] * c[7] + q[2] * c[11] + c[15], edge = 1.15f * std::fabs(w) + 0.05f;
        out &= (x < -edge ? 1u : 0u) | (x > edge ? 2u : 0u) | (y < -edge ? 4u : 0u) | (y > edge ? 8u : 0u) | (w < -0.05f ? 16u : 0u);
    }
    return out != 0;
}

// What a run of smoke goes on over: a halo that hides nothing, or what is not seen.
static bool passes(const render::Frame& frame, const render::DrawCall& d, bool after)
{
    const render::DrawState& s = d.state;
    const bool halo = after && s.blendEnable && ((s.srcBlend == 5 && (s.dstBlend == 6 || s.dstBlend == 2)) || (s.srcBlend == 2 && s.dstBlend == 2))
        && (s.colorMask == 7 || (s.colorMask == 0xf && s.lightened)) && !s.factorOutput && !s.alphaTest && s.depthEnable && !s.depthWrite
        && (s.depthFunc == 2 || s.depthFunc == 4) && s.vertexProgram == render::VpFixedFog && d.count <= 400
        && d.vertexConstants != render::NoConstants && !(s.textures[0] && s.textures[0]->desc.target);
    return halo || beside(frame, d);
}

static float seenArea(const float (&h)[3][4]);

// A sheet of mist: a mesh of few triangles whose few texels are stretched far enough to have no detail to lose.
// It covers; what adds light with such textures is a beam, with sides to keep sharp.
static bool isSheet(const render::DrawCall& d)
{
    const render::DrawState& s = d.state;
    return !s.alphaTest && s.dstBlend == 6 && (s.vertexProgram == render::VpFixed || s.vertexProgram == render::VpFixedFog)
        && (s.primitive == render::PrimitiveTriangles || s.primitive == render::PrimitiveStrip) && d.count <= 800 && s.textures[0]
        && s.textures[0]->desc.width <= 32 && s.textures[0]->desc.height <= 32;
}

// The lamps and beams found among sheets of mist, out of the run: they add light, are small and have sides to keep sharp.
// Each goes before the run or after it, where it has the fewer sheets on its wrong side. Of the same draws, the same order.
void FrameRenderer::lightsApart(const render::Frame& frame, ScenePlan& p)
{
    uint32_t* run = m_order.data() + p.firstOrder + p.smokeFirst;
    const auto lit = [&](uint32_t index) { const render::DrawCall& d = frame.draws[index]; return d.count && d.state.blendEnable && d.state.dstBlend == 2; };
    uint32_t sheets = 0, passed = 0;
    for (uint32_t n = 0; n < p.smokeCount; ++n)
        sheets += frame.draws[run[n]].count && isSheet(frame.draws[run[n]]);
    std::vector<uint32_t> before, kept, after;
    for (uint32_t n = 0; n < p.smokeCount; ++n)
    {
        if (lit(run[n]))
            (passed * 2 < sheets ? before : after).push_back(run[n]);
        else
        {
            passed += frame.draws[run[n]].count && isSheet(frame.draws[run[n]]);
            kept.push_back(run[n]);
        }
    }
    if (kept.empty())
        return;
    std::copy(before.begin(), before.end(), run);
    std::copy(kept.begin(), kept.end(), run + before.size());
    std::copy(after.begin(), after.end(), run + before.size() + kept.size());
    p.smokeFirst += uint32_t(before.size());
    p.smokeCount = uint32_t(kept.size());
}

// The longest-reaching run of blended sprites of a scene that hide nothing, when it covers the picture often enough.
void FrameRenderer::findSmoke(const render::Frame& frame, uint32_t scene)
{
    static const float least = float(Config::getInt("smoke_from", 5));
    const bool bridges = !(pf_gpu_old & 262144);
    const float from = bridges ? least : 14.0f, until = from * 0.65f;
    ScenePlan& p = m_plan[scene];
    const render::Scene& target = frame.scenes[scene];
    p.smokeFirst = p.smokeCount = p.nextFirst = p.nextCount = 0;
    if (!m_smoke || (pf_gpu_old & 256) || p.skipped || !p.depthUsed || p.width != 960 || p.height != 544 || p.scaleX != 1.0f
        || p.scaleY != 1.0f || !target.target.depth || target.target.depth->width != 960 || target.target.depth->height != 544)
        return;
    const uint32_t* order = m_order.data() + p.firstOrder;
    // The second picture of a frame has the same draws: what was found for the first.
    if (m_picture != 2)
        m_smokeKept.clear();
    for (const SmokeKept& k : m_smokeKept)
        if (k.frame == frame.index && k.scene == scene && k.orderCount == p.orderCount
            && (!k.count || (order[k.first] == k.firstDraw && order[k.first + k.count - 1] == k.lastDraw)))
        {
            p.smokeFirst = k.first;
            p.smokeCount = k.count;
            p.nextFirst = k.nextFirst;
            p.nextCount = k.nextCount;
            if (k.apart)
                lightsApart(frame, p);
            if (k.count)
                takeSmoke(frame, p, k.screens, k.quarter, k.sheets != 0);
            return;
        }
    SmokeKept kept = { frame.index, scene, p.orderCount, 0, 0, 0, 0, 0.0f, false };
    // Sheets of mist: meshes laid over one another at the height of the knees (setting mist_sheets).
    static const bool mist = Config::getInt("mist_sheets", 1) != 0;
    bool sheets = mist && bridges && !m_sheetsOff && m_smokeTargets[0].edges;
    const auto keep = [&]
    {
        if (m_picture == 1)
            m_smokeKept.push_back(kept);
    };
    float best = 0.0f, area = 0.0f, more = 0.0f;       // more: what the way before (16777216) left out
    const bool clipped = !(pf_gpu_old & 16777216);
    // Far from enough smoke in the picture before: one quad in 16, another one each time, and all as usual when that is no
    // longer far. The vertices are slow to read for the processor.
    bool few = m_smokeFar;
    uint32_t start = 0, runFirst = 0, runCount = 0;         // looked for from start on
    const auto scan = [&]
    {
    best = area = more = 0.0f;
    runFirst = runCount = 0;
    uint32_t written = 0;       // the last mark an opaque draw has left so far: what comes before it is hidden by it in places
    uint32_t first = 0;
    m_smokeAreas.assign(p.orderCount, 0.0f);
    for (uint32_t n = 0; n < p.orderCount; ++n)
    {
        if (m_marks[order[n]] != 0xffff && (m_marks[order[n]] & 0x100))
            written = std::max(written, uint32_t(m_marks[order[n]] & 0xff));
        if (n < start)
        {
            first = n + 1;
            continue;
        }
        const render::DrawCall& d = frame.draws[order[n]];
        const render::DrawState& s = d.state;
        if (!d.count)
            continue;
        const uint32_t mark = m_marks[order[n]];
        const bool blended = s.blendEnable && ((s.srcBlend == 5 && (s.dstBlend == 6 || s.dstBlend == 2)) || (s.srcBlend == 2 && s.dstBlend == 2))
            && (s.colorMask == 7 || (s.colorMask == 0xf && s.lightened)) && !s.factorOutput && s.depthEnable && !s.depthWrite && (s.depthFunc == 2 || s.depthFunc == 4)
            && d.vertexConstants != render::NoConstants && (mark == 0xffff || (mark & 0xff) >= written);
        const bool quad = s.vertexProgram == render::VpFixedFog && s.primitive == render::PrimitiveTriangles && !d.indices;
        const bool sheet = sheets && !quad && blended && isSheet(d);
        bool sprite = blended && (quad || sheet);
        for (const render::TextureStorage* t : s.textures)
            sprite = sprite && !(t && t->desc.target);
        if (sprite)
        {
            const render::Viewport& v = frame.viewports[d.viewport];
            sprite = v.x == 0 && v.y == 0 && v.width == 960 && v.height >= 543 && v.height <= 544;
            if (first < n && frame.draws[order[first]].count)
                sprite = sprite && d.viewport == frame.draws[order[first]].viewport;
        }
        const render::VertexLayout& l = render::layout(s.layout);
        const render::VertexElement* e = nullptr;
        for (uint32_t k = 0; k < l.count && sprite; ++k)
            if (l.elements[k].usage == render::UsagePosition && !l.elements[k].stream)
                e = &l.elements[k];
        if (!sprite && bridges && area > 0.0f && d.viewport == frame.draws[order[first]].viewport && passes(frame, d, mark == 0xffff || (mark & 0xff) >= written))
            continue;       // stays in the run, on the small target if it is seen at all
        if (!sprite || !e)
        {
            first = n + 1;
            area = 0.0f;
            continue;
        }
        const float* c = frame.constants + d.vertexConstants;
        if (sheet)
        {   // one triangle in four
            const bool strip = s.primitive == render::PrimitiveStrip;
            const uint32_t triangles = strip ? std::max(2u, uint32_t(d.count)) - 2 : uint32_t(d.count) / 3, apart = triangles > 32 ? 4 : 1;
            float seen = 0.0f;
            uint32_t looked = 0;
            for (uint32_t t = 0; t < triangles; t += apart, ++looked)
            {
                float h[3][4];
                for (uint32_t k = 0; k < 3; ++k)
                {
                    const uint32_t at = strip ? t + k : t * 3 + k;
                    float q[3];
                    memcpy(q, static_cast<const uint8_t*>(d.vertices) + (d.indices ? d.indices[at] : at) * l.stride + e->offset, 12);
                    for (int j = 0; j < 4; ++j)
                        h[k][j] = q[0] * c[j] + q[1] * c[4 + j] + q[2] * c[8 + j] + c[12 + j];
                }
                seen += seenArea(h);
            }
            m_smokeAreas[n] = looked ? seen * triangles / looked : 0.0f;
            area += m_smokeAreas[n];
            if (area > best)
            {
                best = area;
                runFirst = first;
                runCount = n + 1 - first;
            }
            continue;
        }
        // One triangle of each quad, of one quad in four where there are many.
        const uint32_t quads = std::max(1u, uint32_t(d.count) / 6), stride = few ? std::min(16u, quads) : d.count > 192 ? 4 : 1;
        const uint32_t step = stride * 6;
        float sum = 0.0f, missed = 0.0f;
        uint32_t read = 0;
        for (uint32_t v = few ? frame.index % stride * 6 : 0; v + 3 <= d.count; v += step, ++read)
        {
            float x[3], y[3], h[3][4];
            bool front = true, inside = true;
            for (uint32_t k = 0; k < 3; ++k)
            {
                float q[3];
                memcpy(q, static_cast<const uint8_t*>(d.vertices) + (v + k) * l.stride + e->offset, 12);
                const float w = q[0] * c[3] + q[1] * c[7] + q[2] * c[11] + c[15];
                h[k][0] = q[0] * c[0] + q[1] * c[4] + q[2] * c[8] + c[12];
                h[k][1] = q[0] * c[1] + q[1] * c[5] + q[2] * c[9] + c[13];
                h[k][2] = 0.0f;
                h[k][3] = w;
                front = front && w > 0.05f;
                inside = inside && std::fabs(h[k][0]) <= w && std::fabs(h[k][1]) <= w;
                const float i = front ? 1.0f / w : 0.0f;
                x[k] = std::min(1.0f, std::max(-1.0f, h[k][0] * i));
                y[k] = std::min(1.0f, std::max(-1.0f, h[k][1] * i));
            }
            const float flat = front ? std::fabs((x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0])) : 0.0f;
            if ((front && inside) || !clipped)
            {
                sum += flat;
                continue;
            }
            // Smoke the view is in: cut by the sides of the picture and by what is behind, each half on its own.
            float seen = seenArea(h);
            if (v + 6 <= d.count)
            {
                for (uint32_t k = 0; k < 3; ++k)
                {
                    float q[3];
                    memcpy(q, static_cast<const uint8_t*>(d.vertices) + (v + 3 + k) * l.stride + e->offset, 12);
                    for (int j = 0; j < 4; ++j)
                        h[k][j] = q[0] * c[j] + q[1] * c[4 + j] + q[2] * c[8 + j] + c[12 + j];
                }
                seen += seenArea(h);
            }
            sum += seen * 4.0f;
            missed += seen * 4.0f - flat;
        }
        m_smokeAreas[n] = sum * (few ? float(quads) / std::max(1u, read) : float(stride)) / 4.0f;   // the picture: 4; a quad: twice half the product
        more += missed * (few ? float(quads) / std::max(1u, read) : float(stride)) / 4.0f;
        area += m_smokeAreas[n];
        if (area > best)
        {
            best = area;
            runFirst = first;
            runCount = n + 1 - first;
        }
    }
    };
    scan();
    if (few && best >= from * 0.35f)
    {
        few = false;
        scan();
    }
    const bool far = best < from * 0.35f;
    p.smokeFirst = runFirst;
    p.smokeCount = runCount;
    if (p.orderCount > 16)              // the scenes with something in them
        m_smokeFar = far;
    if (best < (m_smokeWas ? until : from))
    {
        p.smokeCount = 0;
        keep();
        return;
    }
    // Light added to the picture stops at white there, not apart from it: what comes before and after the smoke is left
    // on the picture while it is small.
    const auto light = [&](uint32_t n) { return !frame.draws[order[n]].count || frame.draws[order[n]].state.dstBlend == 2; };
    const auto trim = [&](uint32_t& first, uint32_t& count)
    {
        for (float left = 1.0f; count > 1 && light(first) && (left -= m_smokeAreas[first]) > 0.0f;)
            ++first, --count;
        for (float left = 1.0f; count > 1 && light(first + count - 1) && (left -= m_smokeAreas[first + count - 1]) > 0.0f;)
            --count;
    };
    trim(p.smokeFirst, p.smokeCount);
    // From smoke_quarter screens on: a quarter of the width and height.
    static const float asked = float(Config::getInt("smoke_quarter", 75));
    const float quarter = pf_gpu_old & 1024 ? 0.0f : asked;
    kept.first = p.smokeFirst;
    kept.count = p.smokeCount;
    kept.firstDraw = order[p.smokeFirst];
    kept.lastDraw = order[p.smokeFirst + p.smokeCount - 1];
    kept.screens = best;
    float mistScreens = 0.0f;
    for (uint32_t n = 0; n < p.smokeCount && sheets; ++n)
        if (frame.draws[order[p.smokeFirst + n]].count && isSheet(frame.draws[order[p.smokeFirst + n]]))
            ++kept.sheets, mistScreens += m_smokeAreas[p.smokeFirst + n];
    if (mistScreens < 1.0f)     // hardly seen: laid as smoke is
        kept.sheets = 0;
    // Laid with an eye on the edges, a whole picture of a long program: not for a thin mist.
    static const float mistFrom = float(Config::getInt("mist_from", 9));
    if (mistScreens > best * 0.5f && best < (m_smokeWas ? mistFrom * 0.65f : mistFrom))
    {
        kept = SmokeKept{ frame.index, scene, p.orderCount, 0, 0, 0, 0, 0.0f, false };
        p.smokeCount = 0;
        keep();
        return;
    }
    if (kept.sheets && !m_checking && m_sheetFrames++ % 300 == 0)
        logInfo("gxm: %.1f screens of mist in %u sheets, of %.1f (frame %u, scene %u, %u draws from %u of %u)", mistScreens, kept.sheets, best,
                frame.index, scene, p.smokeCount, p.smokeFirst, p.orderCount);
    std::vector<float> apartAreas;      // the areas of the run: the next search clears them
    if (kept.sheets)
        apartAreas.assign(m_smokeAreas.begin() + p.smokeFirst, m_smokeAreas.begin() + p.smokeFirst + p.smokeCount);
    sheets = false;             // the second run is laid without an eye on the edges
    // A quarter of the size is too coarse for what stands in the mist: Jade, the guards.
    kept.quarter = !kept.sheets && m_smokeTargets[1].color && quarter > 0.0f && best >= (m_smokeQuarterWas ? quarter * 0.8f : quarter);
    // Another run after it, drawn in the same break of the scene.
    static const float next = float(Config::getInt("smoke_next", 3));
    const float screens = best;
    if (!m_checking && more > 1.0f)
    {
        m_smokeNear = true;
        if (m_smokeNearFrames++ % 100 == 0)
            logInfo("gxm: smoke at the view: %.1f screens, %.1f of them not counted before (frame %u, scene %u)", best, more, frame.index, scene);
    }
    if (m_smokeNext.color && bridges && !(pf_gpu_old & 4194304))
    {
        start = p.smokeFirst + p.smokeCount;        // before lightsApart: what it takes out is not looked at again
        few = false;
        scan();
        if (runCount && best >= (m_smokeNextWas ? next * 0.65f : next))
        {
            trim(runFirst, runCount);
            kept.nextFirst = p.nextFirst = runFirst;
            kept.nextCount = p.nextCount = runCount;
            if (!m_checking && m_smokeNextFrames++ % 300 == 0)
                logInfo("gxm: %.1f more screens of smoke at 1/2 size (frame %u, scene %u, %u draws of %u, from %u)", best, frame.index, scene,
                        runCount, p.orderCount, runFirst);
        }
        if (!m_checking)
            m_smokeNextOn = m_smokeNextOn || p.nextCount;
    }
    if (kept.sheets)
    {   // not where so much light is added that it is worth its half size
        float lights = 0.0f;
        for (uint32_t n = 0; n < p.smokeCount; ++n)
            if (frame.draws[order[p.smokeFirst + n]].count && frame.draws[order[p.smokeFirst + n]].state.dstBlend == 2)
                lights += apartAreas[n];
        kept.apart = lights < 3.0f;
    }
    keep();
    if (kept.apart)
        lightsApart(frame, p);
    takeSmoke(frame, p, screens, kept.quarter, kept.sheets != 0);
}

void FrameRenderer::takeSmoke(const render::Frame& frame, const ScenePlan& p, float screens, bool quarter, bool sheets)
{
    m_smokeSheets = sheets;
    const uint32_t* order = m_order.data() + p.firstOrder;
    for (uint32_t n = 0; n < p.smokeCount + p.nextCount; ++n)
    {
        const uint32_t index = order[n < p.smokeCount ? p.smokeFirst + n : p.nextFirst + n - p.smokeCount];
        if (!frame.draws[index].count)
            continue;
        if (frame.draws[index].state.depthWrite || !frame.draws[index].state.blendEnable)
        {
            frame.draws[index].count = 0;       // passes(): not seen
            continue;
        }
        onSmallTarget(frame, index);
    }
    m_smoke = &m_smokeTargets[quarter];
    m_smokeScreens = screens;
    if (!m_checking)
    {
        m_smokeOn = true;
        m_sheetOn = m_sheetOn || sheets;
        m_smokeQuarter = m_smoke->part == 4;
    }
}

// One blended draw made ready for the small target: its alpha keeps what is left of the picture.
void FrameRenderer::onSmallTarget(const render::Frame& frame, uint32_t index)
{
    m_marks[index] = 0xffff;
    // Texel times colour in the fog: the fog worked out per vertex (ff_haze_v, ff_haze_f), a third of the program.
    if (!(pf_gpu_old & 8192) && frame.draws[index].state.fragmentProgram == render::FpFixedModulateFog
        && !frame.draws[index].state.alphaTest && unscaled(frame, frame.draws[index]))
    {
        frame.draws[index].state.vertexProgram = render::VpFixedHaze;
        frame.draws[index].state.fragmentProgram = render::FpFixedHaze;
        m_programs[index].vertex = vertexProgram(render::VpFixedHaze, frame.draws[index].state.layout);
        m_programs[index].haze = false;
        m_programs[index].near = 0;
    }
    render::DrawState s = frame.draws[index].state;
    if (m_programs[index].near)
        s.vertexProgram = m_programs[index].near;
    s.colorMask = 0xf;
    s.dstBlend |= 0x80;
    m_programs[index].fragment = fragmentProgram(s);
}

// Of a triangle in clip space, what is on the picture, in screens.
static float seenArea(const float (&h)[3][4])
{
    float a[9][4], b[9][4];
    memcpy(a, h, sizeof(h));
    uint32_t count = 3;
    for (int side = 0; side < 5 && count; ++side)
    {
        const auto past = [side](const float* v)
        {
            return side == 0 ? v[3] - 0.05f : side == 1 ? v[3] - v[0] : side == 2 ? v[3] + v[0] : side == 3 ? v[3] - v[1] : v[3] + v[1];
        };
        uint32_t out = 0;
        for (uint32_t k = 0; k < count; ++k)
        {
            const float* v = a[k];
            const float* w = a[(k + 1) % count];
            const float at = past(v), to = past(w);
            if (at >= 0.0f)
                memcpy(b[out++], v, sizeof(b[0]));
            if ((at >= 0.0f) != (to >= 0.0f))
            {
                const float t = at / (at - to);
                for (int j = 0; j < 4; ++j)
                    b[out][j] = v[j] + (w[j] - v[j]) * t;
                ++out;
            }
        }
        count = out;
        memcpy(a, b, sizeof(a));
    }
    float sum = 0.0f;
    for (uint32_t k = 0; k < count; ++k)
    {
        const float* v = a[k];
        const float* w = a[(k + 1) % count];
        sum += (v[0] * w[1] - w[0] * v[1]) / (v[3] * w[3]);
    }
    return std::fabs(sum) / 8.0f;       // twice the area, of a picture of 4
}

// The run of light laid over everything that covers the picture most, when it does so often enough. After findSmoke; in a
// scene that has smoke, only what comes after it.
void FrameRenderer::findLight(const render::Frame& frame, uint32_t scene)
{
    static const float from = float(Config::getInt("light_from", 4));
    ScenePlan& p = m_plan[scene];
    p.lightFirst = p.lightCount = 0;
    const render::Scene& target = frame.scenes[scene];
    if (m_picture != 2 && !scene)
        m_lightKept.clear();
    if (!m_smoke || from <= 0.0f || (pf_gpu_old & (256 | 2097152)) || p.skipped || p.width != 960 || p.height != 544
        || p.scaleX != 1.0f || p.scaleY != 1.0f || !target.target.depth || target.target.depth->width != 960
        || target.target.depth->height != 544)
        return;
    const uint32_t* order = m_order.data() + p.firstOrder;
    uint32_t bestFirst = 0, bestCount = 0;
    const LightKept* known = nullptr;
    if (m_picture == 2)
        for (const LightKept& k : m_lightKept)
            if (k.frame == frame.index && k.scene == scene && k.orderCount == p.orderCount)
                known = &k;
    if (known)
    {
        bestFirst = known->first;
        bestCount = known->count;
    }
    else
    {
        float best = 0.0f, area = 0.0f;
        uint32_t written = 0, first = 0;        // written: as in findSmoke
        for (uint32_t n = 0; n < p.orderCount; ++n)
        {
            const uint32_t mark = m_marks[order[n]];
            if (mark != 0xffff && (mark & 0x100))
                written = std::max(written, mark & 0xffu);
            const render::DrawCall& d = frame.draws[order[n]];
            const render::DrawState& s = d.state;
            if (!d.count)
                continue;
            bool light = n >= std::max(p.smokeFirst + p.smokeCount, p.nextFirst + p.nextCount) && s.blendEnable && s.srcBlend == 2 && s.dstBlend == 2 && (s.colorMask == 7 || (s.colorMask == 0xf && s.lightened))
                && !s.factorOutput && !s.alphaTest && !s.depthEnable && s.vertexProgram == render::VpFixedFog
                && s.primitive == render::PrimitiveTriangles && !d.indices && d.count <= 768 && d.vertexConstants != render::NoConstants
                && (mark == 0xffff || (mark & 0xff) >= written);
            for (const render::TextureStorage* t : s.textures)
                light = light && !(t && t->desc.target);
            if (light)
            {
                const render::Viewport& v = frame.viewports[d.viewport];
                light = v.x == 0 && v.y == 0 && v.width == 960 && v.height >= 543 && v.height <= 544
                    && (area <= 0.0f || d.viewport == frame.draws[order[first]].viewport);
            }
            const render::VertexLayout& l = render::layout(s.layout);
            const render::VertexElement* e = nullptr;
            for (uint32_t k = 0; k < l.count && light; ++k)
                if (l.elements[k].usage == render::UsagePosition && !l.elements[k].stream)
                    e = &l.elements[k];
            if (!light || !e)
            {
                first = n + 1;
                area = 0.0f;
                continue;
            }
            if (area <= 0.0f)
                first = n;
            const float* c = frame.constants + d.vertexConstants;
            float sum = 0.0f;
            for (uint32_t v = 0; v + 3 <= d.count; v += 3)
            {
                float h[3][4];
                for (uint32_t k = 0; k < 3; ++k)
                {
                    float q[3];
                    memcpy(q, static_cast<const uint8_t*>(d.vertices) + (v + k) * l.stride + e->offset, 12);
                    for (int j = 0; j < 4; ++j)
                        h[k][j] = q[0] * c[j] + q[1] * c[4 + j] + q[2] * c[8 + j] + c[12 + j];
                }
                sum += seenArea(h);
            }
            area += s.cullMode == 1 ? sum : 0.5f * sum;
            if (area > best)
            {
                best = area;
                bestFirst = first;
                bestCount = n + 1 - first;
            }
        }
        // Light takes the small target from the smoke, which is then drawn again for the second picture of the frame.
        if (best < (m_lightWas ? from * 0.65f : from) || (p.smokeCount && m_smoke == &m_smokeTargets[0] && m_smokeScreens > best * 4.0f))
            bestCount = 0;
        if (m_picture == 1)
            m_lightKept.push_back(LightKept{ frame.index, scene, p.orderCount, bestFirst, bestCount });
        if (bestCount && !m_checking && m_rayFrames++ % 300 == 0)
            logInfo("gxm: %.1f screens of light at 1/2 size (frame %u, scene %u, %u draws of %u, from %u)", best, frame.index, scene,
                    bestCount, p.orderCount, bestFirst);
    }
    if (!bestCount)
        return;
    p.lightFirst = bestFirst;
    p.lightCount = bestCount;
    if (!m_checking)
        m_lightOn = true;
    for (uint32_t n = 0; n < bestCount; ++n)
        if (frame.draws[order[bestFirst + n]].count)
            onSmallTarget(frame, order[bestFirst + n]);
}

void FrameRenderer::smokeQuad(SceGxmFragmentProgram* program, unsigned int unit, const SceGxmTexture& texture, uint32_t width,
                              uint32_t height, bool depths, float stretch, SceGxmVertexProgram* vertex,
                              const SceGxmProgramParameter* reach)
{
    sceGxmSetPrecomputedVertexState(m_context, nullptr);
    sceGxmSetPrecomputedFragmentState(m_context, nullptr);
    sceGxmSetViewportEnable(m_context, SCE_GXM_VIEWPORT_ENABLED);
    sceGxmSetViewport(m_context, 0.5f * width, 0.5f * width, 0.5f * height, -0.5f * height, 0.5f, 0.5f);
    regionClip(m_context, width, height);
    sceGxmSetTwoSidedEnable(m_context, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(m_context, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(m_context, depths ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetFrontDepthBias(m_context, 0, 0);
    sceGxmSetFrontStencilFunc(m_context, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP,
                              SCE_GXM_STENCIL_OP_KEEP, 0xff, 0xff);
    if (m_quadStencil)
    {   // the highest bit, which layerScene and its marks leave alone
        sceGxmSetFrontStencilFunc(m_context, m_quadStencil == 1 ? SCE_GXM_STENCIL_FUNC_ALWAYS : SCE_GXM_STENCIL_FUNC_EQUAL,
                                  SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP,
                                  m_quadStencil == 1 ? SCE_GXM_STENCIL_OP_REPLACE : SCE_GXM_STENCIL_OP_KEEP, 0x80, 0x80);
        sceGxmSetFrontStencilRef(m_context, m_quadStencil == 1 ? 0x80u : 0u);
    }
    sceGxmSetCullMode(m_context, SCE_GXM_CULL_NONE);
    sceGxmSetVertexProgram(m_context, vertex ? vertex : m_smokeVertex);
    sceGxmSetFragmentProgram(m_context, program);
    void* buffer = nullptr;
    if (!vertex || reach)
        sceGxmReserveVertexDefaultUniformBuffer(m_context, &buffer);
    const float part[2] = { reach ? stretch : 1.0f, stretch };
    if (buffer)
        sceGxmSetUniformDataF(buffer, reach ? reach : m_smokeStretch, 0, 2, part);
    sceGxmSetFragmentTexture(m_context, unit, &texture);
    sceGxmSetVertexStream(m_context, 0, m_smokeCorners);
    sceGxmDraw(m_context, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, SCE_GXM_INDEX_FORMAT_U16, m_sequence, 4);
}

// The small target's smoke, drawn for the picture between, for the frame's own (sameSmoke): what hides it has moved since. Not
// on the picture itself: that took the chip 26 ms (measured on the console), three times what drawing the smoke again does.
void FrameRenderer::patchSmoke(const Depth* depth)
{
    SmokeTarget& s = *m_smoke;
    const uint32_t width = 960 / s.part, height = 544 / s.part;
    SceGxmDepthStencilSurface surface;
    if (s.againDepth)
    {
        surface = s.againDepth->surface;
        sceGxmDepthStencilSurfaceSetBackgroundDepth(&surface, 1.0f);
        sceGxmDepthStencilSurfaceSetForceLoadMode(&surface, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
        sceGxmDepthStencilSurfaceSetForceStoreMode(&surface, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
    }
    sceGxmBeginScene(m_context, 0, renderTarget(width, height), nullptr, nullptr, nullptr, &s.again->surfaces[0],
                     s.againDepth ? &surface : nullptr);
    SceGxmTexture depths[2];
    sceGxmTextureInitTiled(&depths[0], s.depth->data, SCE_GXM_TEXTURE_FORMAT_F32M_R, alignUp(width, SCE_GXM_TILE_SIZEX),
                           alignUp(height, SCE_GXM_TILE_SIZEY), 1);
    sceGxmTextureInitTiled(&depths[1], depth->data, SCE_GXM_TEXTURE_FORMAT_F32M_R, 960, 544, 1);
    for (int k = 0; k < 2; ++k)
    {
        sceGxmTextureSetMinFilter(&depths[k], SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&depths[k], SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetUAddrMode(&depths[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&depths[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmSetFragmentTexture(m_context, s.patchUnits[1 + k], &depths[k]);
    }
    SceGxmTexture smoke = s.color->texture;
    sceGxmTextureSetMinFilter(&smoke, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&smoke, SCE_GXM_TEXTURE_FILTER_POINT);
    // Past what can have moved, and whole small pixels.
    const float reach = std::floor(m_smokePace / s.part) + 2.0f;
    smokeQuad(s.patch, s.patchUnits[0], smoke, width, height, s.againDepth != nullptr, reach, s.patchVertex, s.patchReach);
    endPart(m_context, width, height, s.againDepth != nullptr, 1);
}

int FrameRenderer::quickSmoke() const
{
    static const int clock = Config::getInt("smoke_clock", 0);
    return m_smokeLow && m_smoke->mask && m_smoke->part == 2 && !m_layingLight && smokeEdges() ? (!clock ? 1 : m_checking ? s_clockForce : clockMode()) : 0;
}

// Where the run that was just drawn has edges.
void FrameRenderer::maskSmoke()
{
    sceGxmBeginScene(m_context, 0, renderTarget(240, 136), nullptr, nullptr, nullptr, &m_smoke->mask->surfaces[0], nullptr);
    SceGxmTexture depths[2];
    for (int k = 0; k < 2; ++k)
    {
        sceGxmTextureInitTiled(&depths[k], (k ? m_smoke->depth : m_smokeLow)->data, SCE_GXM_TEXTURE_FORMAT_F32M_R, 480, 288, 1);
        sceGxmTextureSetMinFilter(&depths[k], SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&depths[k], SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetUAddrMode(&depths[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&depths[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
    }
    sceGxmSetFragmentTexture(m_context, m_smokeMaskUnits[1], &depths[1]);
    smokeQuad(m_smokeMaskProgram, m_smokeMaskUnits[0], depths[0], 240, 136, false, 1.0f);
    endPart(m_context, 240, 136, false, 1);
}

// The picture of a frame laid in each of the three ways, in files: to compare them as the console draws them.
void FrameRenderer::clockShots(const render::Frame& frame, const SceGxmColorSurface* display, SceGxmSyncObject* displaySync, bool stretchDirect)
{
    static uint32_t s_mist = 0, s_shots = 0;
    static const uint32_t most = uint32_t(Config::getInt("smoke_shots", 9));
    static const bool clock = Config::getInt("smoke_clock", 0) != 0;
    if (!clock || s_shots >= most || !m_sheetOn || ++s_mist % 220 || !frame.sceneCount || frame.width != 960 || frame.height != 544)
        return;
    ++s_shots;
    std::vector<uint8_t> first;
    uint32_t alone = 0;         // pixels that change with nothing else changed: the picture reads the one before
    const std::vector<render::DrawCall> draws(frame.draws, frame.draws + frame.drawCount);
    const std::vector<render::Scene> scenes(frame.scenes, frame.scenes + frame.sceneCount);
    m_checking = true;
    for (int way = 0; way < 4; ++way)
    {
        s_clockForce = way % 3;
        drawFrame(frame, display, displaySync, stretchDirect);
        waitRecorders();
        sceGxmFinish(m_context);
        memcpy(static_cast<void*>(frame.draws), draws.data(), draws.size() * sizeof(render::DrawCall));
        memcpy(static_cast<void*>(frame.scenes), scenes.data(), scenes.size() * sizeof(render::Scene));
        char path[64];
        snprintf(path, sizeof(path), "ux0:data/bgevita/user/pose_%u_%d.bin", s_shots, way);
        const size_t size = size_t(sceGxmColorSurfaceGetStrideInPixels(display)) * 4 * 544;
        std::vector<uint8_t> copy(size);
        memcpy(copy.data(), sceGxmColorSurfaceGetData(display), size);
        if (way == 3)
        {
            for (size_t k = 0; k < size; k += 4)
                alone += (*reinterpret_cast<const uint32_t*>(&copy[k]) & 0xffffff) != (*reinterpret_cast<const uint32_t*>(&first[k]) & 0xffffff);
            break;
        }
        if (!way)
            first = copy;
        if (FILE* f = fopen(path, "wb"))
        {
            fwrite(copy.data(), 1, size, f);
            if (way == 1 && m_smokeTargets[0].mask)
                fwrite(m_smokeTargets[0].mask->data, 1, 240 * 136 * 4, f);
            if (way == 1 && m_smokeNext.mask)
                fwrite(m_smokeNext.mask->data, 1, 240 * 136 * 4, f);
            fclose(f);
        }
    }
    m_checking = false;
    s_clockForce = 0;
    logInfo("CHRONO: images %u de l'image %u, %u pixels changent seuls", s_shots, frame.index, alone);
}

// What is on the small target, over the picture; depth: the picture's. moved: what patchSmoke made.
void FrameRenderer::putSmoke(const Depth* depth, bool moved)
{
    // The rows under a view of 543 are not on the small target: read up to its last whole row, held after that.
    const uint32_t height = 544 / m_smoke->part, rows = 543 / m_smoke->part;
    SceGxmTexture smoke = (moved ? m_smoke->again : m_smoke->color)->texture;
    sceGxmTextureSetHeight(&smoke, rows);
    int quick = moved ? 0 : quickSmoke();
    if (quick == 1 && (!m_stencilThere || (m_stencilKept && m_stencilLaid == m_stencilKept)))
        quick = 0;
    if (quick == 1 && m_stencilKept)
        m_stencilLaid = m_stencilKept;
    static const bool clock = Config::getInt("smoke_clock", 0) != 0;
    if (clock && !m_checking && !moved && !m_layingNext && smokeEdges())
        s_clockDrew = true;
    if (quick == 1)
    {
        sceGxmSetFragmentTexture(m_context, m_smokePlainUnits[1], &m_maskNow[m_layingNext]->texture);
        m_quadStencil = 1;
        smokeQuad(m_smokePlainProgram, m_smokePlainUnits[0], smoke, 960, 544, false, 1.0f, m_smokePlainVertex);
        m_quadStencil = 2;          // and the rest as always
    }
    if (quick == 2 || !smokeEdges())
    {
        smokeQuad(m_smokePut, m_smokeUnit, smoke, 960, 544, false, float(height) / rows);
        return;
    }
    const bool shorter = m_smoke->shortEdges && !(pf_gpu_old & 8192);
    const unsigned int* units = shorter ? m_smoke->shortUnits : m_smoke->edgeUnits;
    if (m_checking && !m_layingNext)
    {
        m_laidDepths[0] = m_smoke->depth->data;
        m_laidDepths[1] = depth->data;
        m_laidColour = m_smoke->color->data;
    }
    SceGxmTexture depths[2];
    sceGxmTextureInitTiled(&depths[0], (moved && m_smoke->againDepth ? m_smoke->againDepth : m_smoke->depth)->data, SCE_GXM_TEXTURE_FORMAT_F32M_R, alignUp(960 / m_smoke->part, SCE_GXM_TILE_SIZEX),
                           alignUp(height, SCE_GXM_TILE_SIZEY), 1);
    sceGxmTextureInitTiled(&depths[1], depth->data, SCE_GXM_TEXTURE_FORMAT_F32M_R, 960, 544, 1);
    for (int k = 0; k < 2; ++k)
    {
        sceGxmTextureSetMinFilter(&depths[k], SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&depths[k], SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetUAddrMode(&depths[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&depths[k], SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmSetFragmentTexture(m_context, units[1 + k], &depths[k]);
    }
    smokeQuad(shorter ? m_smoke->shortEdges : m_smoke->edges, units[0], smoke, 960, 544, false, 1.0f,
              m_smoke->edgeVertex);
    m_quadStencil = 0;
}

// Setting smoke_edges: 0 never, 1 at a quarter of the size, 2 at half too.
bool FrameRenderer::smokeEdges() const
{
    static const int edges = Config::getInt("smoke_edges", 2);
    if (m_layingNext)       // laid plainly, what stands before it is jagged
        return m_smoke->edges && !m_nextPlain && !(pf_gpu_old & 4096) && edges;
    return m_smoke->edges && !m_layingLight && !(pf_gpu_old & 4096) && edges >= (m_smoke->part == 4 || m_smokeSheets ? 1 : 2);
}

// The run findSmoke found, on the small target, hidden by the picture's depth as it is now.
void FrameRenderer::drawSmoke(const render::Frame& frame, const ScenePlan& p, const Depth* depth, uint32_t first, uint32_t count)
{
    const uint32_t width = 960 / m_smoke->part, height = 544 / m_smoke->part;
    SceGxmDepthStencilSurface surface = m_smoke->depth->surface;
    sceGxmDepthStencilSurfaceSetBackgroundDepth(&surface, 1.0f);
    sceGxmDepthStencilSurfaceSetForceLoadMode(&surface, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
    sceGxmDepthStencilSurfaceSetForceStoreMode(&surface, !m_layingLight && (smokeEdges() || (!m_layingNext && m_picture == 1)) ? SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED
                                                                      : SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
    SceGxmTexture texture;
    sceGxmTextureInitTiled(&texture, depth->data, SCE_GXM_TEXTURE_FORMAT_F32M_R, 960, 544, 1);
    sceGxmTextureSetMinFilter(&texture, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&texture, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetUAddrMode(&texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    const bool mask = quickSmoke() == 1;
    if (mask && !m_smokeLowMade)
    {
        m_smokeLowMade = true;      // its colour goes on what is about to be drawn over
        SceGxmDepthStencilSurface low = m_smokeLow->surface;
        sceGxmDepthStencilSurfaceSetBackgroundDepth(&low, 1.0f);
        sceGxmDepthStencilSurfaceSetForceLoadMode(&low, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
        sceGxmDepthStencilSurfaceSetForceStoreMode(&low, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
        sceGxmBeginScene(m_context, 0, renderTarget(width, height), nullptr, nullptr, nullptr, &m_smoke->color->surfaces[0], &low);
        smokeQuad(m_smokeLowProgram, m_smokeLowUnit, texture, width, height, true, 1.0f);
        endPart(m_context, width, height, true, 1);
    }
    sceGxmBeginScene(m_context, 0, renderTarget(width, height), nullptr, nullptr, nullptr, &m_smoke->color->surfaces[0], &surface);
    smokeQuad(m_smoke->depths, m_smoke->depthUnit, texture, width, height, true, 1.0f);
    m_main.state.reset(1.0f / m_smoke->part, 1.0f / m_smoke->part);
    bool nearer = false;
    // What hides the second run and is only drawn after the first: its depth alone.
    for (uint32_t n = p.smokeFirst + p.smokeCount; m_layingNext && n < first; ++n)
    {
        const uint32_t index = m_order[p.firstOrder + n];
        const render::DrawCall& d = frame.draws[index];
        if (!d.count || !d.state.depthEnable || !d.state.depthWrite)
            continue;
        const auto fragment = m_programs[index].fragment;
        render::DrawState s = d.state;
        if (m_programs[index].near)
            s.vertexProgram = m_programs[index].near;
        s.blendEnable = 1;
        s.srcBlend = 1, s.dstBlend = 2;     // ZERO, ONE: the colour stays
        s.colorMask = 0xf;
        m_programs[index].fragment = fragmentProgram(s);
        draw(m_main, frame, index);
        m_programs[index].fragment = fragment;
        nearer = true;
    }
    for (uint32_t n = 0; n < count; ++n)
        draw(m_main, frame, m_order[p.firstOrder + first + n]);
    endPart(m_context, width, height, true, count);
    if (mask && m_layingNext && !nearer && m_maskFirst)
        m_maskNow[1] = m_maskFirst;     // the same depths
    else if (mask)
    {
        maskSmoke();
        m_maskNow[m_layingNext] = m_smoke->mask;
        if (!m_layingNext)
            m_maskFirst = m_smoke->mask;
    }
    if (mask && m_layingNext)
    {
        static uint32_t s_runs = 0, s_same = 0;
        s_same += m_maskNow[1] == m_maskFirst;
        if (++s_runs % 300 == 0)
            logInfo("gxm: the edges of the run after the mist were those of the mist %u times of %u", s_same, s_runs);
    }
    if (m_layingNext)
        return;
    if (m_layingLight)
    {   // the smoke that was there, if any, is gone
        if (m_smokeDrawn.part == m_smoke->part)
            m_smokeDrawn = SmokeDrawn();
        return;
    }
    if ((pf_gpu_old & 2048) && m_smokeFrames % 10 == 0 && !m_checking)
        logInfo("FUMEE: image %u, %.0f ecrans a 1/%u, passe %d, puce %.1f ms seule ; %.1f + %.1f a deux", frame.index, m_smokeScreens,
                m_smoke->part, m_picture, s_frameUs.load(std::memory_order_relaxed) / 1000.0,
                s_betweenUs.load(std::memory_order_relaxed) / 1000.0, s_afterUs.load(std::memory_order_relaxed) / 1000.0);
    // What the small target holds, for the second picture of the frame (sameSmoke).
    m_smokeDrawn = SmokeDrawn();
    if (m_picture == 1)
        m_smokeDrawn = { frame.index, uint32_t(&p - m_plan.data()), m_smoke->part, p.smokeCount, m_order[p.firstOrder + p.smokeFirst],
                         m_order[p.firstOrder + p.smokeFirst + p.smokeCount - 1] };
    if (m_smokeFrames++ % 300 == 0)
    {
        const render::Viewport& v = frame.viewports[frame.draws[m_order[p.firstOrder + p.smokeFirst]].viewport];
        logInfo("gxm: %.0f screens of smoke at 1/%u size (frame %u, %u draws, %u pictures so far, view %.2f %.2f %.2f %.2f)",
                m_smokeScreens, m_smoke->part, frame.index, p.smokeCount, m_smokeFrames, double(v.x), double(v.y), double(v.width), double(v.height));
    }
}

FrameRenderer::Shown FrameRenderer::drawFrame(const render::Frame& frame, const SceGxmColorSurface* display,
                                              SceGxmSyncObject* displaySync, bool stretchDirect)
{
    Slot& slot = m_slots[frame.index % Slots];
    if (profiling())        // the wait for the buffer to leave the screen would count as the chip's work; it tears instead
        displaySync = nullptr;
    // Hitch log: the time since the last mark goes to a part.
    const bool parts = perf::hitch();
    uint32_t mark = parts ? perf::now() : 0;
    const auto lap = [parts, &mark](perf::RenderPart part)
    {
        if (!parts)
            return;
        const uint32_t now = perf::now();
        perf::renderPart(part, now - mark);
        mark = now;
    };
    if (parts)
    {
        perf::renderPart(perf::RenderSceneCount, frame.sceneCount);
        perf::renderPart(perf::RenderDrawCount, frame.drawCount);
    }
    // A worker whose job the previous frame took over may still read the plan, order and programs changed below.
    waitRecorders();
    if (parts)
    {
        const uint32_t now = perf::now();
        perf::renderPart(perf::RenderLists, now - mark);
        perf::renderPart(perf::RenderListWait, now - mark);
        mark = now;
    }
    planFrame(frame, stretchDirect);
    // The frame after the picture between: reflections, shadows and the like are already drawn.
    for (uint32_t i = 0; i < frame.sceneCount && m_picture == 2; ++i)
        if (!m_perPicture[i] && !m_twice[i] && !m_plan[i].skipped)
        {
            m_plan[i].skipped = true;
            m_plan[i].carriedTo = i;
            m_plan[i].depthUsed = false;
        }
    Shown shown = {};
    shown.presentScene = presentScene(frame);
    if (const SceGxmTexture* texture = offscreen(frame))
    {
        shown.offscreen = true;
        shown.texture = *texture;
    }
    shown.done = &slot.done;
    shown.vblanks = slot.vblanks;
    const uint32_t sceneCount = frame.sceneCount;
    lap(perf::RenderPlan);
    preparePrograms(frame);
    lap(perf::RenderPrograms);
    m_main.data.begin(frame.index, &finished, this);
    m_main.words.reset();
    m_main.precomputed = m_precomputed.load(std::memory_order_relaxed);
    for (Worker* w : m_workers)
        w->recorder.precomputed = m_main.precomputed;
    const bool lastWritesDone = !shown.presentScene && m_picture != 1;

    // Where each scene draws, and its draws in order: the colour clears carried to it first.
    m_order.clear();
    m_marks.assign(frame.drawCount, 0xffff);
    if (!m_checking)
    {
        m_smokeWas = m_smokeOn;
        m_smokeQuarterWas = m_smokeQuarter;
        m_smokeOn = m_smokeQuarter = false;
        m_lightWas = m_lightOn;
        m_lightOn = false;
        m_smokeNextWas = m_smokeNextOn;
        m_smokeNextOn = false;
        m_sheetOn = false;
        m_smokeNear = false;
    }
    if (perf::enabled() && !m_checking && ++m_layerFrames == 300)
    {
        logInfo("perf: layers per picture: %.1f draws after what hides, %.1f veils among them, %.1f in place; %u last effects merged",
                m_layerMoved / 300.0, m_veilMoved / 300.0, m_layerFixed / 300.0, m_merged);
        m_layerMoved = m_layerFixed = m_layerFrames = m_veilMoved = 0;
    }
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        ScenePlan& p = m_plan[i];
        const render::Scene& scene = frame.scenes[i];
        p.color = display;
        p.sync = nullptr;
        p.width = scene.width;
        p.height = scene.height;
        p.scaleX = p.scaleY = 1.0f;
        if (scene.target.color && scene.target.color == m_toDisplay)
        {
            p.sync = displaySync;
        }
        else if (scene.target.color)
        {
            const Texture* t = static_cast<const Texture*>(scene.target.color);
            p.color = &t->surfaces[scene.target.face < 6 ? scene.target.face : 0];
            if (t->drawnWidth)
            {
                p.width = t->drawnWidth;
                p.height = t->drawnHeight;
                p.scaleX = float(p.width) / float(scene.width);
                p.scaleY = float(p.height) / float(scene.height);
            }
        }
        else if (slot.direct)
        {
            p.sync = displaySync;
            p.width = 960;
            p.height = 544;
            p.scaleX = 960.0f / float(scene.width);
            p.scaleY = 544.0f / float(scene.height);
        }
        else if (slot.offscreen)
        {
            p.color = &slot.offscreen->surfaces[0];
        }
        else
        {
            p.sync = displaySync;
        }
        p.firstOrder = uint32_t(m_order.size());
        p.firstJob = p.jobCount = 0;
        if (!p.skipped)
        {
            for (uint32_t c = 0; c < i; ++c)
            {
                if (m_plan[c].skipped && m_plan[c].carriedTo == i)
                    for (uint32_t n = 0; n < frame.scenes[c].drawCount; ++n)
                        m_order.push_back(frame.scenes[c].firstDraw + n);
            }
            for (uint32_t n = 0; n < scene.drawCount; ++n)
                m_order.push_back(scene.firstDraw + n);
        }
        p.orderCount = uint32_t(m_order.size()) - p.firstOrder;
        sortScene(frame, i);
        findSmoke(frame, i);
        findLight(frame, i);
    }
    if (perf::enabled())
    {
        SortStats& s = m_sortStats;
        s.draws += s.largest;
        s.discards += s.largestDiscards;
        s.before += s.largestBefore;
        s.after += s.largestAfter;
        s.largest = s.largestDiscards = s.largestBefore = s.largestAfter = 0;
        if (++s.frames == 300)
        {
            const double n = s.frames;
            logInfo("perf: draw sort %s, per frame: largest scene %.0f draws, %.1f alpha-tested, HSR flush "
                    "transitions %.1f -> %.1f; all scenes %.1f -> %.1f", m_drawSort ? "on" : "off", s.draws / n,
                    s.discards / n, s.before / n, s.after / n, s.allBefore / n, s.allAfter / n);
            s = SortStats();
        }
    }
    lap(perf::RenderPlan);
    const bool lists = recordLists(frame);
    lap(perf::RenderLists);
    if (frame.uploads)
        waitFrameUploads(frame);
    lap(perf::RenderUploadWait);

    m_pictureStart = perf::now();
    m_exec.clear();
    for (uint32_t i = 0; i < sceneCount; ++i)
    {
        if (!m_plan[i].skipped && !m_plan[i].deferred && m_plan[i].after == ~0u)
        {
            m_exec.push_back(i);
            if (m_plan[i].also)
                m_exec.push_back(i);
        }
        for (uint32_t p = 0; p < i && !m_sunScenes.empty(); ++p)
            if (m_plan[p].after == i && !m_plan[p].skipped)
                m_exec.push_back(p);
    }
    // The scene before the one on the display's buffer, for the time the chip takes.
    const uint32_t beforeLast = m_exec.size() > 1 ? m_exec[m_exec.size() - 2] : ~0u;
    for (uint32_t i = 0; i < sceneCount; ++i)
        if (!m_plan[i].skipped && m_plan[i].deferred)
            m_exec.push_back(i);
    const uint32_t lastDrawn = m_exec.empty() ? ~0u : m_exec.back();
    for (uint32_t i = 0; i < sceneCount && !m_checking; ++i)
    {
        SunTaken& s = m_sunTaken[m_sunHead.load(std::memory_order_relaxed) % 16];
        if ((m_plan[i].skipped && !(m_sunMerged && sunScene(i))) || !takeSun(frame, frame.scenes[i], &s))
            continue;
        s.frame = frame.index;
        s.stride = sceGxmColorSurfaceGetStrideInPixels(display) * 4;
        s.from = m_sunMerged && sunScene(i) ? static_cast<const uint8_t*>(sceGxmColorSurfaceGetData(display)) : nullptr;
        m_sunHead.fetch_add(1, std::memory_order_release);
    }
    const bool pictureTimed = timePictures() && !m_checking && !shown.presentScene && !profiling();
    s_before.address = nullptr;
    m_stencilLaid = nullptr;
    uint32_t scenePrevious = ~0u;
    for (const uint32_t i : m_exec)
    {
        const ScenePlan& p = m_plan[i];
        if (p.skipped)
            continue;
        const bool copy = i == scenePrevious;       // the same draws, on the copy (copyShadow)
        scenePrevious = i;
        const render::Scene& scene = frame.scenes[i];
        // Scenes whose draws never test depth (filter passes, the HUD) neither load nor store it.
        SceGxmDepthStencilSurface depth;
        bool storeAfter = false;
        const uint32_t count = p.head();     // the rest after the smoke
        // Whether what is drawn after the n-th draw needs the depth.
        const auto depthFrom = [&](uint32_t n)
        {
            for (; n < p.orderCount; ++n)
                if (frame.draws[m_order[p.firstOrder + n]].state.depthEnable || m_marks[m_order[p.firstOrder + n]] != 0xffff)
                    return true;
            return false;
        };
        const bool later = p.smokeCount || (p.lightCount && depthFrom(p.lightFirst + p.lightCount));
        const bool moved = p.smokeCount && sameSmoke(frame, i, p);      // drawn for the picture between, laid here again
        const Depth* d = m_plan[i].depthUsed ? static_cast<const Depth*>(scene.target.depth) : nullptr;
        if (d)
        {
            depth = d->surface;
            if (scene.depthCleared)
                sceGxmDepthStencilSurfaceSetBackgroundDepth(&depth, scene.clearDepth);
            sceGxmDepthStencilSurfaceSetForceLoadMode(&depth, scene.depthCleared ? SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED
                                                                                 : SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
            // Stored only when the next scene of the frame using this depth continues with it.
            bool store = false;
            for (uint32_t j = i + 1; j < frame.sceneCount; ++j)
            {
                if (frame.scenes[j].target.depth == scene.target.depth && m_plan[j].depthUsed)
                {
                    store = !frame.scenes[j].depthCleared;
                    break;
                }
            }
            sceGxmDepthStencilSurfaceSetForceStoreMode(&depth, store || later ? SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED
                                                                                     : SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
            storeAfter = store;
        }
        sceGxmBeginScene(m_context, 0, renderTarget(p.width, p.height), nullptr, nullptr, p.sync, copy ? p.also : p.color,
                         d ? &depth : nullptr);
        bool recorded = lists && p.jobCount && !copy;
        for (uint32_t j = 0; j < p.jobCount && recorded; ++j)
            recorded = m_jobs[p.firstJob + j].ok;
        if (recorded)
        {
            for (uint32_t j = 0; j < p.jobCount; ++j)
            {
                Job& job = m_jobs[p.firstJob + j];
                const int error = sceGxmExecuteCommandList(m_context, &job.list);
                if (error >= 0)
                    continue;
                // A rejected list (0x805b001f seen in Carbon's front end) is drawn again on the immediate context.
                // Each scene shape is logged once, then a count every 1000 rejections.
                static uint32_t rejected = 0;
                static uint32_t shapes[16];
                static uint32_t shapeCount = 0;
                const uint32_t shape = (p.width << 16) ^ (p.height << 4) ^ (d ? 1u : 0u) ^ (uint32_t(error) << 24);
                bool known = false;
                for (uint32_t s = 0; s < shapeCount && !known; ++s)
                    known = shapes[s] == shape;
                if (!known && shapeCount < 16)
                {
                    shapes[shapeCount++] = shape;
                    logError("gxm: sceGxmExecuteCommandList failed: 0x%08x (scene %u of %u, %ux%u, depth %s, job %u of "
                             "%u, draws %u-%u, frame %u); drawn immediately", error, i, sceneCount, p.width, p.height,
                             d ? "yes" : "no", j, p.jobCount, job.begin, job.end, frame.index);
                }
                if (++rejected % 1000 == 0)
                    logError("gxm: %u command lists rejected so far", rejected);
                sceGxmSetViewportEnable(m_context, SCE_GXM_VIEWPORT_ENABLED);
                regionClip(m_context, p.width, p.height);
                sceGxmSetTwoSidedEnable(m_context, SCE_GXM_TWO_SIDED_DISABLED);
                sceGxmSetYuvProfile(m_context, 0, SCE_GXM_YUV_PROFILE_BT601_STANDARD);
                sceGxmSetYuvProfile(m_context, 1, SCE_GXM_YUV_PROFILE_BT709_STANDARD);
                sceGxmSetPrecomputedVertexState(m_context, nullptr);
                sceGxmSetPrecomputedFragmentState(m_context, nullptr);
                m_main.state.reset(p.scaleX, p.scaleY);
                for (uint32_t n = job.begin; n < job.end; ++n)
                    draw(m_main, frame, m_order[n]);
            }
        }
        else
        {
            sceGxmSetViewportEnable(m_context, SCE_GXM_VIEWPORT_ENABLED);
            regionClip(m_context, p.width, p.height);
            sceGxmSetTwoSidedEnable(m_context, SCE_GXM_TWO_SIDED_DISABLED);
            sceGxmSetYuvProfile(m_context, 0, SCE_GXM_YUV_PROFILE_BT601_STANDARD);
            sceGxmSetYuvProfile(m_context, 1, SCE_GXM_YUV_PROFILE_BT709_STANDARD);
            m_main.state.reset(p.scaleX, p.scaleY);
            for (uint32_t n = 0; n < count; ++n)
                draw(m_main, frame, m_order[p.firstOrder + n]);
        }
        const uint32_t runs[3][2] = { { p.smokeFirst, p.smokeCount }, { p.lightFirst, p.lightCount }, { p.orderCount, 0 } };
        uint32_t drawn = count;
        bool withDepth = d != nullptr;
        m_smokeLowMade = false;
        m_maskFirst = nullptr;
        for (int run = 0; run < 2; ++run)
        {
            if (!runs[run][1])
                continue;
            endPart(m_context, p.width, p.height, withDepth, drawn);
            // Light goes on the target of half the size, whatever smoke uses.
            SmokeTarget* const inUse = m_smoke;
            m_layingLight = run == 1;
            if (m_layingLight)
                m_smoke = &m_smokeTargets[0];
            if (moved && !run)
                patchSmoke(d);
            else
                drawSmoke(frame, p, d ? d : static_cast<const Depth*>(scene.target.depth), runs[run][0], runs[run][1]);
            const bool next = !run && p.nextCount;
            if (next)
            {
                SmokeTarget* const one = m_smoke;
                m_smoke = &m_smokeNext;
                m_layingNext = true;
                drawSmoke(frame, p, d ? d : static_cast<const Depth*>(scene.target.depth), p.nextFirst, p.nextCount);
                m_layingNext = false;
                m_smoke = one;
            }
            const uint32_t after = runs[run][0] + runs[run][1], stop = run || !p.lightCount ? p.orderCount : p.lightFirst;
            const bool again = d && (storeAfter || depthFrom(after));
            if (again)
            {
                const bool kept = storeAfter || (stop < p.orderCount && depthFrom(stop + p.lightCount));
                sceGxmDepthStencilSurfaceSetForceLoadMode(&depth, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
                sceGxmDepthStencilSurfaceSetForceStoreMode(&depth, kept ? SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED
                                                                       : SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
            }
            // Laid on according to depth, the picture's is read: not while it is the scene's own.
            const bool apart = again && smokeEdges();
            SceGxmDepthStencilSurface edges;
            const bool stencil = !(again && !apart) && m_smokeStencil && quickSmoke() == 1;
            if (stencil)
            {   // never read nor written: in the chip's tiles alone
                edges = m_smokeStencil->surface;
                sceGxmDepthStencilSurfaceSetBackgroundDepth(&edges, 1.0f);
                sceGxmDepthStencilSurfaceSetForceLoadMode(&edges, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
                sceGxmDepthStencilSurfaceSetForceStoreMode(&edges, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
            }
            sceGxmBeginScene(m_context, 0, renderTarget(p.width, p.height), nullptr, nullptr, p.sync, p.color,
                             again && !apart ? &depth : stencil ? &edges : nullptr);
            m_stencilThere = (again && !apart) || stencil;
            m_stencilKept = again && !apart ? d->data : nullptr;
            putSmoke(d, moved && !run);
            if (apart)
            {
                endPart(m_context, p.width, p.height, false, 1);
                sceGxmBeginScene(m_context, 0, renderTarget(p.width, p.height), nullptr, nullptr, p.sync, p.color, &depth);
                m_stencilThere = true;
                m_stencilKept = d->data;
            }
            m_smoke = inUse;
            m_layingLight = false;
            m_main.state.reset(p.scaleX, p.scaleY);
            for (uint32_t n = after; n < stop; ++n)
            {
                if (next && n == p.nextFirst)
                {
                    SmokeTarget* const one = m_smoke;
                    m_smoke = &m_smokeNext;
                    m_layingNext = true;
                    putSmoke(d ? d : static_cast<const Depth*>(scene.target.depth), false);
                    m_layingNext = false;
                    m_smoke = one;
                    m_main.state.reset(p.scaleX, p.scaleY);
                    n += p.nextCount - 1;
                    continue;
                }
                draw(m_main, frame, m_order[p.firstOrder + n]);
            }
            drawn = stop - after;
            withDepth = again;
        }
        const bool last = i == lastDrawn;
        const SceGxmNotification* done = last && lastWritesDone && !m_checking ? &slot.done : nullptr;
        if (profiling() && !m_checking)
        {
            SceGxmNotification vertex, fragment;
            uint32_t rank = 0;
            while (m_exec[rank] != i)
                ++rank;
            if (profileLevel() == 2)
                rank = s_profilePart++;
            profileScene(&vertex, &fragment, done, rank, p.width, p.height, d != nullptr, p.orderCount, last);
            sceGxmEndScene(m_context, &vertex, &fragment);
        }
        else if (pictureTimed && i == beforeLast && i != lastDrawn)
        {
            const uint32_t head = s_pictureHead.load(std::memory_order_relaxed);
            s_before.address = sceGxmGetNotificationRegion() + 216 + head % PictureMarks;
            s_before.value = head + 1;
            sceGxmEndScene(m_context, nullptr, &s_before);
        }
        else if (last && pictureTimed)
        {
            SceGxmNotification end;
            if (done)
                end = *done;
            pictureEnd(&end, m_picture == 1);
            sceGxmEndScene(m_context, nullptr, &end);
        }
        else
            sceGxmEndScene(m_context, nullptr, done);
    }
    // Unbinds the precomputed states.
    sceGxmSetPrecomputedVertexState(m_context, nullptr);
    sceGxmSetPrecomputedFragmentState(m_context, nullptr);
    lap(perf::RenderScenes);
    return shown;
}

void FrameRenderer::waitFrameUploads(const render::Frame& frame)
{
    const bool timed = perf::timed();
    for (uint32_t i = 0; i < frame.drawCount; ++i)
    {
        for (const render::TextureStorage* t : frame.draws[i].state.textures)
        {
            if (!t || !t->uploads.load(std::memory_order_acquire))
                continue;
            const uint32_t start = timed ? perf::now() : 0;
            waitWrites(t);
            if (timed)
            {
                perf::upload(perf::UploadRenderWaits, 1);
                perf::upload(perf::UploadRenderWaitUs, perf::now() - start);
            }
        }
    }
}

// ---- Command lists -------------------------------------------------------------------------------------------------

namespace
{

const uint32_t ListMinimumDraws = 96;   // smaller frames are drawn on the immediate context
const uint32_t JobMinimumDraws = 32;    // smallest range a list records
const uint32_t WorkerHostMem = 16 * 1024;
// 80: below the job workers (76), level with guest threads at THREAD_PRIORITY_HIGHEST, above the other guest threads.
const int ListWorkerPriority = Thread::PriorityHigh + 16;

}

// Memory callbacks of the deferred contexts: a whole chunk of the worker's pool, kept until every frame that used it
// is finished. The chunk a context writes into is its pool's current one.
void* FrameRenderer::listMemory(FramePool& pool, SceSize requested, SceSize* size)
{
    uint32_t granted = 0;
    void* memory = pool.take(requested, &granted);
    *size = granted;
    return memory;
}

void* FrameRenderer::vdmMemory(void* worker, SceSize requested, SceSize* size)
{
    return listMemory(static_cast<Worker*>(worker)->vdm, requested, size);
}

void* FrameRenderer::vertexMemory(void* worker, SceSize requested, SceSize* size)
{
    return listMemory(static_cast<Worker*>(worker)->vertex, requested, size);
}

void* FrameRenderer::fragmentMemory(void* worker, SceSize requested, SceSize* size)
{
    return listMemory(static_cast<Worker*>(worker)->fragment, requested, size);
}

bool FrameRenderer::createWorker(Worker& w)
{
    w.owner = this;
    w.hostMem = malloc(WorkerHostMem);
    SceGxmDeferredContextParams params;
    memset(&params, 0, sizeof(params));
    params.hostMem = w.hostMem;
    params.hostMemSize = WorkerHostMem;
    params.vdmCallback = &vdmMemory;
    params.vertexCallback = &vertexMemory;
    params.fragmentCallback = &fragmentMemory;
    params.callbackData = &w;
    uint32_t size = 0;
    params.vdmRingBufferMem = w.vdm.take(0, &size);
    params.vdmRingBufferMemSize = size;
    params.vertexRingBufferMem = w.vertex.take(0, &size);
    params.vertexRingBufferMemSize = size;
    params.fragmentRingBufferMem = w.fragment.take(0, &size);
    params.fragmentRingBufferMemSize = size;
    const int error = sceGxmCreateDeferredContext(&params, &w.recorder.context);
    if (error < 0)
    {
        logError("gxm: sceGxmCreateDeferredContext failed: 0x%08x", error);
        w.recorder.context = nullptr;
        return false;
    }
    return true;
}

void FrameRenderer::initLists()
{
    if (!Config::getBool("gxm_lists", true))
    {
        logInfo("gxm: command lists off (gxm_lists=off)");
        return;
    }
    // The render thread records too and takes whatever the helpers have not claimed.
    std::vector<int> cores;
    if (cores::core3Waited())
        cores.push_back(3);
    if (Config::getBool("gxm_core2", true))
        cores.push_back(2);
    for (size_t i = 0; i <= cores.size(); ++i)
    {
        Worker* w = new Worker();
        if (!createWorker(*w))
        {
            delete w;
            break;
        }
        w->index = uint8_t(m_workers.size());
        m_workers.push_back(w);
    }
    if (m_workers.empty())
    {
        logError("gxm: command lists off: no deferred context");
        return;
    }
    m_jobLock = new Mutex("gxm_jobs", false);
    m_jobsDone = new CondVar("gxm_jobs_done", *m_jobLock);
    m_wake = new Semaphore("gxm_wake", 0);
    static const char* const names[] = { "gxm_list_core3", "gxm_list_core2" };
    for (size_t i = 1; i < m_workers.size(); ++i)
    {
        Worker* w = m_workers[i];
        const int core = cores[i - 1];
        w->core = core;
        w->thread = new Thread(core == 3 ? names[0] : names[1], &workerEntry, w, ListWorkerPriority,
                               64 * 1024, Thread::Cpu0 << core);
        w->thread->start();
    }
    char where[32] = "render core";
    for (size_t i = 1; i < m_workers.size(); ++i)
        snprintf(where + strlen(where), sizeof(where) - strlen(where), ", core %d", cores[i - 1]);
    logInfo("gxm: command lists recorded by %u thread(s): %s", uint32_t(m_workers.size()), where);
}

void FrameRenderer::shutdownLists()
{
    if (m_jobLock)
    {
        {
            LockGuard guard(*m_jobLock);
            m_stop = true;
        }
        m_wake->post(int(m_workers.size()));
    }
    for (Worker* w : m_workers)
    {
        if (w->thread)
        {
            w->thread->join();
            delete w->thread;
        }
        if (w->recorder.context)
            sceGxmDestroyDeferredContext(w->recorder.context);
        free(w->hostMem);
        delete w;
    }
    m_workers.clear();
    delete m_jobsDone;
    delete m_jobLock;
    delete m_wake;
    m_jobsDone = nullptr;
    m_jobLock = nullptr;
    m_wake = nullptr;
}

// Told when a list thread wants its core and when it is done with it (vita/equipe.c, whose helpers have the same ones).
extern "C" { void (*pf_list_core)(int core, int wanted) = nullptr; }

int FrameRenderer::workerEntry(void* worker)
{
    Worker& w = *static_cast<Worker*>(worker);
    FrameRenderer& r = *w.owner;
    while (true)
    {
        r.m_wake->wait();
        {
            LockGuard guard(*r.m_jobLock);
            if (r.m_stop)
                break;
        }
        if (pf_list_core)
            pf_list_core(w.core, 1);
        r.runJobs(w);
        if (pf_list_core)
            pf_list_core(w.core, 0);
    }
    return 0;
}

void FrameRenderer::beginWorkerFrame(Worker& w, const render::Frame& frame)
{
    if (w.frame == frame.index)
        return;
    w.frame = frame.index;
    w.recorder.data.begin(frame.index, &finished, this);
    w.vdm.begin(frame.index, &finished, this);
    w.vertex.begin(frame.index, &finished, this);
    w.fragment.begin(frame.index, &finished, this);
    w.recorder.words.reset();
}

// Claims jobs until none is left. A worker woken late finds the current frame's jobs, or none.
void FrameRenderer::runJobs(Worker& w)
{
    while (true)
    {
        const render::Frame* frame;
        uint32_t index, generation;
        Job job;
        {
            LockGuard guard(*m_jobLock);
            if (m_stop || m_nextJob >= m_jobs.size())
                return;
            index = m_nextJob++;
            frame = m_jobFrame;
            generation = m_jobGeneration;
            m_jobs[index].state = JobClaimed;
            m_jobs[index].worker = w.index;
            job = m_jobs[index];
            w.abandon.store(false, std::memory_order_relaxed);
            ++m_recording;
        }
        beginWorkerFrame(w, *frame);
        SceGxmCommandList list;
        const bool ok = recordJob(w, *frame, job, &list);
        finishJob(w, generation, index, ok, list);
    }
}

void FrameRenderer::finishJob(Worker& w, uint32_t generation, uint32_t index, bool ok, const SceGxmCommandList& list)
{
    LockGuard guard(*m_jobLock);
    --m_recording;
    const bool stolen = m_stealing == index;
    if (w.index == 0 && stolen)
        m_stealing = NoJob;
    if (generation == m_jobGeneration && m_jobs[index].state != JobDone)
    {
        Job& job = m_jobs[index];
        job.ok = ok;
        job.list = list;
        job.state = JobDone;
        // The other recorder of the job stops: the claiming worker, or the render thread stealing it.
        if (stolen)
            m_workers[w.index == 0 ? job.worker : 0]->abandon.store(true, std::memory_order_relaxed);
        ++m_doneJobs;
    }
    m_jobsDone->broadcast();
}

void FrameRenderer::stealJobs(const render::Frame& frame)
{
    Worker& self = *m_workers[0];
    const bool timed = perf::hitch();
    while (true)
    {
        uint32_t index = NoJob, generation;
        Job job;
        {
            LockGuard guard(*m_jobLock);
            if (m_doneJobs >= m_jobs.size())
                return;
            for (uint32_t i = 0; i < m_jobs.size() && index == NoJob; ++i)
            {
                if (m_jobs[i].state == JobClaimed && m_jobs[i].worker != 0)
                    index = i;
            }
            if (index == NoJob)
            {
                m_jobsDone->wait();
                continue;
            }
            m_stealing = index;
            generation = m_jobGeneration;
            job = m_jobs[index];
            self.abandon.store(false, std::memory_order_relaxed);
            ++m_recording;
        }
        beginWorkerFrame(self, frame);
        SceGxmCommandList list;
        const bool ok = recordJob(self, frame, job, &list);
        if (timed)
        {
            perf::renderPart(perf::RenderListSteals, 1);
            if (!self.abandon.load(std::memory_order_relaxed))
                perf::renderPart(perf::RenderListStealsWon, 1);
        }
        finishJob(self, generation, index, ok, list);
    }
}

void FrameRenderer::waitRecorders()
{
    if (!m_jobLock)
        return;
    LockGuard guard(*m_jobLock);
    while (m_recording)
        m_jobsDone->wait();
}

bool FrameRenderer::recordJob(Worker& w, const render::Frame& frame, const Job& job, SceGxmCommandList* list)
{
    SceGxmContext* context = w.recorder.context;
    const ScenePlan& p = m_plan[job.scene];
    int error = sceGxmBeginCommandList(context);
    if (error < 0)
    {
        logError("gxm: sceGxmBeginCommandList failed: 0x%08x", error);
        return false;
    }
    // A list starts from a reset GPU state.
    sceGxmSetDefaultRegionClipAndViewport(context, p.width - 1, p.height - 1);
    sceGxmSetYuvProfile(context, 0, SCE_GXM_YUV_PROFILE_BT601_STANDARD);
    sceGxmSetYuvProfile(context, 1, SCE_GXM_YUV_PROFILE_BT709_STANDARD);
    sceGxmSetViewportEnable(context, SCE_GXM_VIEWPORT_ENABLED);
    regionClip(context, p.width, p.height);
    sceGxmSetTwoSidedEnable(context, SCE_GXM_TWO_SIDED_DISABLED);
    w.recorder.state.reset(p.scaleX, p.scaleY);
    if (!w.recorder.precomputed)
    {
        sceGxmSetPrecomputedVertexState(context, nullptr);
        sceGxmSetPrecomputedFragmentState(context, nullptr);
    }
    for (uint32_t n = job.begin; n < job.end; ++n)
    {
        // Every 8 draws: another recorder finished the job, this list is not used.
        if (((n - job.begin) & 7) == 7 && w.abandon.load(std::memory_order_relaxed))
            break;
        draw(w.recorder, frame, m_order[n]);
    }
    error = sceGxmEndCommandList(context, list);
    if (error < 0)
    {
        logError("gxm: sceGxmEndCommandList failed: 0x%08x", error);
        return false;
    }
    return true;
}

// Splits the frame's scenes into jobs and records them on the workers and this thread; false: draw immediately.
bool FrameRenderer::recordLists(const render::Frame& frame)
{
    if (m_workers.empty() || m_order.size() < ListMinimumDraws)
        return false;
    const uint32_t threads = uint32_t(m_workers.size());
    {
        LockGuard guard(*m_jobLock);
        m_jobs.clear();
        for (uint32_t i = 0; i < frame.sceneCount; ++i)
        {
            ScenePlan& p = m_plan[i];
            p.firstJob = uint32_t(m_jobs.size());
            p.jobCount = 0;
            // Scenes below one job's worth of draws are drawn on the immediate context: no list to record, and GXM
            // rejected the lists of Carbon's small filter scenes (80x60, 160x120, 128x128 with 2 draws: 0x805b001f).
            const uint32_t count = p.head();
            if (p.skipped || count < JobMinimumDraws)
                continue;
            // About two ranges per thread.
            const uint32_t size = std::max(JobMinimumDraws, (count + 2 * threads - 1) / (2 * threads));
            for (uint32_t begin = 0; begin < count; begin += size)
            {
                const uint32_t end = std::min(count, begin + size);
                m_jobs.push_back(Job{ i, p.firstOrder + begin, p.firstOrder + end, false, {}, JobFree, 0 });
            }
            p.jobCount = uint32_t(m_jobs.size()) - p.firstJob;
        }
        m_jobFrame = &frame;
        m_nextJob = 0;
        m_doneJobs = 0;
        ++m_jobGeneration;
    }
    if (threads > 1)
        m_wake->post(int(threads - 1));
    runJobs(*m_workers[0]);
    // A worker that stalls in its job (another thread runs on its core) is not waited for: this thread records the
    // job too, and the first to finish gives the job its list.
    const bool timed = perf::hitch();
    const uint32_t start = timed ? perf::now() : 0;
    stealJobs(frame);
    if (timed)
        perf::renderPart(perf::RenderListWait, perf::now() - start);
    return true;
}

}}
