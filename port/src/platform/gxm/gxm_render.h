#ifndef PLATFORM_GXM_RENDER_H_
#define PLATFORM_GXM_RENDER_H_

// Direct3D frames on SceGxm (platform/render.h): GPU memory, resources, frame slots (game thread) and the
// drawing of a frame's scenes (render thread). Used by gxm_device.cpp.

#include <functional>
#include <platform/render.h>
#include <platform/sync.h>
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

namespace pf { namespace gxm {

// Display queue, for the time the chip takes: entries queued so far, and when entry n left the screen's queue (n % 16).
extern uint32_t                 g_displayQueued;
extern std::atomic<uint32_t>    g_displayEnds[16];
extern std::atomic<uint32_t>    g_displayLate;      // pictures that reached the screen a refresh or more after their turn

// Sub-allocates GPU-mapped memory blocks (first fit, coalescing free list); game thread only.
class GpuHeap
{
public:
    GpuHeap(const char* name, SceKernelMemBlockType type, uint32_t chunkSize, uint32_t attributes,
            uint32_t phycontReserve = 0);
    ~GpuHeap();
    void* tryAllocate(uint32_t size, uint32_t alignment); // existing holes only, never adds a chunk
    void* allocate(uint32_t size, uint32_t alignment, bool allowEmergencyPhycont = false,
                   bool allowUserMain = true);            // null when no block can be added
    void reserve(uint32_t bytes);         // adds whole chunks up to that much, before anything asks for them
    void free(void* pointer);
    uint32_t largestHole() const;
    uint32_t usedBytes() const { return m_usedBytes; }
    uint32_t totalBytes() const { return m_totalBytes; }
    void appendHostUse(std::string& line, const char* name) const;
    void failed(uint32_t size);           // logs the heap and the free memory

private:
    struct Chunk
    {
        SceUID                          uid;
        uint8_t*                        base;
        uint32_t                        size;
        bool                            dedicated = false;  // single-allocation emergency chunk (never shared)
        std::map<uint32_t, uint32_t>    holes;      // offset -> size
        std::set<std::pair<uint32_t, uint32_t>> bySize;   // (size, offset) of the same holes, for best fit
        bool                            kept = false;       // stays when empty (see free)
        void addHole(uint32_t offset, uint32_t size) { holes[offset] = size; bySize.insert({size, offset}); }
        std::map<uint32_t, uint32_t>::iterator eraseHole(std::map<uint32_t, uint32_t>::iterator it)
        {
            bySize.erase({it->second, it->first});
            return holes.erase(it);
        }
    };
    bool addChunk(uint32_t minimum, bool allowEmergencyPhycont = false, bool allowUserMain = true);
    void* take(Chunk* c, std::map<uint32_t, uint32_t>::iterator hole, uint32_t start, uint32_t size);

    const char*                         m_name;
    SceKernelMemBlockType               m_type;
    uint32_t                            m_chunkSize;
    uint32_t                            m_attributes;
    uint32_t                            m_phycontReserve = 0;
    bool                                m_loggedReserve = false;
    bool                                m_loggedUserReserve = false;
    std::vector<Chunk*>                 m_chunks;
    std::unordered_map<void*, std::pair<Chunk*, uint32_t>> m_used;   // pointer -> chunk, size
    uint32_t                            m_usedBytes = 0;
    uint32_t                            m_totalBytes = 0;
    uint32_t                            m_failures = 0;
};

// GPU-read memory (MAIN_NC) for what frames in flight read: chunks are reused once every frame that used them is
// finished. One thread uses a pool.
class FramePool
{
public:
    typedef bool (*Finished)(void* context, uint32_t frameIndex);

    FramePool(const char* name, uint32_t chunkSize) : m_name(name), m_chunkSize(chunkSize) {}
    ~FramePool();
    // The frame the next allocations belong to; the current chunk is read by it too.
    void begin(uint32_t frameIndex, Finished finished, void* context);
    void* allocate(uint32_t size, uint32_t alignment);
    // A whole free chunk of at least minimum bytes, which becomes the current one.
    void* take(uint32_t minimum, uint32_t* size);

private:
    struct Chunk
    {
        SceUID      uid;
        uint8_t*    base;
        uint32_t    size, used, lastUse;
    };
    int freeChunk(uint32_t minimum);

