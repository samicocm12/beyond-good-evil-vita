#include <platform/scenes.h>
#include <cstring>
#include <utility>
#include <vector>

namespace pf { namespace render {

namespace
{

const uint32_t MaxSampled = 12;
const uint32_t None = ~0u;

struct Part { uint32_t first, count, next; };   // draws of the frame; next part of the same group

// Scenes drawn as one. Costs stay linear in the scenes: BG&E's water levels switch between the picture and its
// reflection at every object (784 scenes in a frame).
struct Group
{
    Scene                   scene;
    uint32_t                firstPart, lastPart;
    uint32_t                sampledCount;               // > MaxSampled: unknown, any target may be sampled
    const TextureStorage*   sampled[MaxSampled];        // render targets the draws read
};

std::vector<DrawCall> s_draws;
std::vector<Part> s_parts;
std::vector<Group> s_groups, s_before, s_after;

bool samples(const Group& group, const TextureStorage* texture)
{
    if (!texture)
        return false;
    if (group.sampledCount > MaxSampled)
        return true;
    for (uint32_t i = 0; i < group.sampledCount; ++i)
        if (group.sampled[i] == texture)
            return true;
    return false;
}

void addSampled(Group& group, const TextureStorage* texture)
{
    if (group.sampledCount > MaxSampled || samples(group, texture))
        return;
    if (group.sampledCount < MaxSampled)
        group.sampled[group.sampledCount] = texture;
    ++group.sampledCount;
}

// The scene as a group: what it samples, and no depth surface if no draw uses it.
void describe(const Frame& frame, const Scene& scene, Group& group)
{
    group.scene = scene;
    group.firstPart = group.lastPart = uint32_t(s_parts.size());
    group.sampledCount = 0;
    s_parts.push_back(Part{ scene.firstDraw, scene.drawCount, None });
    bool depth = scene.depthCleared;
    const TextureStorage* last = nullptr;
    for (uint32_t n = 0; n < scene.drawCount; ++n)
    {
        const DrawState& state = frame.draws[scene.firstDraw + n].state;
        depth = depth || state.depthEnable;
        for (const TextureStorage* t : state.textures)
        {
            if (!t || t == last)
                continue;
            last = t;
            if (t->desc.target)
                addSampled(group, t);
        }
    }
    if (!depth)
        group.scene.target.depth = nullptr;
}

bool sameColor(const Scene& a, const Scene& b)
{
    return a.target.color == b.target.color && a.target.face == b.target.face;
}

// The two groups can be drawn in either order.
bool independent(const Group& a, const Group& b)
{
    return a.scene.target.color != b.scene.target.color
        && (!a.scene.target.depth || a.scene.target.depth != b.scene.target.depth)
        && !samples(a, b.scene.target.color) && !samples(b, a.scene.target.color);
}

// Joins next to s_groups[k]; the groups after k move before it, or after both.
bool join(uint32_t k, const Group& next)
{
    s_before.clear();
    s_after.clear();
    for (uint32_t j = k + 1; j < s_groups.size(); ++j)
    {
        const Group& g = s_groups[j];
        bool before = independent(s_groups[k], g);
        for (const Group& a : s_after)
            before = before && independent(a, g);
        if (!before && !independent(g, next))
            return false;
        (before ? s_before : s_after).push_back(g);
    }
    Group joined = s_groups[k];
    s_parts[joined.lastPart].next = next.firstPart;
    joined.lastPart = next.lastPart;
    if (next.sampledCount > MaxSampled)
        joined.sampledCount = next.sampledCount;
    else
        for (uint32_t i = 0; i < next.sampledCount; ++i)
            addSampled(joined, next.sampled[i]);
    s_groups.resize(k);
    s_groups.insert(s_groups.end(), s_before.begin(), s_before.end());
    s_groups.push_back(joined);
    s_groups.insert(s_groups.end(), s_after.begin(), s_after.end());
    return true;
}

}

uint32_t mergeScenes(Frame& frame)
{
    if (frame.sceneCount < 3)
        return 0;
    s_groups.clear();
    s_parts.clear();
    uint32_t merged = 0;
    for (uint32_t i = 0; i < frame.sceneCount; ++i)
    {
        Group next;
        describe(frame, frame.scenes[i], next);
        uint32_t k = uint32_t(s_groups.size());
        while (k > 0 && !sameColor(s_groups[k - 1].scene, next.scene))
            --k;
        if (k > 0)
        {
            const Scene& last = s_groups[k - 1].scene;
            if (!next.scene.depthCleared && last.width == next.scene.width && last.height == next.scene.height
                && last.target.depth == next.scene.target.depth && !samples(next, next.scene.target.color)
                && join(k - 1, next))
            {
                ++merged;
                continue;
            }
        }
        s_groups.push_back(next);
    }
    if (!merged)
        return 0;

    s_draws.assign(frame.draws, frame.draws + frame.drawCount);
    uint32_t count = 0;
    for (uint32_t i = 0; i < s_groups.size(); ++i)
    {
        Scene& scene = frame.scenes[i];
        scene = s_groups[i].scene;
        scene.firstDraw = count;
        for (uint32_t p = s_groups[i].firstPart; p != None; p = s_parts[p].next)
        {
            const Part& part = s_parts[p];
            if (part.count)
                memcpy(static_cast<void*>(frame.draws + count), s_draws.data() + part.first, part.count * sizeof(DrawCall));
            count += part.count;
        }
        scene.drawCount = count - scene.firstDraw;
    }
    frame.sceneCount = uint32_t(s_groups.size());
    frame.drawCount = count;
    return merged;
}

}}
