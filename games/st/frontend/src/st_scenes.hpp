// Spirit Tracks's scenes (courses) by index (st_scenes.cpp).
#pragma once

namespace st {

constexpr int kSceneCount = 0x79;  // SceneIndex_Max
// The internal name of a scene ("f_aboda"), or "?" for an index out of range.
const char* scene_name(int scene);

}  // namespace st