    const char*         m_name;
    uint32_t            m_chunkSize;
    std::vector<Chunk>  m_chunks;
    int                 m_current = -1;
    uint32_t            m_frame = 0;
    Finished            m_finished = nullptr;
    void*               m_context = nullptr;
};

// Cached host memory for the CPU-side words of precomputed objects; valid until reset (the next frame).
class HostArena
{
public:
    ~HostArena();
    void reset() { m_block = 0; m_used = 0; }
    void* allocate(uint32_t size);

private:
    enum { BlockSize = 64 * 1024 };
    std::vector<uint8_t*>   m_blocks;
    size_t                  m_block = 0;
    uint32_t                m_used = 0;
};

struct Texture : render::TextureStorage
{
    void*               data;
    uint32_t            bytes;
    uint32_t            faceStride;
    uint32_t            stride;         // targets: row bytes of a 2D target
    SceGxmTexture       texture;
    SceGxmColorSurface  surfaces[6];    // targets: per face
    uint32_t            lastTicket = 0; // game thread: the last queued upload that writes or reads it
    std::atomic<bool>   external{false};// hardware video: samplerTexture reads extTexture under m_extTexLock
    SceGxmTexture       extTexture;
};

struct Depth : render::DepthStorage
{
    void*                       data;
    void*                       stencil;
    SceGxmDepthStencilSurface   surface;
};

struct Buffer : render::BufferStorage
{
};

class FrameRenderer
{
public:
    enum
    {
        Slots = 3
    };

    bool init(SceGxmContext* context, SceGxmShaderPatcher* patcher, volatile unsigned int* notifications);
    void shutdown();

    // Game thread.
    render::Frame* beginFrame(uint32_t width, uint32_t height);
    // The slot of a frame begun; the device queues it for the render thread.
    void submitted(render::Frame* frame, uint32_t vblanks);
    uint32_t completedFrame();
    uint32_t lastIndex() const { return m_lastIndex; }
    // Program list file: the vertex programs (with their layouts) and fragment programs created, so that a later run
    // creates them before the game draws. Load: before the first frame, while no other thread draws or registers
    // layouts; the number created. Save: after the render thread has stopped.
    uint32_t loadPrograms(const char* path);
    void savePrograms(const char* path) const;
    render::TextureStorage* createTexture(const render::TextureDesc& desc);
    // Texture heap memory; frees and waits for released textures before it gives up (null).
    void* allocateTexture(uint32_t bytes, uint32_t alignment, bool allowEmergencyPhycont = false);
    void* allocateFrom(GpuHeap* heap, uint32_t bytes, uint32_t alignment, bool allowEmergencyPhycont = false);
    bool waitForPending();
    void appendHostUse(std::string& line) const;
    void writeTexture(render::TextureStorage* texture, uint32_t face, uint32_t level, const void* data, uint32_t pitch);
    void readTexture(const render::TextureStorage* texture, uint32_t face, uint32_t level, void* data, uint32_t pitch);
    void copyTexture(render::TextureStorage* to, const render::TextureStorage* from);
    // The same write and copy on a job worker; the result is the upload's ticket. Uploads that touch one texture
    // run in the order they were queued; data must stay unchanged until uploadDone(ticket).
    uint32_t writeTextureAsync(render::TextureStorage* texture, uint32_t face, uint32_t level, const void* data,
                               uint32_t pitch);
    uint32_t copyTextureAsync(render::TextureStorage* to, const render::TextureStorage* from);
    render::DepthStorage* createDepth(uint32_t width, uint32_t height);
    render::BufferStorage* createBuffer(uint32_t size, bool allowEmergencyPhycont = false);
    void release(render::TextureStorage* texture);
    void release(render::DepthStorage* depth);
    void release(render::BufferStorage* buffer);
    void drainPending();
    uint32_t heapUsedBytes() const
    {
        return (m_textureHeap ? m_textureHeap->usedBytes() : 0u) + (m_bufferHeap ? m_bufferHeap->usedBytes() : 0u);
    }
    uint32_t heapTotalBytes() const
    {
        return (m_textureHeap ? m_textureHeap->totalBytes() : 0u) + (m_bufferHeap ? m_bufferHeap->totalBytes() : 0u);
    }
    int  setTextureExternalYuv(render::TextureStorage* texture, const void* yuvData, uint32_t width, uint32_t height,
                               uint32_t formatMode);
    void clearTextureExternal(render::TextureStorage* texture);
    void waitIdle();

    // Any thread. Ticket 0 is always done.
    bool uploadDone(uint32_t ticket);
    void waitUpload(uint32_t ticket);
    // Until the queued writes into the texture are finished.
    void waitWrites(const render::TextureStorage* texture);

    // Render thread. Back buffer scenes go to the display surface when the frame's back buffer has the display
    // size, or when stretchDirect (the back buffer fills the display, no gamma) and none of them uses depth;
    // else to the slot's offscreen target. Shown::presentScene: the caller must add a scene that shows the frame
    // (the offscreen target scaled, or black when nothing drew the display); that scene then writes Shown::done,
    // else the frame's last scene does. Shown is read before the frame's scenes are submitted: once the last one
    // writes the done notification, the game thread may reuse the slot and its frame.
    struct Shown
    {
        bool                presentScene;
        bool                offscreen;      // texture holds the offscreen back buffer
        SceGxmTexture       texture;
        SceGxmNotification* done;
        uint32_t            vblanks;
    };
    Shown drawFrame(const render::Frame& frame, const SceGxmColorSurface* display, SceGxmSyncObject* displaySync,
                    bool stretchDirect);
    // Setting debug_gpu_check=N: every Nth frame drawn first as the game asked, then lightened, and compared byte by
    // byte (colours of every target and of the display). Before drawFrame.
    void check(const render::Frame& frame, const SceGxmColorSurface* display, SceGxmSyncObject* displaySync,
               bool stretchDirect);

