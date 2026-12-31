#ifndef PLATFORM_SCENES_H_
#define PLATFORM_SCENES_H_

#include <platform/render.h>

namespace pf { namespace render {

// Reorders a resolved frame so that each target is drawn in as few scenes as possible. The game draws one part of a
// character into the picture, the same part into its small shadow target, the next part into the picture...: on the
// Vita every return to the picture reloads and stores all of it. Scenes that depend on nothing in between are joined
// and the small ones move before or after. Returns the number of scenes removed.
uint32_t mergeScenes(Frame& frame);

}}

#endif
