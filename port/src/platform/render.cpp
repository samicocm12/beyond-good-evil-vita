#include <platform/render.h>
#include <platform/log.h>
#include <atomic>
#include <cstring>

namespace pf { namespace render {

namespace
{

#define FIELD(type, member, name) { name, uint16_t(offsetof(type, member) / sizeof(float)), \
                                    uint16_t(sizeof(type::member) / sizeof(float)) }
#define COUNT(fields) uint8_t(sizeof(fields) / sizeof(fields[0]))
#define FLOATS(type) uint16_t(sizeof(type) / sizeof(float))

const UniformField s_fixedVertex[] = {
    FIELD(FixedVertexConstants, wvp, "uWvp"),
    FIELD(FixedVertexConstants, screen, "uScreen"),
    FIELD(FixedVertexConstants, texMatrix, "uTexMatrix"),
    FIELD(FixedVertexConstants, texPad, "uTexPad"),
    FIELD(FixedVertexConstants, diffuseMask, "uDiffuseMask"),
    FIELD(FixedVertexConstants, factorMask, "uFactorMask"),
    FIELD(FixedVertexConstants, factor, "uFactor"),
    FIELD(FixedVertexConstants, fog, "uFog"),
};
const UniformField s_worldVertex[] = {
    FIELD(WorldVertexConstants, wvp, "uWvp"),
    FIELD(WorldVertexConstants, textureOffset, "uTextureOffset"),
};
const UniformField s_worldHeadlightVertex[] = {
    FIELD(WorldHeadlightVertexConstants, wvp, "uWvp"),
    FIELD(WorldHeadlightVertexConstants, headlightWvp, "uHeadlightWvp"),
    FIELD(WorldHeadlightVertexConstants, textureOffset, "uTextureOffset"),
};
const UniformField s_worldReflectVertex[] = {
    FIELD(WorldReflectVertexConstants, wvp, "uWvp"),
};
const UniformField s_worldHeadlightReflectVertex[] = {
    FIELD(WorldHeadlightReflectVertexConstants, wvp, "uWvp"),
    FIELD(WorldHeadlightReflectVertexConstants, headlightWvp, "uHeadlightWvp"),
};
const UniformField s_worldBoneVertex[] = {
    FIELD(WorldBoneVertexConstants, wvp, "uWvp"),
    FIELD(WorldBoneVertexConstants, localEyePos, "uLocalEyePos"),
    FIELD(WorldBoneVertexConstants, harmonic, "uHarmonic"),
    FIELD(WorldBoneVertexConstants, diffuseMin, "uDiffuseMin"),
    FIELD(WorldBoneVertexConstants, diffuseRange, "uDiffuseRange"),
    FIELD(WorldBoneVertexConstants, bones, "uBones"),
};
const UniformField s_carVertex[] = {
    FIELD(CarVertexConstants, wvp, "uWvp"),
    FIELD(CarVertexConstants, worldView, "uWorldView"),
    FIELD(CarVertexConstants, localEyePos, "uLocalEyePos"),
    FIELD(CarVertexConstants, harmonic, "uHarmonic"),
    FIELD(CarVertexConstants, diffuseMin, "uDiffuseMin"),
    FIELD(CarVertexConstants, diffuseRange, "uDiffuseRange"),
    FIELD(CarVertexConstants, specularMin, "uSpecularMin"),
    FIELD(CarVertexConstants, specularRange, "uSpecularRange"),
    FIELD(CarVertexConstants, powers, "uPowers"),
};

const UniformField s_fixedMultiFragment[] = {
    FIELD(FixedMultiFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(FixedMultiFragmentConstants, textureMask, "uTextureMask"),
    FIELD(FixedMultiFragmentConstants, scale, "uScale"),
    FIELD(FixedMultiFragmentConstants, addMask, "uAddMask"),
    FIELD(FixedMultiFragmentConstants, keep, "uKeep"),
    FIELD(FixedMultiFragmentConstants, add, "uAdd"),
    FIELD(FixedMultiFragmentConstants, addAlpha, "uAddAlpha"),
    FIELD(FixedMultiFragmentConstants, keepAlpha, "uKeepAlpha"),
    FIELD(FixedMultiFragmentConstants, bias, "uBias"),
    FIELD(FixedMultiFragmentConstants, biasColor, "uBiasColor"),
    FIELD(FixedMultiFragmentConstants, dot, "uDot"),
};

const UniformField s_fixedFragment[] = {
    FIELD(FixedFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(FixedFragmentConstants, textureMask, "uTextureMask"),
    FIELD(FixedFragmentConstants, scale, "uScale"),
    FIELD(FixedFragmentConstants, addMask, "uAddMask"),
    FIELD(FixedFragmentConstants, fogColor, "uFogColor"),
};
const UniformField s_worldFragment[] = {
    FIELD(WorldFragmentConstants, alphaTest, "uAlphaTest"),
};
const UniformField s_worldHeadlightFragment[] = {
    FIELD(WorldHeadlightFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(WorldHeadlightFragmentConstants, headlightColor, "uHeadlightColor"),
};
const UniformField s_carFragment[] = {
    FIELD(CarFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(CarFragmentConstants, envmapMin, "uEnvmapMin"),
    FIELD(CarFragmentConstants, envmapRange, "uEnvmapRange"),
};
const UniformField s_filterFragment[] = {
    FIELD(FilterFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(FilterFragmentConstants, weights, "uWeights"),
    FIELD(FilterFragmentConstants, blendFactor, "uBlendFactor"),
};
const UniformField s_cworldVertex[] = {
    FIELD(CWorldVertexConstants, wvp, "uWvp"),
    FIELD(CWorldVertexConstants, textureOffset, "uTextureOffset"),
    FIELD(CWorldVertexConstants, powerBrightness, "uPowerBrightness"),
};
const UniformField s_cworldHeadlightVertex[] = {
    FIELD(CWorldHeadlightVertexConstants, wvp, "uWvp"),
    FIELD(CWorldHeadlightVertexConstants, textureOffset, "uTextureOffset"),
    FIELD(CWorldHeadlightVertexConstants, powerBrightness, "uPowerBrightness"),
    FIELD(CWorldHeadlightVertexConstants, headlightWvp, "uHeadlightWvp"),
};
const UniformField s_cworldHeadlightFragment[] = {
    FIELD(CWorldHeadlightFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(CWorldHeadlightFragmentConstants, scale, "uScale"),
    FIELD(CWorldHeadlightFragmentConstants, headlight, "uHeadlight"),
};
const UniformField s_cucapVertex[] = {
    FIELD(CUcapVertexConstants, wvp, "uWvp"),
    FIELD(CUcapVertexConstants, bones, "uBones"),
    FIELD(CUcapVertexConstants, pcaX, "uPcaX"),
    FIELD(CUcapVertexConstants, pcaY, "uPcaY"),
    FIELD(CUcapVertexConstants, pcaZ, "uPcaZ"),
};

const UniformField s_ccarVertex[] = {
    FIELD(CCarVertexConstants, wvp, "uWvp"),
    FIELD(CCarVertexConstants, harmonic, "uHarmonic"),
    FIELD(CCarVertexConstants, localEyePos, "uLocalEyePos"),
    FIELD(CCarVertexConstants, diffuseMin, "uDiffuseMin"),
    FIELD(CCarVertexConstants, diffuseRange, "uDiffuseRange"),
    FIELD(CCarVertexConstants, powers, "uPowers"),
    FIELD(CCarVertexConstants, clampAndScales, "uClampAndScales"),
    FIELD(CCarVertexConstants, flakes, "uFlakes"),
};
const UniformField s_ccarReflectVertex[] = {
    FIELD(CCarReflectVertexConstants, wvp, "uWvp"),
    FIELD(CCarReflectVertexConstants, harmonic, "uHarmonic"),
    FIELD(CCarReflectVertexConstants, localEyePos, "uLocalEyePos"),
    FIELD(CCarReflectVertexConstants, diffuseMin, "uDiffuseMin"),
    FIELD(CCarReflectVertexConstants, diffuseRange, "uDiffuseRange"),
    FIELD(CCarReflectVertexConstants, powers, "uPowers"),
    FIELD(CCarReflectVertexConstants, clampAndScales, "uClampAndScales"),
    FIELD(CCarReflectVertexConstants, flakes, "uFlakes"),
    FIELD(CCarReflectVertexConstants, worldView, "uWorldView"),
    FIELD(CCarReflectVertexConstants, envmapMin, "uEnvmapMin"),
    FIELD(CCarReflectVertexConstants, envmapRange, "uEnvmapRange"),
};
const UniformField s_ccarFragment[] = {
    FIELD(CCarFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(CCarFragmentConstants, vinylScales, "uVinylScales"),
};
const UniformField s_cparticleVertex[] = {
    FIELD(CParticleVertexConstants, wvp, "uWvp"),
    FIELD(CParticleVertexConstants, worldView, "uWorldView"),
    FIELD(CParticleVertexConstants, textureOffset, "uTextureOffset"),
    FIELD(CParticleVertexConstants, mode, "uMode"),
};
const UniformField s_cparticleFragment[] = {
    FIELD(CParticleFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(CParticleFragmentConstants, ambient, "uAmbient"),
};
const UniformField s_cskyVertex[] = {
    FIELD(CSkyVertexConstants, wvp, "uWvp"),
    FIELD(CSkyVertexConstants, fogFalloff, "uFogFalloff"),
};
const UniformField s_cskyFragment[] = {
    FIELD(CSkyFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(CSkyFragmentConstants, fogColour, "uFogColour"),
    FIELD(CSkyFragmentConstants, powerBrightness, "uPowerBrightness"),
    FIELD(CSkyFragmentConstants, eyePos, "uEyePos"),
    FIELD(CSkyFragmentConstants, time, "uTime"),
};
const UniformField s_cscreenFragment[] = {
    FIELD(CScreenFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(CScreenFragmentConstants, debug, "uDebug"),
};
const UniformField s_cworldFragment[] = {
    FIELD(CWorldFragmentConstants, alphaTest, "uAlphaTest"),
    FIELD(CWorldFragmentConstants, scale, "uScale"),
};
#define BLENDFACTOR(type) uint16_t(offsetof(type, blendFactor) / sizeof(float))
const UniformField s_clearFragment[] = {
    FIELD(ClearFragmentConstants, color, "uColor"),
};

const VertexProgramInfo s_vertexPrograms[VpCount] = {
    { "ff_v", FLOATS(FixedVertexConstants), COUNT(s_fixedVertex), s_fixedVertex },
    { "ff_screen_v", FLOATS(FixedVertexConstants), COUNT(s_fixedVertex), s_fixedVertex },
    { "world_v", FLOATS(WorldVertexConstants), COUNT(s_worldVertex), s_worldVertex },
    { "world_proj_v", FLOATS(WorldVertexConstants), COUNT(s_worldVertex), s_worldVertex },
    { "worldheadlight_v", FLOATS(WorldHeadlightVertexConstants), COUNT(s_worldHeadlightVertex), s_worldHeadlightVertex },
    { "worldreflect_v", FLOATS(WorldReflectVertexConstants), COUNT(s_worldReflectVertex), s_worldReflectVertex },
    { "worldheadlightreflect_v", FLOATS(WorldHeadlightReflectVertexConstants), COUNT(s_worldHeadlightReflectVertex),
      s_worldHeadlightReflectVertex },
    { "worldbone_v", FLOATS(WorldBoneVertexConstants), COUNT(s_worldBoneVertex), s_worldBoneVertex },
    { "car_v", FLOATS(CarVertexConstants), COUNT(s_carVertex), s_carVertex },
    { "filter_v", 0, 0, nullptr },
    { "clearz_v", 0, 0, nullptr },
    { "cworld_v", FLOATS(CWorldVertexConstants), COUNT(s_cworldVertex), s_cworldVertex },
    { "cscreen_v", 0, 0, nullptr },
    { "ccar_v", FLOATS(CCarVertexConstants), COUNT(s_ccarVertex), s_ccarVertex },
    { "cmask_v", FLOATS(WorldReflectVertexConstants), COUNT(s_worldReflectVertex), s_worldReflectVertex },
    { "cparticle_v", FLOATS(CParticleVertexConstants), COUNT(s_cparticleVertex), s_cparticleVertex },
    { "csky_v", FLOATS(CSkyVertexConstants), COUNT(s_cskyVertex), s_cskyVertex },
    { "cucap_v", FLOATS(CUcapVertexConstants), COUNT(s_cucapVertex), s_cucapVertex },
    { "cworldhl_v", FLOATS(CWorldHeadlightVertexConstants), COUNT(s_cworldHeadlightVertex), s_cworldHeadlightVertex },
    { "ccar_reflect_v", FLOATS(CCarReflectVertexConstants), COUNT(s_ccarReflectVertex), s_ccarReflectVertex },
    { "ff_fog_v", FLOATS(FixedVertexConstants), COUNT(s_fixedVertex), s_fixedVertex },
    { "ff_multi_v", FLOATS(FixedVertexConstants), COUNT(s_fixedVertex), s_fixedVertex },
    { "ff_haze_v", FLOATS(FixedVertexConstants), COUNT(s_fixedVertex), s_fixedVertex },
    { "ff_near_v", FLOATS(FixedVertexConstants), COUNT(s_fixedVertex), s_fixedVertex },
    { "ff_fog_near_v", FLOATS(FixedVertexConstants), COUNT(s_fixedVertex), s_fixedVertex },
};

const FragmentProgramInfo s_fragmentPrograms[FpCount] = {
    { "ff_color_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 0, 0 },
    { "ff_tex_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "ff_proj_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "world_f", FLOATS(WorldFragmentConstants), COUNT(s_worldFragment), s_worldFragment, 1, 0 },
    { "world_proj_f", FLOATS(WorldFragmentConstants), COUNT(s_worldFragment), s_worldFragment, 1, 0 },
    { "worldheadlight_f", FLOATS(WorldHeadlightFragmentConstants), COUNT(s_worldHeadlightFragment),
      s_worldHeadlightFragment, 3, 0 },
    { "worldreflect_f", FLOATS(WorldFragmentConstants), COUNT(s_worldFragment), s_worldFragment, 2, 0 },
    { "worldheadlightreflect_f", FLOATS(WorldHeadlightFragmentConstants), COUNT(s_worldHeadlightFragment),
      s_worldHeadlightFragment, 4, 0 },
    { "world_f", FLOATS(WorldFragmentConstants), COUNT(s_worldFragment), s_worldFragment, 1, 0 },
    { "car_f", FLOATS(CarFragmentConstants), COUNT(s_carFragment), s_carFragment, 2, 0 },
    { "filter1_f", FLOATS(FilterFragmentConstants), COUNT(s_filterFragment), s_filterFragment, 1,
      BLENDFACTOR(FilterFragmentConstants) },
    { "filter2_f", FLOATS(FilterFragmentConstants), COUNT(s_filterFragment), s_filterFragment, 2,
      BLENDFACTOR(FilterFragmentConstants) },
    { "filter3_f", FLOATS(FilterFragmentConstants), COUNT(s_filterFragment), s_filterFragment, 3,
      BLENDFACTOR(FilterFragmentConstants) },
    { "filter4_f", FLOATS(FilterFragmentConstants), COUNT(s_filterFragment), s_filterFragment, 4,
      BLENDFACTOR(FilterFragmentConstants) },
    { "clear_f", FLOATS(ClearFragmentConstants), COUNT(s_clearFragment), s_clearFragment, 0, 0 },
    { "cworld_f", FLOATS(CWorldFragmentConstants), COUNT(s_cworldFragment), s_cworldFragment, 1, 0 },
    { "cscreen_f", FLOATS(CScreenFragmentConstants), COUNT(s_cscreenFragment), s_cscreenFragment, 1, 0 },
    { "ccar_f", FLOATS(CCarFragmentConstants), COUNT(s_ccarFragment), s_ccarFragment, 1, 0 },
    { "cmask_f", FLOATS(WorldFragmentConstants), COUNT(s_worldFragment), s_worldFragment, 2, 0 },
    { "cparticle_f", FLOATS(CParticleFragmentConstants), COUNT(s_cparticleFragment), s_cparticleFragment, 1, 0 },
    { "csky_f", FLOATS(CSkyFragmentConstants), COUNT(s_cskyFragment), s_cskyFragment, 2, 0 },
    { "cworldhl_f", FLOATS(CWorldHeadlightFragmentConstants), COUNT(s_cworldHeadlightFragment),
      s_cworldHeadlightFragment, 3, 0 },
    { "ccar_reflect_f", FLOATS(CCarFragmentConstants), COUNT(s_ccarFragment), s_ccarFragment, 2, 0 },
    { "filter4_sq_f", FLOATS(FilterFragmentConstants), COUNT(s_filterFragment), s_filterFragment, 4, 0 },
    { "cpip_f", FLOATS(CScreenFragmentConstants), COUNT(s_cscreenFragment), s_cscreenFragment, 2, 0 },
    { "ff_color_fog_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 0, 0 },
    { "ff_tex_fog_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "ff_proj_fog_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "ff_multi_f", FLOATS(FixedMultiFragmentConstants), COUNT(s_fixedMultiFragment), s_fixedMultiFragment, 4, 0 },
    { "ff_blend_fog_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "ff_blend_proj_fog_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "ff_multi_one_f", FLOATS(FixedMultiFragmentConstants), COUNT(s_fixedMultiFragment), s_fixedMultiFragment, 1, 0 },
    { "ff_multi_simple_f", FLOATS(FixedMultiFragmentConstants), COUNT(s_fixedMultiFragment), s_fixedMultiFragment, 4, 0 },
    { "ff_multi_sum_f", FLOATS(FixedMultiFragmentConstants), COUNT(s_fixedMultiFragment), s_fixedMultiFragment, 4, 0 },
    { "ff_mod_fog_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "ff_multi_mix_f", FLOATS(FixedMultiFragmentConstants), COUNT(s_fixedMultiFragment), s_fixedMultiFragment, 2, 0 },
    { "ff_haze_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
    { "ff_multi_twice_f", FLOATS(FixedMultiFragmentConstants), COUNT(s_fixedMultiFragment), s_fixedMultiFragment, 2, 0 },
    { "ff_ramp_f", FLOATS(FixedFragmentConstants), COUNT(s_fixedFragment), s_fixedFragment, 1, 0 },
};

const char* const s_inputNames[UsageCount] = {
    "aPosition", "aNormal", "aColor", "aTex0", "aTex1", "aTex2", "aTex3", "aWeight", "aIndex", "aTex4", "aTex5",
    "aTex6", "aTex7", "aTex8"
};

enum
{
    MaxLayouts = 64
};

VertexLayout            s_layouts[MaxLayouts];
std::atomic<uint32_t>   s_layoutCount{0};

}

const VertexProgramInfo& vertexProgram(VertexProgram program)
{
    return s_vertexPrograms[program < VpCount ? program : 0];
}

const FragmentProgramInfo& fragmentProgram(FragmentProgram program)
{
    return s_fragmentPrograms[program < FpCount ? program : 0];
}

const char* factorSuffix(FactorOutput output)
{
    static const char* const s_suffixes[FactorCount] = { "", "_bfcolor", "_bfalpha", "_bfscale" };
    return output < FactorCount ? s_suffixes[output] : "";
}

const char* inputName(Usage usage)
{
    return usage < UsageCount ? s_inputNames[usage] : "";
}

bool g_fogPrograms = false;

uint8_t registerLayout(const VertexLayout& layout)
{
    static std::atomic_flag s_registering = ATOMIC_FLAG_INIT;
    struct Guard { Guard() { while (s_registering.test_and_set(std::memory_order_acquire)) {} } ~Guard() { s_registering.clear(std::memory_order_release); } } guard;
    VertexLayout key;
    memset(&key, 0, sizeof(key));
    key.stride = layout.stride;
    key.count = layout.count < MaxVertexElements ? layout.count : uint8_t(MaxVertexElements);
    key.positionT = layout.positionT;
    memcpy(key.extraStrides, layout.extraStrides, sizeof(key.extraStrides));
    memcpy(key.elements, layout.elements, key.count * sizeof(VertexElement));
    const uint32_t count = s_layoutCount.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < count; ++i)
    {
        if (memcmp(&s_layouts[i], &key, sizeof(key)) == 0)
            return uint8_t(i);
    }
    if (count == MaxLayouts)
        fatal("too many vertex layouts");
    s_layouts[count] = key;
    s_layoutCount.store(count + 1, std::memory_order_release);
    return uint8_t(count);
}

const VertexLayout& layout(uint8_t id)
{
    return s_layouts[id < MaxLayouts ? id : 0];
}

static uint8_t generatedTexLayout(uint8_t id, Usage source, std::atomic<uint16_t>* s_variants)
{
    std::atomic<uint16_t>& variant = s_variants[id < MaxLayouts ? id : 0];
    if (const uint16_t known = variant.load(std::memory_order_acquire))
        return uint8_t(known - 1);
    VertexLayout l = layout(id);
    const VertexElement* from = nullptr;
    for (uint32_t i = 0; i < l.count; ++i)
        if (l.elements[i].usage == source)
            from = &l.elements[i];
    if (from)
    {
        VertexElement generated = *from;
        generated.usage = UsageTex0;
        uint32_t at = 0;
        while (at < l.count && l.elements[at].usage != UsageTex0)
            ++at;
        if (at == l.count && l.count < MaxVertexElements)
            ++l.count;
        if (at < l.count)
            l.elements[at] = generated;
    }
    const uint8_t result = registerLayout(l);
    variant.store(uint16_t(result + 1), std::memory_order_release);
    return result;
}

uint8_t positionTexLayout(uint8_t id)
{
    static std::atomic<uint16_t> s_variants[MaxLayouts];    // id + 1
    return generatedTexLayout(id, UsagePosition, s_variants);
}

uint8_t texApartLayout(uint8_t id, uint32_t* stream)
{
    static std::atomic<uint16_t> s_variants[MaxLayouts];    // 1 + (id << 2 | stream)
    std::atomic<uint16_t>& variant = s_variants[id < MaxLayouts ? id : 0];
    uint16_t known = variant.load(std::memory_order_acquire);
    if (!known)
    {
        VertexLayout l = layout(id);
        const VertexElement* position = nullptr;
        VertexElement* tex = nullptr;
        for (uint32_t i = 0; i < l.count; ++i)
        {
            if (l.elements[i].usage == UsagePosition)
                position = &l.elements[i];
            else if (l.elements[i].usage == UsageTex0)
                tex = &l.elements[i];
        }
        uint32_t free = 1;
        while (free <= MaxExtraStreams && l.extraStrides[free - 1])
            ++free;
        const bool apart = position && tex && !position->stream && !tex->stream && tex->offset == position->offset && free <= MaxExtraStreams;
        if (apart)
        {
            tex->stream = uint8_t(free);
            l.extraStrides[free - 1] = l.stride;
        }
        known = uint16_t(1 + (uint32_t(apart ? registerLayout(l) : id) << 2 | (apart ? free : 0)));
        variant.store(known, std::memory_order_release);
    }
    *stream = (known - 1) & 3;
    return uint8_t((known - 1) >> 2);
}

uint8_t normalTexLayout(uint8_t id)
{
    static std::atomic<uint16_t> s_variants[MaxLayouts];
    return generatedTexLayout(id, UsageNormal, s_variants);
}

uint8_t remapTexLayout(uint8_t id, const uint8_t sets[4])
{
    static std::atomic<uint32_t> s_known[32];   // key + 1 in the high half, the layout in the low byte
    const uint32_t key = uint32_t(id) << 8 | (sets[0] & 3) | (sets[1] & 3) << 2 | (sets[2] & 3) << 4 | (sets[3] & 3) << 6;
    if (key == (uint32_t(id) << 8 | 0xe4))
        return id;
    std::atomic<uint32_t>& known = s_known[(key ^ key >> 5) % 32];
    const uint32_t hit = known.load(std::memory_order_acquire);
    if (hit >> 8 == key + 1)
        return uint8_t(hit);
    const VertexLayout& from = layout(id);
    VertexLayout l = from;
    l.count = 0;
    for (uint32_t i = 0; i < from.count; ++i)
        if (from.elements[i].usage < UsageTex0 || from.elements[i].usage > UsageTex3)
            l.elements[l.count++] = from.elements[i];
    for (uint32_t n = 0; n < 4; ++n)
        for (uint32_t i = 0; i < from.count && l.count < MaxVertexElements; ++i)
            if (from.elements[i].usage == UsageTex0 + (sets[n] & 3))
            {
                l.elements[l.count] = from.elements[i];
                l.elements[l.count++].usage = uint8_t(UsageTex0 + n);
                break;
            }
    for (uint32_t i = l.count; i < MaxVertexElements; ++i)
        l.elements[i] = VertexElement();
    const uint8_t result = registerLayout(l);
    known.store((key + 1) << 8 | result, std::memory_order_release);
    return result;
}

uint8_t minAlpha(const TextureStorage& texture)
{
    const TextureDesc& d = texture.desc;
    if (d.cube || d.target || !d.levels || d.levels > 16 || texture.uploads.load(std::memory_order_acquire))
        return 0;
    uint8_t lowest = 255;
    for (uint32_t level = 0; level < d.levels; ++level)
    {
        const uint8_t a = texture.levelAlpha[level].load(std::memory_order_relaxed);
        lowest = a < lowest ? a : lowest;
    }
    return lowest;
}

float* allocateConstants(Frame& frame, uint32_t count, uint32_t* offset)
{
    if (frame.constantCount + count > frame.constantCapacity)
        return nullptr;
    *offset = frame.constantCount;
    frame.constantCount += count;
    return frame.constants + *offset;
}

void* allocateVertices(Frame& frame, uint32_t bytes)
{
    const uint32_t start = (frame.vertexBytes + 15) & ~15u;
    if (start + bytes > frame.vertexCapacity)
        return nullptr;
    frame.vertexBytes = start + bytes;
    return frame.vertices + start;
}

}}