    // Setting frame_between: the picture half way between the frame before and this one, drawn to display before the
    // frame itself. False: nothing drawn (setting off, no movement, camera cut, or the chip has no time for it).
    bool between(const render::Frame& frame, const SceGxmColorSurface* display, SceGxmSyncObject* displaySync);

private:
    bool                            m_checking = false;     // check draws: no done notification
    // The draws of the frame before, by what they draw, and how the game saw them.
    struct Seen
    {
        const uint16_t* indices;
        uint32_t        count;
        const void*     target;
        uint32_t        view;           // index in m_seenViews
        float           worldView[16];
        bool            taken;          // a draw of the next frame stands exactly there
        uint32_t        rank;           // in the order the game drew them
        bool operator<(const Seen& o) const
        {
            return indices != o.indices ? indices < o.indices : count != o.count ? count < o.count : target < o.target;
        }
    };
    struct SeenView
    {
        const void* target;
        float       camera[16], projection[16];
        float       pace = 0.0f, turn = 0.0f;       // of the picture's own view: metres and radians since the frame before
        float       step[3] = {};                   // of every view: how far it went, as it saw it
    };
    std::vector<Seen>               m_seen, m_seenNow;
    std::vector<SeenView>           m_seenViews, m_viewsNow;
    uint32_t                        m_seenFrame = 0;
    std::vector<uint8_t>            m_perPicture;           // scenes drawn for each picture; the others once
    std::vector<uint8_t>            m_twice;                // or twice the same, their target being drawn over in between
    std::vector<uint32_t>           m_exec;                 // the scenes to draw, in order
    float*                          m_depthQuad = nullptr;  // four corners at the depth the last scene starts from
    float                           m_depthQuadSet[12] = {};
    int                             m_picture = 0;          // 1 the picture between, 2 the frame after it, 0 the frame alone
    std::vector<render::DrawCall>   m_keptDraws;
    std::vector<render::Scene>      m_keptScenes;
    std::vector<float>              m_keptConstants;
    // What the draws of this frame stand on: those that share a place (an object, its shadows, its layers) are given
    // the same place in between, to the last bit, or the layers would fight for the depth.
    struct Place
    {
        uint32_t        view, next;     // m_viewsNow; the next place with the same hash
        bool            known, matched;
        bool            whole;          // half way by its turn too, not by its place alone
        bool            own;            // its vertices for the picture between say it all
        const float*    projection;
        float           worldView[16], before[16];
    };
    std::vector<Place>              m_places;
    std::vector<uint32_t>           m_placeOf;              // of each of m_moved
    struct Sought { uint32_t place; Seen what; };
    std::vector<uint32_t>           m_ranks;                // m_sought by model, then in the game's order (menus)
    std::vector<uint8_t>            m_leaps;                // for each, turned by a lot at once
    std::vector<Sought>             m_sought;               // the draws of this frame to find in the one before
    struct Claim { float score; uint32_t place, seen; float nearest; };
    std::vector<Claim>              m_claims;               // which draw of the frame before each place starts from
    std::vector<uint32_t>           m_claimed;              // of each of m_seen: the place that took it, plus one
    uint32_t                        m_placeHash[256];
    std::vector<const render::TextureStorage*> m_screens;
    // Whether the chip has the time for a picture more per frame, from how long the last ones took.
    bool betweenFits();
    uint32_t                        m_pictureStart = 0;
    void pictureEnd(SceGxmNotification* done, bool between);
    static int pictureThread(unsigned int size, void* self);
    std::vector<uint32_t>           m_moved;                // vertex constants changed for the picture between
    struct BetweenStats { uint32_t frames, drawn, still, cuts, busy, matched, followed; } m_betweenStats = {};
    struct Slot
    {
        render::Frame                   frame;
        std::vector<render::Scene>      scenes;
        std::vector<render::DrawCall>   draws;
        std::vector<render::Viewport>   viewports;
        std::vector<float>              constants;
        void*                           vertices = nullptr;
        SceGxmNotification              done = {};
        bool                            inFlight = false;
        uint32_t                        vblanks = 2;
        Texture*                        offscreen = nullptr;    // back buffer when not the display size
        bool                            direct = false;         // back buffer scenes drawn to the display
    };
    // Per scene of the frame being drawn (render thread).
    struct ScenePlan
    {
        bool        depthUsed;      // cleared or tested by a draw
        bool        skipped;        // only colour clears: drawn at the start of scene carriedTo instead
        bool        deferred;       // drawn after the others
        uint32_t    after;          // drawn right after that scene (~0: in its place)
        const SceGxmColorSurface*   also;   // drawn a second time there
        uint32_t    carriedTo;
        // Where it draws.
        const SceGxmColorSurface*   color;
        SceGxmSyncObject*           sync;
        uint32_t                    width, height;
        float                       scaleX, scaleY;
        uint32_t                    firstOrder, orderCount;     // its draws in m_order
        uint32_t                    firstJob, jobCount;
        uint32_t                    smokeFirst, smokeCount;     // of its order: drawn at half size (findSmoke)
        uint32_t                    nextFirst, nextCount;       // a second run after them, on m_smokeNext
        uint32_t                    lightFirst, lightCount;     // after them: light laid over everything (findLight)
        // Of its order, what is drawn before any of that.
        uint32_t    head() const { return smokeCount ? smokeFirst : lightCount ? lightFirst : orderCount; }
    };
    void planFrame(const render::Frame& frame, bool stretchDirect);
    // Fewer whole-screen passes: the back buffer drawn straight to the display, scenes on one target put together.
    void fusePasses(const render::Frame& frame, bool direct);
    // Changes the draws to what the chip does faster, for the same picture (before the frame is planned).
    void lighten(const render::Frame& frame);
    struct TargetAlpha { const render::TextureStorage* texture; bool used, renewed, late, copiesOld; };
    std::vector<TargetAlpha>        m_alpha;                // the targets of the frame and whether their alpha is used
    std::vector<std::pair<uint32_t, uint32_t>> m_alphaCopies;   // the first's alpha is written into the second
    uint32_t                        m_alphaLate = 0;
    uint64_t                        m_lightDraws = 0, m_lightDepths = 0, m_lightEffects = 0, m_lightFrames = 0;
    const render::TextureStorage*   m_toDisplay = nullptr;  // the back buffer texture this frame draws to the display
    const render::TextureStorage*   m_stale = nullptr;      // the texture whose content went to the display instead
    uint32_t                        m_fused = 0, m_staleReads = 0;
    // The last whole-screen effect made on the picture where it is, in one scene with what follows it (merge_effects).
    void mergeEffect(const render::Frame& frame);
    void foldCopies(const render::Frame& frame);
    // The sun asks how far nine points of the picture are, half way through it, and reads the answer a frame or two later:
    // the picture is drawn in one go and the points are taken from it afterwards (setting join_sun).
    static constexpr uint32_t       SunPoints = 9;
    struct SunTaken
    {
        const render::TextureStorage* to;       // what the game reads
        const uint8_t*              from;       // the picture the points are in, null: they were copied as asked
        uint32_t                    stride, frame, count;
        uint16_t                    x[SunPoints], y[SunPoints], at[SunPoints];
    };
    void joinSun(const render::Frame& frame);
    bool sunKeeps(const render::Frame& frame, const render::TextureStorage* picture) const;
    bool takeSun(const render::Frame& frame, const render::Scene& points, SunTaken* out) const;
    bool readSun(const render::TextureStorage* texture, void* data) const;
    bool sunScene(uint32_t scene) const { return std::find(m_sunScenes.begin(), m_sunScenes.end(), scene) != m_sunScenes.end(); }
    std::vector<uint32_t>           m_sunScenes;            // the scenes of the points (one a light), once nothing of the picture follows them
    std::vector<uint32_t>           m_sunWaits;
    struct ShadowCopy
    {
        const render::TextureStorage* of;
        Texture*                    texture;
        uint32_t                    scene;
    };
    static constexpr uint32_t       MaxShadows = 4;
    ShadowCopy                      m_shadows[MaxShadows] = {};
    uint32_t                        m_shadowsUsed = 0;
    bool copyShadow(const render::Frame& frame, uint32_t a, const render::TextureStorage* of, uint32_t at);
    bool                            m_sunMerged = false;    // left out: read from the display's buffer
    SunTaken                        m_sunTaken[16] = {};
    std::atomic<uint32_t>           m_sunHead{ 0 };
    uint32_t                        m_sunJoined = 0;
    bool                            m_foldOff = false;
    std::vector<const render::TextureStorage*> m_folded, m_foldedNow;   // the textures not written for that
    bool                            m_mergeOff = false;
    const render::TextureStorage*   m_unwritten = nullptr;  // the texture the main scene did not write for that
    const render::TextureStorage*   m_unwrittenNow = nullptr;
    uint32_t                        m_merged = 0;
    // What hides others first, then what is blended on it, each pixel marked with how far in the game's order the
    // surface seen came: the same picture (setting draw_layers). False: left to sortScene.
    bool layerScene(const render::Frame& frame, uint32_t scene);
    // Smoke and sparks that cover the picture many times over (setting smoke_from, in screens) are drawn on a target of
    // half its width and height (a quarter from smoke_quarter screens on), then put on it at once. Everything else is
    // as it was.
    bool initSmoke(const SceGxmProgram* vertex, SceGxmShaderPatcherId vertexId, const SceGxmShaderPatcherId* depthIds,
                   SceGxmShaderPatcherId id, const unsigned int* depthUnits, unsigned int unit);
    void findSmoke(const render::Frame& frame, uint32_t scene);
    // The same for light that no depth hides (the rays of the sun, setting light_from): it only adds to the picture, so the
    // sum made apart is the same one.
    void findLight(const render::Frame& frame, uint32_t scene);
    void onSmallTarget(const render::Frame& frame, uint32_t index);
    struct LightKept { uint32_t frame, scene, orderCount, first, count; };
    std::vector<LightKept>          m_lightKept;            // found for the first of the two pictures of a frame
    bool                            m_lightOn = false, m_lightWas = false;
    bool                            m_layingLight = false;  // the small target holds light
    uint32_t                        m_rayFrames = 0;
    void drawSmoke(const render::Frame& frame, const ScenePlan& p, const Depth* depth, uint32_t first, uint32_t count);
    void smokeQuad(SceGxmFragmentProgram* program, unsigned int unit, const SceGxmTexture& texture, uint32_t width,
                   uint32_t height, bool depths, float stretch, SceGxmVertexProgram* vertex = nullptr,
                   const SceGxmProgramParameter* reach = nullptr);
    void takeSmoke(const render::Frame& frame, const ScenePlan& p, float screens, bool quarter, bool sheets);
    void putSmoke(const Depth* depth, bool moved);
    void patchSmoke(const Depth* depth);
    // The smoke of the picture between serves the frame's own too (essai.txt, "puce 32768": drawn twice).
    bool sameSmoke(const render::Frame& frame, uint32_t scene, const ScenePlan& p) const;
    bool smokeEdges() const;
    void lightsApart(const render::Frame& frame, ScenePlan& p);
    const SceGxmProgramParameter*   m_smokeStretch = nullptr;
    std::vector<float>              m_smokeAreas;           // per draw of the scene's order, in screens
    struct SmokeTarget
    {
        Texture*                    color = nullptr;
        Depth*                      depth = nullptr;
        SceGxmFragmentProgram*      depths = nullptr;       // takes over the picture's depth
        unsigned int                depthUnit = 0;
        uint32_t                    part = 2;               // of the picture's width and height
        SceGxmVertexProgram*        edgeVertex = nullptr;   // putSmoke: laid on the picture according to depth
        SceGxmFragmentProgram*      edges = nullptr;
        unsigned int                edgeUnits[3] = {};      // colour, its depth, the picture's depth
        SceGxmFragmentProgram*      shortEdges = nullptr;   // the same in fewer instructions
        unsigned int                shortUnits[3] = {};
        Texture*                    mask = nullptr;         // where there are edges (smoke_mask_f): the same is done only there
        // The smoke of the picture between for the frame's own (patchSmoke): what it is made on, and how.
        Texture*                    again = nullptr;
        Depth*                      againDepth = nullptr;   // a quarter: its depth, for the edges
        SceGxmVertexProgram*        patchVertex = nullptr;
        SceGxmFragmentProgram*      patch = nullptr;
        const SceGxmProgramParameter* patchReach = nullptr;
        unsigned int                patchUnits[3] = {};
    };
    bool initSmokeEdges(SmokeTarget& s, const SceGxmProgram* vertex, SceGxmShaderPatcherId vertexId, const SceGxmProgram* fragment,
                        SceGxmShaderPatcherId id);
    bool initSmokeMask(const SceGxmProgram* vertex,
                       const std::function<const SceGxmProgram*(const char*, SceGxmShaderPatcherId*)>& registerProgram);
    int quickSmoke() const;                                 // 0: looked for everywhere, 1: where the mask says, 2: nowhere
    void maskSmoke();
    void clockShots(const render::Frame& frame, const SceGxmColorSurface* display, SceGxmSyncObject* displaySync, bool stretchDirect);
    Depth*                          m_smokeLow = nullptr;   // the nearest of the picture's four (smoke_low_f)
    SceGxmFragmentProgram*          m_smokeLowProgram = nullptr;
    SceGxmFragmentProgram*          m_smokeMaskProgram = nullptr;
    SceGxmFragmentProgram*          m_smokePlainProgram = nullptr;
    SceGxmVertexProgram*            m_smokePlainVertex = nullptr;
    Texture*                        m_maskFirst = nullptr;      // this picture's, for the run after it
    Texture*                        m_maskNow[2] = {};          // the run's and the next one's
    const void*                     m_stencilLaid = nullptr;    // the depth whose stencil holds a run's edges already
    Depth*                          m_smokeStencil = nullptr;   // for a scene without a depth: its stencil tells the edges
    bool                            m_stencilThere = false;
    const void*                     m_stencilKept = nullptr;    // the depth whose stencil it is, when it is kept
    int                             m_quadStencil = 0;      // smokeQuad: 1 marks, 2 where not marked
    unsigned int                    m_smokePlainUnits[2] = {};
    unsigned int                    m_smokeLowUnit = 0, m_smokeMaskUnits[2] = {};
    bool                            m_smokeLowMade = false;
    bool initSmokePatch(SmokeTarget& s, const SceGxmProgram* vertex, SceGxmShaderPatcherId vertexId, const SceGxmProgram* fragment,
                        SceGxmShaderPatcherId id);
    struct BackView { uint32_t view; float back[16]; };     // from this frame's camera space to the frame before's
    std::vector<BackView>           m_backs;
    // What the small target holds: smoke of the picture between.
    struct SmokeDrawn { uint32_t frame = ~0u, scene = 0, part = 0, count = 0, first = 0, last = 0; };
    SmokeDrawn                      m_smokeDrawn;
    const void*                     m_laidDepths[2] = {};   // what putSmoke read last for sheets: small, picture's
    const void*                     m_laidColour = nullptr;
    float                           m_smokePace = 0.0f;     // pixels the fastest thing goes between the two pictures
    // What findSmoke found for the first of the two pictures of a frame.
    struct SmokeKept { uint32_t frame, scene, orderCount, first, count, firstDraw, lastDraw; float screens; bool quarter; uint32_t nextFirst, nextCount, sheets; bool apart; };
    std::vector<SmokeKept>          m_smokeKept;
    bool                            m_smokeFar = false;     // little smoke in the picture before
    SmokeTarget                     m_smokeTargets[2];
    SmokeTarget                     m_smokeNext;            // of half the size: the second run of a scene (setting smoke_next, in screens)
    bool                            m_layingNext = false, m_smokeNextOn = false, m_smokeNextWas = false;
    bool                            m_smokeSheets = false, m_sheetOn = false;   // sheets of mist in the run in use; in this frame
    uint32_t                        m_ramps = 0, m_rampsShort = 0;      // draws of distances for the depth blur, since the last log
    bool                            m_nextPlain = false;    // check(): the second run laid without an eye on the edges
    bool                            m_rampsOff = false;     // check(): with the long program
    bool                            m_sheetsOff = false;    // check(): the sheets left at full size
    uint32_t                        m_sheetFrames = 0;
    bool                            m_smokeNear = false;    // smoke the view is in, counted as it is seen (findSmoke)
    uint32_t                        m_smokeNearFrames = 0;
    uint32_t                        m_smokeNextFrames = 0;
    SmokeTarget*                    m_smoke = nullptr;      // the one in use; null: smoke stays at full size
    SceGxmVertexProgram*            m_smokeVertex = nullptr;
    SceGxmFragmentProgram*          m_smokePut = nullptr;
    unsigned int                    m_smokeUnit = 0;
    float*                          m_smokeCorners = nullptr;
    bool                            m_smokeOn = false, m_smokeWas = false;
    bool                            m_smokeQuarter = false, m_smokeQuarterWas = false, m_smokeThick = false;
    uint32_t                        m_smokeFrames = 0;
    double                          m_smokeScreens = 0.0;
    std::vector<const render::DrawCall*> m_maskPairs;
    std::vector<uint16_t>           m_marks;                // per draw: its mark, 0x100 written; 0xffff none
    std::vector<uint32_t>           m_layers, m_layered, m_bases, m_veils;
    uint64_t                        m_layerMoved = 0, m_layerFixed = 0, m_veilMoved = 0, m_layerFrames = 0;
    // After planFrame.
    bool presentScene(const render::Frame& frame) const;
    const SceGxmTexture* offscreen(const render::Frame& frame) const;
    // Moves the alpha-tested draws of a scene's order after the opaque draws that follow them up to the next draw
    // that is not depth-tested LESS/LESSEQUAL with depth write, full colour mask and no blend (setting alpha_draw_order).
    void sortScene(const render::Frame& frame, uint32_t scene);
    // timing_log: HSR flush transitions (alpha-tested to opaque or blended draw) before and after sortScene.
    struct SortStats
    {
        uint32_t    frames = 0;
        uint64_t    draws = 0, discards = 0, before = 0, after = 0;     // largest scene of each frame
        uint64_t    allBefore = 0, allAfter = 0;                        // every scene
        uint32_t    largest = 0, largestDiscards = 0, largestBefore = 0, largestAfter = 0;  // this frame
    };
    struct Pending
    {
        int         kind;           // 0 texture, 1 depth, 2 buffer
        void*       object;
        uint32_t    after;          // freed once this frame is finished
    };
    struct VertexProgram
    {
        SceGxmShaderPatcherId           id = nullptr;
        const SceGxmProgram*            program = nullptr;
        std::vector<const SceGxmProgramParameter*> fields;
        uint32_t                        uniformBytes = 0;   // default uniform buffer
    };
    struct FragmentProgram
    {
        SceGxmShaderPatcherId           id = nullptr;
        const SceGxmProgram*            program = nullptr;
        std::vector<const SceGxmProgramParameter*> fields;
        uint32_t                        uniformBytes = 0;
        unsigned int                    units[render::MaxSamplers] = {};
        bool                            owned = false;      // registered here (not a copy of another entry)
    };
    enum
    {
        Variants = 1 + render::FactorCount      // plain, alpha test, the blend factor outputs
    };

