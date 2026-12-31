// Recorded frames: the game thread appends state changes and draws to the frame's stream (d3d9_device.cpp,
// d3dx9.cpp); the render thread replays them into a mirror of the device and effect state and resolves each draw
// (programs, fixed function, alpha test, blend factor, constants) before the frame is drawn.

#include <winapi/d3d9_internal.h>
#include <platform/config.h>
#include <platform/log.h>
#include <platform/perf.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace win32 { namespace d3d9
{

static_assert(sizeof(DrawRecord) % 4 == 0, "DrawRecord is whole words");
static_assert(sizeof(FixedState) % 4 == 0, "FixedState is whole words");

#ifndef __vita__
bool g_bancTrace = false;
#endif

static std::atomic<bool> s_inFrontend{false};
static std::atomic<bool> s_inMenu{false};

void setMenuState(bool frontend, bool menu)
{
    s_inFrontend.store(frontend, std::memory_order_relaxed);
    s_inMenu.store(menu, std::memory_order_relaxed);
}

bool inFrontend()
{
    return s_inFrontend.load(std::memory_order_relaxed);
}

bool inMenu()
{
    return s_inMenu.load(std::memory_order_relaxed);
}

namespace
{

enum : DWORD
{
    D3DRS_ZENABLE = 7, D3DRS_ZWRITEENABLE = 14, D3DRS_ALPHATESTENABLE = 15, D3DRS_SRCBLEND = 19,
    D3DRS_DESTBLEND = 20, D3DRS_CULLMODE = 22, D3DRS_ZFUNC = 23, D3DRS_ALPHAREF = 24, D3DRS_ALPHAFUNC = 25,
    D3DRS_ALPHABLENDENABLE = 27, D3DRS_FOGENABLE = 28, D3DRS_TEXTUREFACTOR = 60, D3DRS_LIGHTING = 137,
    D3DRS_COLORWRITEENABLE = 168, D3DRS_BLENDOP = 171, D3DRS_BLENDFACTOR = 193,

    D3DSAMP_ADDRESSU = 1, D3DSAMP_ADDRESSV = 2, D3DSAMP_MAGFILTER = 5, D3DSAMP_MINFILTER = 6, D3DSAMP_MIPFILTER = 7, D3DSAMP_MIPMAPLODBIAS = 8
};

const float s_identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

// The recording of frame n is s_streams[n % StreamCount]; s_resolved: the last frame resolved.
const uint32_t StreamCount = 4;
Stream s_streams[StreamCount];
std::atomic<uint32_t> s_resolved{0};

uint8_t address(DWORD mode)
{
    switch (mode)
    {
    case 2:  return render::AddressMirror;
    case 3:
    case 4:  return render::AddressClamp;
    case 5:  return render::AddressMirror;
    default: return render::AddressWrap;
    }
}

render::Sampler sampler(const DWORD* states)
{
    render::Sampler s;
    s.addressU = address(states[D3DSAMP_ADDRESSU]);
    s.addressV = address(states[D3DSAMP_ADDRESSV]);
    s.filter = uint8_t((states[D3DSAMP_MINFILTER] >= 2 ? 1 : 0) | (states[D3DSAMP_MAGFILTER] >= 2 ? 2 : 0));
    s.mip = uint8_t(states[D3DSAMP_MIPFILTER] >= 2 ? render::MipLinear
                  : states[D3DSAMP_MIPFILTER] == 1 ? render::MipPoint : render::MipNone);
    float bias;
    memcpy(&bias, &states[D3DSAMP_MIPMAPLODBIAS], sizeof(bias));
    if (bias != 0.0f && bias > -16.0f && bias < 16.0f)
    {
        const int field = int(bias * 8.0f + 31.5f);
        s.mip = uint8_t(s.mip | (field < 1 ? 1 : field > 63 ? 63 : field) << 2);
    }
    return s;
}

// The device sampler states written after the pass (bits: Device::deviceSamplers of the stage) replace the pass's.
void deviceSampler(const DWORD* states, uint32_t bits, render::Sampler& s)
{
    const render::Sampler d = sampler(states);
    if (bits & DeviceAddressU)
        s.addressU = d.addressU;
    if (bits & DeviceAddressV)
        s.addressV = d.addressV;
    if (bits & DeviceMinFilter)
        s.filter = uint8_t((s.filter & ~1) | (d.filter & 1));
    if (bits & DeviceMagFilter)
        s.filter = uint8_t((s.filter & ~2) | (d.filter & 2));
    if (bits & DeviceMipFilter)
        s.mip = uint8_t((s.mip & ~3) | (d.mip & 3));
}

void color(DWORD argb, float out[4])
{
    out[0] = float((argb >> 16) & 255) / 255.0f;
    out[1] = float((argb >> 8) & 255) / 255.0f;
    out[2] = float(argb & 255) / 255.0f;
    out[3] = float(argb >> 24) / 255.0f;
}

// What the constants of a draw depend on; equal keys reuse the previous constants.
struct ConstantsKey
{
    uint32_t    source;         // 0 fixed function, else the effect's block and pass
    uint32_t    version;
    DWORD       alphaFunc, alphaRef;
    float       blendFactor[4];
    uint8_t     vertexProgram, fragmentProgram, texComponents, alphaTest;
};

static_assert(sizeof(ConstantsKey) % 4 == 0, "ConstantsKey is whole words");

// What the alpha test elision found for an alpha-tested draw.
enum AlphaResult : uint8_t
{
    AlphaElided,            // discards nothing: drawn without the test
    AlphaProgram,           // a program whose alpha is not bounded here (fixed function, worldbone, filter)
    AlphaFunction,          // LESS, LESSEQUAL or NEVER
    AlphaTexture,           // no texture, or its smallest alpha is 0 or unknown
    AlphaVertex,            // vertex alpha 0 or unknown
    AlphaCarConstants,      // car pass without a lower bound of its diffuse alpha
    AlphaThreshold,         // the smallest alpha can fail the test
    AlphaResultCount
};

const char* const s_alphaNames[AlphaResultCount] = {
    "elided", "program", "function", "texture", "vertex", "car constants", "threshold"
};

// Render thread only.
class Resolver
{
public:
    void resolve(render::Frame& frame);

private:
    bool fillState(render::Frame& frame, const DrawRecord& record, render::DrawCall& draw);
    AlphaResult alphaTestResult(const DrawRecord& record, const render::DrawCall& draw, const float test[2],
                                const float* own, const float* shared) const;
    void compare(render::Frame& frame, uint32_t first, uint32_t reference, uint32_t count);
    // The camera and projection matrices in the frame's constants, one copy for the draws in a row that share them.
    uint32_t viewMatrices(render::Frame& f)
    {
        const float* now[2] = { reinterpret_cast<const float*>(m_state.transforms[TransformCamera].m),
                                reinterpret_cast<const float*>(m_state.transforms[TransformProjection].m) };
        if (m_viewAt != render::NoConstants && !memcmp(f.constants + m_viewAt, now[0], 64)
            && !memcmp(f.constants + m_viewAt + 16, now[1], 64))
            return m_viewAt;
        float* p = render::allocateConstants(f, 32, &m_viewAt);
        if (!p)
            return m_viewAt = render::NoConstants;
        memcpy(p, now[0], 64);
        memcpy(p + 16, now[1], 64);
        return m_viewAt;
    }
    const float* block(uint16_t id) const
    {
        return id < m_blocks.size() && !m_blocks[id].empty() ? m_blocks[id].data() : nullptr;
    }

    FixedState                      m_state = {};
    Mirror                          m_unmirrored;   // of m_state, between CmdMirror and CmdMirrorEnd
    DWORD                           m_unmirroredCull = 0, m_unmirroredClip = 0;
    std::vector<std::vector<float>> m_blocks;       // effect value blocks by id
    uint32_t                        m_fixedVersion = 1, m_effectVersion = 1;
    const render::TextureStorage*   m_lastTexture = nullptr;    // stage 0 of the last fixed-function draw
    uint32_t                        m_lastEffect = 0;
    bool                            m_keyValid = false;
    ConstantsKey                    m_key = {};
    uint32_t                        m_vertexConstants = render::NoConstants;
    uint32_t                        m_viewAt = render::NoConstants;
    uint32_t                        m_fragmentConstants = render::NoConstants;
    uint32_t                        m_alphaFrames = 0;
    uint32_t                        m_alphaCounts[AlphaResultCount] = {};   // timing_log: alpha-tested draws
};

Resolver s_resolver;

const uint32_t FrameVertexScan = 4096;      // most vertices of a frame-arena draw scanned for their alpha
const uint8_t BufferScans = 4;              // scans of one vertex buffer before its alpha counts as unknown

// Smallest vertex alpha a draw reads (the alpha byte of its colour element), 0 when unknown. Vertex buffers: the
// smallest over the whole buffer at the element's position, kept until the buffer is written in place again.
uint8_t vertexAlpha(const DrawRecord& record, const render::DrawCall& draw)
{
    const render::VertexLayout& l = render::layout(record.layout);
    const render::VertexElement* color = nullptr;
    for (uint32_t i = 0; i < l.count; ++i)
    {
        if (l.elements[i].usage == render::UsageColor
            && (l.elements[i].type == render::TypeColor || l.elements[i].type == render::TypeUByte4N))
            color = &l.elements[i];
    }
    if (!color || !l.stride || !draw.vertices || color->stream)
        return 0;
    const uint32_t stride = l.stride;
    render::BufferStorage* b = const_cast<render::BufferStorage*>(record.vertexStorage);
    if (!b)
    {
        if (draw.vertexCount > FrameVertexScan)
            return 0;
        const uint8_t* p = static_cast<const uint8_t*>(draw.vertices) + color->offset + 3;
        uint8_t lowest = 255;
        for (uint32_t i = 0; i < draw.vertexCount && lowest; ++i)
            lowest = p[size_t(i) * stride] < lowest ? p[size_t(i) * stride] : lowest;
        return lowest;
    }
    const ptrdiff_t start = static_cast<const uint8_t*>(draw.vertices) - static_cast<const uint8_t*>(b->data);
    if (start < 0 || uint32_t(start) >= b->size)
        return 0;
    const uint32_t offset = uint32_t(start + color->offset + 3) % stride;
    const uint32_t writes = b->writes.load(std::memory_order_acquire);
    if (b->alphaWrites == writes && b->alphaStride == stride && b->alphaOffset == offset)
        return b->alpha;
    if (b->alphaScans >= BufferScans)
        return 0;
    ++b->alphaScans;
    const uint8_t* data = static_cast<const uint8_t*>(b->data);
    uint8_t lowest = 255;
    for (uint32_t i = offset; i < b->size && lowest; i += stride)
        lowest = data[i] < lowest ? data[i] : lowest;
    b->alphaWrites = writes;
    b->alphaStride = uint16_t(stride);
    b->alphaOffset = uint16_t(offset);
    b->alpha = lowest;
    return lowest;
}

// Whether the alpha test of a draw (discard when test[0] * saturate(alpha) < test[1]) discards no fragment.
AlphaResult Resolver::alphaTestResult(const DrawRecord& record, const render::DrawCall& draw, const float test[2],
                                      const float* own, const float* shared) const
{
    const render::DrawState& state = draw.state;
    float alphaScale = 2.0f;
    bool carbonWorld = false;
    bool texAlphaOnly = false;
    switch (state.fragmentProgram)
    {
    case render::FpWorldReflect:
    case render::FpWorldHeadlightReflect:
    case render::FpCSky:
        // Alpha 1: the programs discard when test[0] < test[1].
        return test[0] < test[1] ? AlphaThreshold : AlphaElided;
    case render::FpWorld:
    case render::FpWorldProjected:
    case render::FpWorldHeadlight:
        // Alpha = texel alpha * vertex alpha * 2, from programs that pass the vertex colour through.
        if (state.vertexProgram != render::VpWorld && state.vertexProgram != render::VpWorldProjected
            && state.vertexProgram != render::VpWorldHeadlight)
            return AlphaProgram;
        break;
    case render::FpCar:
        // Alpha = texel alpha * diffuse alpha * 2.
        if (state.vertexProgram != render::VpCar)
            return AlphaProgram;
        break;
    case render::FpCWorld:
    case render::FpCWorldHeadlight:
        // Carbon world: c.a = texel.a * lerp(vertex.a, uPowerBrightness.w, uPowerBrightness.z) (1x, no *2).
        if (state.vertexProgram != render::VpCWorld && state.vertexProgram != render::VpCWorldHeadlight)
            return AlphaProgram;
        alphaScale = 1.0f;
        carbonWorld = true;
        break;
    case render::FpCCar:
    case render::FpCCarReflect:
        // Carbon car: c.a = texel.a * vDiffuse.a (1x, no *2).
        if (state.vertexProgram != render::VpCCar && state.vertexProgram != render::VpCCarReflect)
            return AlphaProgram;
        alphaScale = 1.0f;
        break;
    case render::FpCScreen:
        // Carbon screen: c.a = texel.a (1x, no vertex colour).
        alphaScale = 1.0f;
        texAlphaOnly = true;
        break;
    default:
        return AlphaProgram;
    }
    if (test[0] <= 0.0f)
        return AlphaFunction;
    if (!state.textures[0])
        return AlphaTexture;
    const uint8_t texel = render::minAlpha(*state.textures[0]);
    if (!texel)
        return AlphaTexture;
    float factor;
    if (texAlphaOnly)
    {
        factor = 1.0f;
    }
    else if (state.fragmentProgram == render::FpCar || state.fragmentProgram == render::FpCCar
             || state.fragmentProgram == render::FpCCarReflect)
    {
        float diffuse;
        if (!own || !effectCarDiffuseAlpha(record.effect, own, shared, &diffuse))
            return AlphaCarConstants;
        // Rounded down to a multiple of 1/255.
        factor = float(int(diffuse * 255.0f)) / 255.0f;
    }
    else if (carbonWorld)
    {
        float overrideFlag = 0.0f, overrideAlpha = 0.0f;
        if (!effectCarbonWorldAlpha(own, &overrideFlag, &overrideAlpha))
            return AlphaProgram;
        if (overrideFlag == 1.0f)
        {
            factor = overrideAlpha < 0.0f ? 0.0f : overrideAlpha > 1.0f ? 1.0f : overrideAlpha;
        }
        else
        {
            const uint8_t vertex = vertexAlpha(record, draw);
            if (!vertex && overrideFlag == 0.0f)
                return AlphaVertex;
            const float va = float(vertex) / 255.0f;
            factor = overrideFlag == 0.0f ? va : (va + (overrideAlpha - va) * overrideFlag);
            factor = factor < 0.0f ? 0.0f : factor > 1.0f ? 1.0f : factor;
        }
    }
    else
    {
        const uint8_t vertex = vertexAlpha(record, draw);
        if (!vertex)
            return AlphaVertex;
        factor = float(vertex) / 255.0f;
    }
    // Two steps below the lowest product for filtering and interpolation rounding.
    const float lowest = float(texel) / 255.0f * factor * alphaScale - 2.0f / 255.0f;
    return test[0] * std::min(lowest, 1.0f) >= test[1] ? AlphaElided : AlphaThreshold;
}

// The colour alpha of the first vertex of a draw.
static uint8_t firstVertexAlpha(const render::DrawCall& draw)
{
    const render::VertexLayout& l = render::layout(draw.state.layout);
    for (uint32_t i = 0; i < l.count; ++i)
        if (l.elements[i].usage == render::UsageColor && draw.vertices)
        {
            const uint32_t stream = l.elements[i].stream;
            const void* base = stream ? draw.streams[stream - 1] : draw.vertices;
            return base ? static_cast<const uint8_t*>(base)[l.elements[i].offset + 3] : 255;
        }
    return 255;
}

// Fog factor = out[0] - out[1] * clip w (the camera-space depth). LINEAR exactly; EXP and EXP2 as the line from 1 that
// reaches the same half fog distance.
static void fogConstants(const DWORD* rs, float out[4])
{
    float start, end, density;
    memcpy(&start, &rs[36], 4);
    memcpy(&end, &rs[37], 4);
    memcpy(&density, &rs[38], 4);
    const DWORD mode = rs[35] ? rs[35] : rs[140];
    if (mode != 3)
    {
        D3D_LOG_ONCE("d3d9: fog mode %u approximated by a linear one", mode);
        start = 0.0f;
        end = density > 0.0f ? (mode == 1 ? 1.3863f : 1.6651f) / density : 1.0e9f;
    }
    const float range = end - start;
    out[1] = range != 0.0f ? 1.0f / range : 0.0f;
    out[0] = range != 0.0f ? end / range : 1.0f;
    out[2] = out[3] = 0.0f;
}

bool Resolver::fillState(render::Frame& f, const DrawRecord& record, render::DrawCall& draw)
{
    render::DrawState& state = draw.state;
    memset(&state, 0, sizeof(state));
    const DWORD* rs = m_state.renderStates;
    const bool positionT = record.positionT != 0;
    state.layout = record.layout;
    state.primitive = record.primitive;
    state.colorMask = uint8_t(rs[D3DRS_COLORWRITEENABLE] & 0xf);
    state.depthEnable = rs[D3DRS_ZENABLE] ? 1 : 0;
    state.depthWrite = rs[D3DRS_ZWRITEENABLE] ? 1 : 0;
    state.depthFunc = uint8_t(rs[D3DRS_ZFUNC]);
    state.cullMode = uint8_t(rs[D3DRS_CULLMODE]);
    if (rs[D3DRS_BLENDOP] != 1)
        D3D_LOG_ONCE("d3d9: blend operation %u approximated by ADD", rs[D3DRS_BLENDOP]);

    bool alphaEnabled = rs[D3DRS_ALPHATESTENABLE] != 0;
    DWORD alphaRef = rs[D3DRS_ALPHAREF];
    uint32_t source = 0;
    uint32_t version = m_fixedVersion;
    FixedResult fixed = {};
    bool cameraTexture = false, normalTexture = false;
    bool noFog = false;         // a program with fog for a draw without
    uint8_t key0 = 0;           // vertices without a colour
    uint32_t multi = 0;         // texture stages of a full-screen effect
    float blendAlpha = 0.0f;
    const EffectDraw& effect = record.effect;
    const float* own = nullptr;
    const float* shared = nullptr;

    if (effect.kind != NoEffect)
    {
        own = block(effect.own);
        shared = block(effect.shared);
        if (!own)
        {
            D3D_LOG_ONCE("d3d9: effect draw without parameter values dropped");
            draw.count = 0;
            return true;
        }
        EffectBinding b;
        memset(&b, 0, sizeof(b));
        const bool projected = (m_state.stageStates[0][D3DTSS_TEXTURETRANSFORMFLAGS] & D3DTTFF_PROJECTED) != 0 &&
                               record.texComponents == 4;
        effectBinding(effect, own, shared, projected, b);
        state.vertexProgram = b.vertexProgram;
        state.fragmentProgram = b.fragmentProgram;
        for (uint32_t i = 0; i < b.samplerCount && i < render::MaxSamplers; ++i)
        {
            state.textures[i] = record.textures[i];
            state.samplers[i] = b.samplers[i];
            const int stage = record.deviceSamplers ? effectSamplerStage(effect, i) : -1;
            if (stage >= 0)
                deviceSampler(m_state.samplerStates[stage], record.deviceSamplers >> (stage * 8), state.samplers[i]);
        }
        if (b.deviceStates)
        {
            // Carbon: the pass set the render states on the device (d3dx9_fx.cpp applyPass).
            // debug_carbon_colors: no depth test or culling, to see whether those hide the geometry.
            static pf::LazyBool debugColors_setting;
            const bool debugColors = debugColors_setting.get("debug_carbon_colors", false);
            if (debugColors)
            {
                state.depthEnable = 0;
                state.cullMode = 1;
            }
            state.blendEnable = rs[D3DRS_ALPHABLENDENABLE] ? 1 : 0;
            state.srcBlend = uint8_t(rs[D3DRS_SRCBLEND]);
            state.dstBlend = uint8_t(rs[D3DRS_DESTBLEND]);
        }
        else
        {
            if (b.cullNone)
                state.cullMode = 1;
            if (b.depthOff)
                state.depthEnable = state.depthWrite = 0;
            state.blendEnable = b.blend ? 1 : 0;
            state.srcBlend = uint8_t(b.srcBlend);
            state.dstBlend = uint8_t(b.dstBlend);
            alphaEnabled = b.alphaTest;
            alphaRef = b.alphaRef;
        }
        // The pip composite blends with the mask's alpha (cpip_f): the effect's SRCALPHA / INVSRCALPHA states apply.
        source = 1u + effect.own + (uint32_t(effect.pass) << 16) + (uint32_t(effect.pad[1]) << 24);
        if (source != m_lastEffect)
            ++m_effectVersion;
        m_lastEffect = source;
        version = m_effectVersion;
    }
    else
    {
        if (rs[D3DRS_LIGHTING] && !positionT)
            D3D_LOG_ONCE("d3d9: fixed-function lighting is not emulated (vertex colours used)");
        const DWORD* tss = m_state.stageStates[0];
        const render::TextureStorage* texture = record.textures[0];
        if (texture != m_lastTexture)
            version = ++m_fixedVersion;
        m_lastTexture = texture;
        if (texture && texture->desc.cube)
        {
            D3D_LOG_ONCE("d3d9: cube texture on fixed-function stage 0 ignored");
            texture = nullptr;
        }
        if (m_state.stageStates[1][D3DTSS_COLOROP] != D3DTOP_DISABLE)
            if (!render::g_fogPrograms)
                D3D_LOG_ONCE("d3d9: fixed-function stages after 0 are not emulated");
        FixedStage stage = { tss[D3DTSS_COLOROP], tss[D3DTSS_COLORARG1], tss[D3DTSS_COLORARG2], tss[D3DTSS_ALPHAOP],
                             tss[D3DTSS_ALPHAARG1], tss[D3DTSS_ALPHAARG2], tss[D3DTSS_TEXTURETRANSFORMFLAGS],
                             texture != nullptr };
        fixed = resolveFixed(stage);
        state.vertexProgram = positionT ? render::VpFixedScreen : render::VpFixed;
        state.fragmentProgram = fixed.fragmentProgram;
        const DWORD generated = tss[D3DTSS_TEXCOORDINDEX] >> 16;
        if (generated && fixed.fragmentProgram != render::FpFixedColor && !positionT)
        {
            if (generated == 1)     // D3DTSS_TCI_CAMERASPACENORMAL
            {
                const uint8_t layout = render::normalTexLayout(state.layout);
                normalTexture = layout != state.layout;
                state.layout = layout;
            }
            else if (generated != 2)    // D3DTSS_TCI_CAMERASPACEPOSITION
                D3D_LOG_ONCE("d3d9: texture coordinate generation %u approximated by the camera-space position", generated);
            cameraTexture = true;
            if (!normalTexture)
                state.layout = render::positionTexLayout(state.layout);
        }
        if (positionT && fixed.fragmentProgram == render::FpFixedTexture)
        {
            uint8_t sets[4] = { uint8_t(tss[D3DTSS_TEXCOORDINDEX] & 3), 1, 2, 3 };
            uint32_t stages = 1;
            while (stages < 4 && m_state.stageStates[stages][D3DTSS_COLOROP] > D3DTOP_DISABLE)
            {
                sets[stages] = uint8_t(m_state.stageStates[stages][D3DTSS_TEXCOORDINDEX] & 3);
                ++stages;
            }
            if (stages > 1 && render::g_fogPrograms)
            {
                multi = stages;
                state.vertexProgram = render::VpFixedMulti;
                state.fragmentProgram = render::FpFixedMulti;
                state.layout = render::remapTexLayout(state.layout, sets);
                for (uint32_t s = 1; s < stages; ++s)
                {
                    state.textures[s] = record.textures[s];
                    state.samplers[s] = sampler(m_state.samplerStates[s]);
                }
            }
            else if (stages > 1 && m_state.stageStates[1][D3DTSS_COLOROP] == 18)
            {
                // Glow added over the scene, without the program: the scene alone.
                texture = record.textures[1];
                const uint8_t only[4] = { sets[1], 1, 2, 3 };
                state.layout = render::remapTexLayout(state.layout, only);
            }
            for (uint32_t s = 1; s < multi; ++s)
                if (m_state.stageStates[s][D3DTSS_COLOROP] == 12)
                    blendAlpha = float(firstVertexAlpha(draw)) / 255.0f;
            if (tss[D3DTSS_COLOROP] == 18 && (tss[D3DTSS_COLORARG1] & D3DTA_SELECTMASK) == D3DTA_DIFFUSE)
            {
                // MODULATEALPHA_ADDCOLOR: the vertex colour, plus the texel times the vertex alpha.
                blendAlpha = float(firstVertexAlpha(draw)) / 255.0f;
                for (int i = 0; i < 3; ++i)
                {
                    fixed.textureMask[i] = 0.0f;
                    fixed.diffuseMask[i] = 1.0f;
                    fixed.factorMask[i] = 0.0f;
                    fixed.scale[i] = 1.0f;
                    fixed.addMask[i] = blendAlpha;
                }
            }
            if (tss[D3DTSS_COLOROP] == 12)
            {
                // BLENDDIFFUSEALPHA: the vertex alpha as a constant (full-screen quads have one colour).
                blendAlpha = float(firstVertexAlpha(draw)) / 255.0f;
                for (int i = 0; i < 3; ++i)
                {
                    fixed.textureMask[i] = 0.0f;
                    fixed.diffuseMask[i] = 1.0f;
                    fixed.factorMask[i] = 0.0f;
                    fixed.scale[i] = 1.0f - blendAlpha;
                    fixed.addMask[i] = blendAlpha;
                }
            }
        }
        if (rs[D3DRS_FOGENABLE] && !positionT && (rs[35] || rs[140]))    // FOGTABLEMODE, FOGVERTEXMODE
        {
            if (render::g_fogPrograms)
            {
                state.vertexProgram = render::VpFixedFog;
                state.fragmentProgram = uint8_t(state.fragmentProgram - render::FpFixedColor + render::FpFixedColorFog);
            }
            else
                D3D_LOG_ONCE("d3d9: fog left out: its programs are not compiled yet");
        }
        // BLENDDIFFUSEALPHA of the texel and the vertex colour (water).
        if (tss[D3DTSS_COLOROP] == 12 && !positionT && render::g_fogPrograms && fixed.fragmentProgram != render::FpFixedColor
            && (tss[D3DTSS_COLORARG1] & D3DTA_SELECTMASK) == D3DTA_TEXTURE
            && (tss[D3DTSS_COLORARG2] & D3DTA_SELECTMASK) == D3DTA_DIFFUSE)
        {
            noFog = state.vertexProgram != render::VpFixedFog;
            state.vertexProgram = render::VpFixedFog;
            state.fragmentProgram = fixed.fragmentProgram == render::FpFixedProjected ? render::FpFixedBlendProjected
                                                                                      : render::FpFixedBlend;
            for (int i = 0; i < 4; ++i)
            {
                fixed.diffuseMask[i] = 1.0f;
                fixed.factorMask[i] = 0.0f;
            }
        }
        if (fixed.fragmentProgram != render::FpFixedColor)
        {
            state.textures[0] = texture;
            state.samplers[0] = sampler(m_state.samplerStates[0]);
        }
        // Vertices without a colour are white.
        const render::VertexLayout& vertices = render::layout(state.layout);
        bool color = false;
        for (uint32_t i = 0; i < vertices.count; ++i)
            color |= vertices.elements[i].usage == render::UsageColor;
        if (!color)
            memset(fixed.diffuseMask, 0, sizeof(fixed.diffuseMask));
        key0 = color ? 0 : 1;
        state.blendEnable = rs[D3DRS_ALPHABLENDENABLE] ? 1 : 0;
        state.srcBlend = uint8_t(rs[D3DRS_SRCBLEND]);
        state.dstBlend = uint8_t(rs[D3DRS_DESTBLEND]);
    }

    float test[2] = { 0.0f, 0.0f };
    state.alphaTest = alphaEnabled && alphaTest(rs[D3DRS_ALPHAFUNC], alphaRef, test) ? 1 : 0;
    // A test that discards nothing: the program without it (the draw becomes opaque to the GPU).
    static pf::LazyBool s_elide_setting;
    const bool s_elide = s_elide_setting.get("skip_unused_alpha_test", true);
    if (state.alphaTest && (s_elide || pf::perf::enabled()))
    {
        const AlphaResult result = alphaTestResult(record, draw, test, own, shared);
        ++m_alphaCounts[result];
        if (s_elide && result == AlphaElided)
            state.alphaTest = 0;
    }

    const render::FragmentProgramInfo& fragment =
        render::fragmentProgram(render::FragmentProgram(state.fragmentProgram));
    BlendFactorDraw factor = {};
    if (state.blendEnable)
    {
        factor = resolveBlendFactor(state.srcBlend, state.dstBlend, rs[D3DRS_BLENDOP], rs[D3DRS_BLENDFACTOR],
                                    fragment.blendFactor && !state.alphaTest, (state.colorMask & 8) != 0);
        state.srcBlend = uint8_t(factor.src);
        state.dstBlend = uint8_t(factor.dst);
        state.factorOutput = factor.output;
    }

    const bool feBright = effect.kind == NoEffect && inMenu();
    ConstantsKey key;
    memset(&key, 0, sizeof(key));
    key.source = source;
    key.version = version;
    key.alphaFunc = rs[D3DRS_ALPHAFUNC];
    key.alphaRef = alphaRef;
    memcpy(key.blendFactor, factor.factor, sizeof(key.blendFactor));
    if (effect.kind == NoEffect)
        key.blendFactor[1] = blendAlpha;
    key.vertexProgram = state.vertexProgram;
    key.fragmentProgram = state.fragmentProgram;
    key.texComponents = uint8_t(record.texComponents | (positionT ? 0x80 : 0) | (feBright ? 0x40 : 0) | (cameraTexture ? 0x20 : 0) | (key0 ? 0x10 : 0) | (normalTexture ? 0x08 : 0));
    key.alphaRef |= noFog ? 0x80000000u : 0u;
    key.alphaTest = state.alphaTest;
    if (m_keyValid && sameWords(&key, &m_key, sizeof(key) / 4))
    {
        draw.vertexConstants = m_vertexConstants;
        draw.fragmentConstants = m_fragmentConstants;
        return true;
    }

    const uint32_t vertexFloats = render::vertexProgram(render::VertexProgram(state.vertexProgram)).constantFloats;
    const uint32_t fragmentFloats = fragment.constantFloats;
    float* vc = nullptr;
    float* fc = nullptr;
    draw.vertexConstants = draw.fragmentConstants = render::NoConstants;
    if (vertexFloats && !(vc = render::allocateConstants(f, vertexFloats, &draw.vertexConstants)))
        return false;
    if (fragmentFloats && !(fc = render::allocateConstants(f, fragmentFloats, &draw.fragmentConstants)))
        return false;

    if (effect.kind != NoEffect)
    {
        if (vc)
            effectVertexConstants(effect, own, shared, vc);
        if (fc)
            effectFragmentConstants(effect, own, shared, fc);
    }
    else
    {
        render::FixedVertexConstants& v = *reinterpret_cast<render::FixedVertexConstants*>(vc);
        float wv[16];
        multiply(m_state.transforms[TransformWorld].m, m_state.transforms[TransformView].m, wv);
        const auto& projection = m_state.transforms[TransformProjection].m;
        memcpy(v.worldView, wv, sizeof(v.worldView));
        v.view = positionT ? render::NoConstants : viewMatrices(f);
        memcpy(v.shadowStep, m_state.transforms[TransformShadowStep].m, sizeof(v.shadowStep));
        v.pad = 0.0f;
        float clipped[16];
        if ((rs[152] & 1)       // CLIPPLANEENABLE
            && clipProjection(reinterpret_cast<const float*>(m_state.transforms[TransformView].m),
                              reinterpret_cast<const float*>(projection),
                              reinterpret_cast<const float*>(m_state.transforms[TransformClipPlane].m), clipped))
            multiply(wv, clipped, v.wvp);
        else
            multiply(wv, projection, v.wvp);
        // Window coordinates of the viewport to clip space.
        const D3DVIEWPORT9& vp = m_state.viewport;
        const float w = float(vp.Width ? vp.Width : 1), h = float(vp.Height ? vp.Height : 1);
        v.screen[0] = 2.0f / w;
        v.screen[1] = -2.0f / h;
        v.screen[2] = -1.0f - 2.0f * float(vp.X) / w;
        v.screen[3] = 1.0f + 2.0f * float(vp.Y) / h;
        const DWORD flags = m_state.stageStates[0][D3DTSS_TEXTURETRANSFORMFLAGS];
        const float* texture = (flags & 0xff) ? reinterpret_cast<const float*>(m_state.transforms[TransformTexture0].m) : s_identity;
        if (cameraTexture)
        {
            if (normalTexture)      // the normal is: no translation, and unit length where asked for
                for (int row = 0; row < 4; ++row)
                {
                    float* r = wv + row * 4;
                    const float length = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
                    const float scale = row < 3 && rs[143] && length > 0.0f ? 1.0f / length : 1.0f;    // NORMALIZENORMALS
                    for (int i = 0; i < 3; ++i)
                        r[i] = row < 3 ? r[i] * scale : 0.0f;
                }
            multiply(wv, texture, v.texMatrix);     // the position is bound as the texture coordinate
        }
        else
            memcpy(v.texMatrix, texture, sizeof(v.texMatrix));
        if ((flags & D3DTTFF_PROJECTED) && (flags & 0xff) == D3DTTFF_COUNT4)
        {
            // Divided by the fourth coordinate: move it to the third, which the program divides by.
            for (int row = 0; row < 4; ++row)
                v.texMatrix[row * 4 + 2] = v.texMatrix[row * 4 + 3];
        }
        texturePad(cameraTexture ? 4 : record.texComponents, v.texPad);
        if (state.vertexProgram == render::VpFixedFog)
            fogConstants(rs, v.fog);
        if (state.vertexProgram == render::VpFixedFog && noFog)
        {
            v.fog[0] = 1.0f;
            v.fog[1] = v.fog[2] = v.fog[3] = 0.0f;
        }
        else if (state.vertexProgram != render::VpFixedFog)
            v.fog[0] = v.fog[1] = v.fog[2] = v.fog[3] = 0.0f;
        memcpy(v.diffuseMask, fixed.diffuseMask, sizeof(v.diffuseMask));
        memcpy(v.factorMask, fixed.factorMask, sizeof(v.factorMask));
        color(rs[D3DRS_TEXTUREFACTOR], v.factor);
        render::FixedFragmentConstants& p = *reinterpret_cast<render::FixedFragmentConstants*>(fc);
        memset(&p, 0, sizeof(p));
        if (multi)
        {
            render::FixedMultiFragmentConstants& m = *reinterpret_cast<render::FixedMultiFragmentConstants*>(fc);
            float factorColor[4];
            color(rs[D3DRS_TEXTUREFACTOR], factorColor);
            for (uint32_t s = 1; s < 4; ++s)
            {
                const DWORD* stage = m_state.stageStates[s];
                const DWORD op = s < multi ? stage[D3DTSS_COLOROP] : DWORD(D3DTOP_DISABLE);
                StageSum sum;
                if (!resolveStage(op, stage[D3DTSS_COLORARG1], stage[D3DTSS_COLORARG2], blendAlpha, factorColor[3], sum)
                    || (sum.dot && s != 1))
                    D3D_LOG_ONCE("d3d9: texture operation %u of stage %u left out", op, s);
                m.keep[s - 1] = sum.keep;
                m.add[s - 1] = sum.add;
                m.addAlpha[s - 1] = sum.addAlpha;
                m.keepAlpha[s - 1] = sum.keepAlpha;
                m.bias[s - 1] = sum.factor;
                if (s == 1)
                    for (int i = 0; i < 4; ++i)
                        m.dot[i] = !sum.dot ? 0.0f : i < 3 ? factorColor[i] - 0.5f : 1.0f;
            }
            memcpy(m.biasColor, factorColor, sizeof(m.biasColor));
            m.keep[3] = m.add[3] = m.addAlpha[3] = m.keepAlpha[3] = m.bias[3] = 0.0f;
        }
        memcpy(p.textureMask, fixed.textureMask, sizeof(p.textureMask));
        memcpy(p.scale, fixed.scale, sizeof(p.scale));
        if (feBright)
        {
            static pf::LazyFloat s_menuBrightness_setting;
            const float s_menuBrightness = s_menuBrightness_setting.get("menu_brightness", 1.25f, 0.1001f, 4.0f);
            p.scale[0] *= s_menuBrightness;
            p.scale[1] *= s_menuBrightness;
            p.scale[2] *= s_menuBrightness;
        }
        memcpy(p.addMask, fixed.addMask, sizeof(p.addMask));
        color(rs[34], p.fogColor);      // FOGCOLOR
    }
    if (fc && fragmentFloats >= 2)
    {
        fc[0] = test[0];
        fc[1] = test[1];
    }
    if (fc && state.factorOutput)
        memcpy(fc + fragment.blendFactor, factor.factor, sizeof(factor.factor));
    m_key = key;
    m_keyValid = true;
    m_vertexConstants = draw.vertexConstants;
    m_fragmentConstants = draw.fragmentConstants;
    return true;
}

// Check builds: the draws of Device::repeatDraws against the same drawn by the caller, which are then dropped.
void Resolver::compare(render::Frame& f, uint32_t first, uint32_t reference, uint32_t count)
{
    static uint32_t s_draws = 0, s_failures = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const render::DrawCall& a = f.draws[first + i];
        render::DrawCall& b = f.draws[reference + i];
        const char* wrong = nullptr;
        if (!(a.state == b.state))
            wrong = "state";
        else if (a.vertices != b.vertices || memcmp(a.streams, b.streams, sizeof(a.streams)) || a.indices != b.indices
                 || a.count != b.count || a.vertexCount != b.vertexCount)
            wrong = "geometry";
        else if (memcmp(&f.viewports[a.viewport], &f.viewports[b.viewport], sizeof(render::Viewport)))
            wrong = "viewport";
        else if (a.count)
        {
            const uint32_t v = render::vertexProgram(render::VertexProgram(a.state.vertexProgram)).constantFloats;
            const uint32_t p = render::fragmentProgram(render::FragmentProgram(a.state.fragmentProgram)).constantFloats;
            if ((a.vertexConstants == render::NoConstants) != (b.vertexConstants == render::NoConstants)
                || (a.vertexConstants != render::NoConstants
                    && memcmp(f.constants + a.vertexConstants, f.constants + b.vertexConstants, v * 4)))
                wrong = "vertex constants";
            else if ((a.fragmentConstants == render::NoConstants) != (b.fragmentConstants == render::NoConstants)
                     || (a.fragmentConstants != render::NoConstants
                         && memcmp(f.constants + a.fragmentConstants, f.constants + b.fragmentConstants, p * 4)))
                wrong = "fragment constants";
        }
        if (wrong && ++s_failures <= 20)
            pf::logError("REFLET FAUX: frame %u draw %u, %s", f.index, first + i, wrong);
        if (++s_draws % 20000 == 1)
            pf::logInfo("reflets compares: %u dessins, faux %u", s_draws, s_failures);
        memset(&b.state, 0, sizeof(b.state));
        b.count = 0;
    }
}

void Resolver::resolve(render::Frame& f)
{
    m_keyValid = false;
    m_viewAt = render::NoConstants;
    bool full = false;
    const uint32_t* w = f.commands;
    const uint32_t* end = w + f.commandCount;
    while (w < end)
    {
        const uint32_t header = *w++;
        const uint32_t a = (header >> 8) & 0xff, b = header >> 16;
        switch (Command(header & 0xff))
        {
        case CmdRenderState:
            m_state.renderStates[header >> 8 & 0xff] = *w++;
            ++m_fixedVersion;
            break;
        case CmdStageState:
            m_state.stageStates[a & 7][b < 33 ? b : 0] = *w++;
            ++m_fixedVersion;
            break;
        case CmdSamplerState:
            m_state.samplerStates[a & 15][b < 14 ? b : 0] = *w++;
            ++m_fixedVersion;
            break;
        case CmdTransform:
            memcpy(&m_state.transforms[a < TransformCount ? a : 0], w, sizeof(D3DMATRIX));
            w += 16;
            ++m_fixedVersion;
            break;
        case CmdViewport:
            memcpy(&m_state.viewport, w, sizeof(D3DVIEWPORT9));
            w += sizeof(D3DVIEWPORT9) / 4;
            ++m_fixedVersion;
            break;
        case CmdFixedState:
            memcpy(&m_state, w, sizeof(FixedState));
            w += sizeof(FixedState) / 4;
            ++m_fixedVersion;
            break;
        case CmdValues:
        {
            const uint32_t id = header >> 8, offset = w[0] & 0xffff, count = w[0] >> 16;
            if (id >= m_blocks.size())
                m_blocks.resize(id + 1);
            std::vector<float>& values = m_blocks[id];
            if (values.empty())
                values.assign(effectBlockFloats(), 0.0f);
            if (offset + count <= values.size())
                memcpy(values.data() + offset, w + 1, count * 4);
            w += 1 + count;
            ++m_effectVersion;
            break;
        }
        case CmdProduct:
        {
            const uint32_t id = header >> 8, offset = w[0] & 0xffff, count = w[0] >> 16;
            if (id >= m_blocks.size())
                m_blocks.resize(id + 1);
            std::vector<float>& values = m_blocks[id];
            if (values.empty())
                values.assign(effectBlockFloats(), 0.0f);
            if (offset + 16 <= values.size())
                matrixProduct(reinterpret_cast<const float*>(w + 2), count, w[1], values.data() + offset);
            w += 2 + 16 * count;
            ++m_effectVersion;
            break;
        }
        case CmdMirror:
        {
            m_unmirrored.world = m_state.transforms[TransformWorld];
            m_unmirrored.view = m_state.transforms[TransformView];
            m_unmirrored.viewport = m_state.viewport;
            m_unmirroredCull = m_state.renderStates[D3DRS_CULLMODE];
            m_unmirroredClip = m_state.renderStates[152];
            Mirror m;
            memcpy(&m, w, sizeof(m));
            w += sizeof(m) / 4;
            m_state.transforms[TransformWorld] = m.world;
            m_state.transforms[TransformView] = m.view;
            m_state.viewport = m.viewport;
            m_state.renderStates[D3DRS_CULLMODE] = a;
            m_state.renderStates[152] = b;
            ++m_fixedVersion;
            break;
        }
        case CmdMirrorEnd:
            m_state.transforms[TransformWorld] = m_unmirrored.world;
            m_state.transforms[TransformView] = m_unmirrored.view;
            m_state.viewport = m_unmirrored.viewport;
            m_state.renderStates[D3DRS_CULLMODE] = m_unmirroredCull;
            m_state.renderStates[152] = m_unmirroredClip;
            ++m_fixedVersion;
            break;
        case CmdCompare:
            compare(f, w[0], w[1], w[2]);
            w += 3;
            break;
        case CmdDraw:
        {
            DrawRecord r;
            memcpy(&r, w, sizeof(r));
            w += sizeof(r) / 4;
#ifndef __vita__
            if (g_bancTrace)    // PC bench: every draw of the traced frame
            {
                const DWORD* rs = m_state.renderStates;
                pf::logInfo("trace: %u prim %u n %u | fvfT %d fog %u/%u/%u %08x %g %g | blend %u %u/%u op %u | at %u %u %u | z %u w %u f %u cull %u mask %x tf %08x",
                            r.draw, unsigned(r.primitive), unsigned(f.draws[r.draw].count), int(r.positionT), rs[D3DRS_FOGENABLE], rs[35], rs[140], rs[34], *(const float*)&rs[36], *(const float*)&rs[37],
                            rs[D3DRS_ALPHABLENDENABLE], rs[D3DRS_SRCBLEND], rs[D3DRS_DESTBLEND], rs[D3DRS_BLENDOP], rs[D3DRS_ALPHATESTENABLE], rs[D3DRS_ALPHAFUNC], rs[D3DRS_ALPHAREF],
                            rs[D3DRS_ZENABLE], rs[D3DRS_ZWRITEENABLE], rs[D3DRS_ZFUNC], rs[D3DRS_CULLMODE], rs[D3DRS_COLORWRITEENABLE], rs[D3DRS_TEXTUREFACTOR]);
                for (int s = 0; s < 4 && m_state.stageStates[s][D3DTSS_COLOROP] > 1; ++s)
                {
                    const DWORD* t = m_state.stageStates[s];
                    const render::TextureStorage* x = r.textures[s];
                    pf::logInfo("trace:    s%d c %u(%x,%x,%x) a %u(%x,%x) res %u tci %x ttf %x tex %p %ux%u%s addr %u %u", s, t[D3DTSS_COLOROP], t[D3DTSS_COLORARG1], t[D3DTSS_COLORARG2], t[26],
                                t[D3DTSS_ALPHAOP], t[D3DTSS_ALPHAARG1], t[D3DTSS_ALPHAARG2], t[28], t[D3DTSS_TEXCOORDINDEX], t[D3DTSS_TEXTURETRANSFORMFLAGS], (const void*)x,
                                x ? unsigned(x->desc.width) : 0u, x ? unsigned(x->desc.height) : 0u, x && x->desc.target ? " CIBLE" : "", m_state.samplerStates[s][1], m_state.samplerStates[s][2]);
                }
            }
#endif
            render::DrawCall& d = f.draws[r.draw];
            if (!full && !fillState(f, r, d))
            {
                pf::logError("d3d9: frame %u: constant arena full, draws dropped", f.index);
                full = true;
            }
            if (full)
            {
                memset(&d.state, 0, sizeof(d.state));
                d.count = 0;
            }
            break;
        }
        default:
            pf::fatal("d3d9: frame %u: bad command 0x%08x", f.index, header);
        }
    }
    if (pf::perf::enabled() && ++m_alphaFrames == 300)
    {
        char line[256];
        int length = snprintf(line, sizeof(line), "perf: alpha-tested draws per frame:");
        for (uint32_t i = 0; i < AlphaResultCount && length > 0 && length < int(sizeof(line)); ++i)
            length += snprintf(line + length, sizeof(line) - length, " %s %.1f", s_alphaNames[i],
                               double(m_alphaCounts[i]) / m_alphaFrames);
        pf::logInfo("%s", line);
        m_alphaFrames = 0;
        memset(m_alphaCounts, 0, sizeof(m_alphaCounts));
    }
    s_resolved.store(f.index, std::memory_order_release);
}

}

void Stream::grow(uint32_t words)
{
    uint32_t capacity = this->capacity ? this->capacity : 64 * 1024;
    while (capacity < size + words)
        capacity *= 2;
    uint32_t* grown = static_cast<uint32_t*>(realloc(data, capacity * 4));
    if (!grown)
        pf::fatal("d3d9: out of memory for a %u KB frame recording", capacity / 256);
    data = grown;
    this->capacity = capacity;
}

Stream& frameStream(uint32_t frameIndex)
{
    if (frameIndex > StreamCount && s_resolved.load(std::memory_order_acquire) < frameIndex - StreamCount)
        pf::fatal("d3d9: frame %u begun before frame %u was resolved", frameIndex, frameIndex - StreamCount);
    Stream& s = s_streams[frameIndex % StreamCount];
    s.size = 0;
    return s;
}

void resolveFrame(render::Frame& frame)
{
    s_resolver.resolve(frame);
}

}}
