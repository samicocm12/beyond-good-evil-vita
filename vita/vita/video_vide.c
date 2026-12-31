/* No video yet: every stream fails to open, which the engine treats as a missing file. */
#include "../video.h"

tVideoStream* VID_pst_OpenFile(const char* path, int wantSound) { return 0; }
tVideoStream* VID_pst_OpenReader(tVideoReadFunc read, void* user, int wantSound) { return 0; }
void VID_Close(tVideoStream* video) {  }
int VID_i_Width(const tVideoStream* video) { return 0; }
int VID_i_Height(const tVideoStream* video) { return 0; }
int VID_i_FrameNum(const tVideoStream* video) { return 0; }
int VID_i_FrameCount(const tVideoStream* video) { return 0; }
int VID_b_Ended(const tVideoStream* video) { return 1; }
int VID_b_Waiting(tVideoStream* video) { return 0; }
int VID_b_DecodeFrame(tVideoStream* video) { return 0; }
void VID_NextFrame(tVideoStream* video) {  }
int VID_b_NextAlsoDue(tVideoStream* video) { return 0; }
void VID_CopyToBuffer(tVideoStream* video, void* dest, int pitch, int destHeight, int withAlpha) {  }
int VID_b_HasSound(const tVideoStream* video) { return 0; }
int VID_i_SoundRate(const tVideoStream* video) { return 0; }
int VID_i_SoundChannels(const tVideoStream* video) { return 0; }
int VID_i_SoundRead(tVideoStream* video, void* dest, int bytes) { return 0; }
void VID_SoundPlayed(tVideoStream* video, int64_t frames) {  }