    // A patched program and what its precomputed objects need.
    struct VertexEntry
    {
        SceGxmVertexProgram*    program = nullptr;
        uint8_t                 source = 0;         // render::VertexProgram
        uint8_t                 streams = 1;        // vertex streams the layout reads
        uint32_t                drawSize = 0, stateSize = 0, uniformBytes = 0;
    };
    struct FragmentEntry
    {
        SceGxmFragmentProgram*  program = nullptr;
        uint32_t                stateSize = 0, uniformBytes = 0;
    };
    struct DrawPrograms
    {
        const VertexEntry*      vertex;
        const FragmentEntry*    fragment;
        bool                    haze;       // VpFixedHaze and FpFixedHaze, whatever the state says
        uint8_t                 near;       // VpFixedNear or VpFixedFogNear instead of the state's, 0: the state's
    };
    // What a context was last given within a scene or command list.
    struct ContextState
    {
        render::DrawState       last;
        bool                    valid = false;
        uint32_t                vertexConstants = 0, fragmentConstants = 0;
        uint16_t                viewport = 0xffff;
        uint16_t                mark = 0;
        bool                    over = false;           // nudged towards the camera (overlays)
        const VertexEntry*      vertex = nullptr;
        const FragmentEntry*    fragment = nullptr;
        float                   scaleX = 1.0f, scaleY = 1.0f;   // back buffer to display, this scene

        void reset(float x, float y) { valid = false; viewport = 0xffff; scaleX = x; scaleY = y; }
    };
    // A thread that records draws: its context and the memory of its precomputed objects.
    struct Recorder
    {
        SceGxmContext*          context = nullptr;
        ContextState            state;
        bool                    precomputed = false;    // m_precomputed at the start of the frame
        FramePool               data{"gxm_draws", 512 * 1024};
        HostArena               words;
    };
    // A thread recording command lists: a deferred context and the pools its memory callbacks draw from.
    struct Worker
    {
        FrameRenderer*          owner = nullptr;
        Recorder                recorder;
        FramePool               vdm{"gxm_list_vdm", 64 * 1024};
        FramePool               vertex{"gxm_list_vertex", 256 * 1024};
        FramePool               fragment{"gxm_list_fragment", 64 * 1024};
        void*                   hostMem = nullptr;
        uint32_t                frame = 0;      // frame its pools were begun for
        Thread*                 thread = nullptr;
        uint8_t                 index = 0;      // in m_workers
        int                     core = 0;       // its thread's
        std::atomic<bool>       abandon{false}; // the job it records was finished by another recorder: stop
    };
    enum JobState : uint8_t
    {
        JobFree,
        JobClaimed,     // a worker records it
        JobDone
    };
    // A range of a scene's draws recorded into one command list.
    struct Job
    {
        uint32_t                scene, begin, end;  // m_order range
        bool                    ok;
        SceGxmCommandList       list;
        JobState                state;
        uint8_t                 worker;             // the claiming worker
    };
    enum : uint32_t
    {
        NoJob = 0xffffffffu
    };

    // A queued write (from null) or copy.
    struct Upload
    {
        FrameRenderer*      owner;
        uint32_t            ticket, after;      // after: the upload it waits for, 0 for none
        Texture*            to;
        const Texture*      from;
        uint32_t            face, level, pitch;
        const void*         data;
    };
    uint32_t queueUpload(Upload* upload);
    static void runUpload(void* upload);
    // Game thread: before the CPU reads or writes a texture directly.
    void settle(const Texture* texture);
    // Render thread: before the frame's scenes are drawn.
    void waitFrameUploads(const render::Frame& frame);
    void freePending();
    void destroy(int kind, void* object);
    const VertexEntry* vertexProgram(uint8_t program, uint8_t layout);
    const FragmentEntry* fragmentProgram(const render::DrawState& state);
    // Creates the fragment program of a cache key (fragmentKey) and adds it to the cache.
    const FragmentEntry* createFragment(uint64_t key);
    SceGxmRenderTarget* renderTarget(uint32_t width, uint32_t height);
    static bool finished(void* self, uint32_t frameIndex);
    // Patched programs of every draw (render thread; creates them on first use).
    void preparePrograms(const render::Frame& frame);
    void draw(Recorder& recorder, const render::Frame& frame, uint32_t index);
    void drawPrecomputed(Recorder& recorder, const render::Frame& frame, uint32_t index);
    void setFixedState(ContextState& c, SceGxmContext* context, const render::Frame& frame, const render::DrawCall& d,
                       bool first);
    SceGxmTexture samplerTexture(const render::DrawState& s, uint32_t i) const;
    void upload(void* buffer, const render::UniformField* fields, uint8_t count,
                const std::vector<const SceGxmProgramParameter*>& parameters, const float* constants);
    // Command lists (setting gxm_lists): workers on the render core, core 3 (core3_tasks=helpers) and core 2 record the
    // frame's scenes in ranges; the immediate context executes the lists in order.
    void initLists();
    void shutdownLists();
    bool createWorker(Worker& worker);
    static int workerEntry(void* worker);
    static void* listMemory(FramePool& pool, SceSize requested, SceSize* size);
    static void* vdmMemory(void* worker, SceSize requested, SceSize* size);
    static void* vertexMemory(void* worker, SceSize requested, SceSize* size);
    static void* fragmentMemory(void* worker, SceSize requested, SceSize* size);
    bool recordLists(const render::Frame& frame);
    void runJobs(Worker& worker);
    // Records a job into list; stops early (the list is not used) when the worker's abandon flag is set.
    bool recordJob(Worker& worker, const render::Frame& frame, const Job& job, SceGxmCommandList* list);
    void beginWorkerFrame(Worker& worker, const render::Frame& frame);
    // A recorder ended job index of generation: the first to end it gives the job its list.
    void finishJob(Worker& worker, uint32_t generation, uint32_t index, bool ok, const SceGxmCommandList& list);
    // Render thread: records claimed jobs the workers have not finished, until every job is done.
    void stealJobs(const render::Frame& frame);
    // Waits until no recorder reads a frame's draws any more.
    void waitRecorders();

    mutable LwMutex         m_extTexLock{"gxm_exttex"};
    SceGxmContext*          m_context = nullptr;
    SceGxmShaderPatcher*    m_patcher = nullptr;
    GpuHeap*                m_textureHeap = nullptr;
    GpuHeap*                m_bufferHeap = nullptr;
    Slot                    m_slots[Slots];
    uint32_t                m_lastIndex = 0;
    uint32_t                m_completed = 0;
    std::vector<Pending>    m_pending;
    std::atomic<uint32_t>   m_lastSubmitted{0};         // newest frame the render thread submitted
    SceUID                  m_sequenceUid = -1;
    uint16_t*               m_sequence = nullptr;       // 0..65535
    SceUID                  m_arenaUid = -1;
    Texture*                m_black = nullptr;          // read by samplers without a texture
    uint32_t                m_nextTicket = 1;
    Mutex*                  m_uploadLock = nullptr;
    CondVar*                m_uploadDone = nullptr;
    std::vector<uint32_t>   m_uploading;                // tickets queued and not finished, ascending (m_uploadLock)
    std::atomic<uint32_t>   m_firstUploading{0xffffffffu};  // m_uploading.front(), all ones when empty

    VertexProgram           m_vertexPrograms[render::VpCount];
    FragmentProgram         m_fragmentPrograms[render::FpCount][Variants];
    std::unordered_map<uint32_t, VertexEntry>              m_vertexCache;
    std::unordered_map<uint64_t, FragmentEntry>            m_fragmentCache;
    bool                    m_loadingPrograms = false;  // loadPrograms runs: creations are not render thread work
    std::map<uint32_t, SceGxmRenderTarget*>                 m_targets;

    // Render thread (and workers, read only while they record).
    std::atomic<bool>           m_precomputed{true};    // precomputed states and draws (setting gxm_precomputed)
    bool                        m_cullSwap = false;     // D3DCULL_CW drawn as SCE_GXM_CULL_CCW and back (cull_swap)
    Recorder                    m_main;                 // the immediate context
    std::vector<DrawPrograms>   m_programs;             // per draw of the frame being drawn
    std::vector<ScenePlan>      m_plan;
    std::vector<uint32_t>       m_order;                // draw indices of the scenes, carried clears first
    bool                        m_drawSort = true;      // setting alpha_draw_order
    std::vector<uint32_t>       m_held;                 // sortScene: alpha-tested draws not placed yet
    SortStats                   m_sortStats;

    // Command lists. m_workers[0] is the render thread's own deferred context.
    std::vector<Worker*>        m_workers;
    Mutex*                      m_jobLock = nullptr;
    CondVar*                    m_jobsDone = nullptr;
    Semaphore*                  m_wake = nullptr;
    std::vector<Job>            m_jobs;                 // guarded by m_jobLock while workers run
    const render::Frame*        m_jobFrame = nullptr;
    uint32_t                    m_nextJob = 0, m_doneJobs = 0;
    uint32_t                    m_jobGeneration = 0;    // counts recordLists calls
    uint32_t                    m_recording = 0;        // recorders inside recordJob
    uint32_t                    m_stealing = NoJob;     // the job the render thread records for a worker
    bool                        m_stop = false;
};

}}

#endif
