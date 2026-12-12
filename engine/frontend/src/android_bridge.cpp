// Android only: the on-screen pad's calls into the game (com.ntrrecomp.engine.NativeInput). (The program's output goes to
// logcat and log.txt: log_file.cpp.)
#ifdef __ANDROID__
#include <android/log.h>
#include <jni.h>

#include <algorithm>

#include "achievement_view.hpp"
#include "game.hpp"
#include "game_info.hpp"
#include "ntr/runtime.hpp"
#include "pad_input.hpp"
#include "rom_art.hpp"

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetButtons)(JNIEnv*, jclass, jint held) {
    const uint32_t was = ntr::pad::held.exchange(uint32_t(held));
    ntr::pad::pressed.fetch_or(uint32_t(held) & ~was);  // (a press, kept even if let go before the next frame)
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetMic)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::blow.store(on != JNI_FALSE);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetMicSample)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::blow_sample.store(on != JNI_FALSE);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetLid)(JNIEnv*, jclass, jboolean closed) {
    ntr::pad::lid.store(closed != JNI_FALSE);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativePulseLid)(JNIEnv*, jclass) {
    ntr::pulse_lid_close();
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeShowScreen)(JNIEnv*, jclass, jint layout) {
    ntr::pad::show.store(int(layout));
}

extern "C" JNIEXPORT jint JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeMapOffset)(JNIEnv*, jclass) {
    return jint(ntr::pad::map_dy.load());
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeMapHidden)(JNIEnv*, jclass) {
    return ntr::pad::map_hidden.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetMap)(JNIEnv*, jclass, jint x, jint y, jint w, jint h) {
    ntr::pad::map_x.store(int(x));
    ntr::pad::map_y.store(int(y));
    ntr::pad::map_h.store(int(h));
    ntr::pad::map_w.store(int(w));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetSmooth)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::smooth.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetHdText)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::hd_text.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetSubtitles)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::subtitles.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetPadMode)(JNIEnv*, jclass, jint mode) {
    ntr::pad::pad_mode.store(mode >= 0 && mode <= 2 ? mode : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetPadPlay)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::pad_play.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetTrainOptions)(JNIEnv*, jclass, jint bits) {
    ntr::pad::train_opts.store(bits & 7);
}

extern "C" JNIEXPORT jint JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeVehicleMode)(JNIEnv*, jclass) {
    return ntr::pad::vehicle_mode.load();
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetVehicleOverlay)(JNIEnv*, jclass, jint scale,
                                                                                    jint opacity, jint flags) {
    ntr::pad::vehicle_scale.store(scale >= 50 && scale <= 200 ? int(scale) : 100);
    ntr::pad::vehicle_opacity.store(opacity >= 5 && opacity <= 100 ? int(opacity) : 60);
    ntr::pad::vehicle_flags.store(flags & 7);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetAimMode)(JNIEnv*, jclass, jint v) {
    ntr::pad::aim_mode.store(v >= 0 && v <= 1 ? v : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetAimSpeed)(JNIEnv*, jclass, jint v) {
    ntr::pad::aim_speed.store(v >= 0 && v <= 4 ? v : 2);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetPointerSpeed)(JNIEnv*, jclass, jint v) {
    ntr::pad::pointer_speed.store(v >= 0 && v <= 2 ? v : 1);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetMenuHold)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::menu_hold.store(on != JNI_FALSE);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetChoiceSelect)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::choice_select.store(on ? 1 : 0);
}

// The menu's picture in `slot` (rom_art.hpp, from the player's ROM as the game started): {w, h, argb...}, or null.
extern "C" JNIEXPORT jintArray JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeMenuPicture)(JNIEnv* env, jclass, jint slot) {
    const ntr::RomPicture p = ntr::published_menu_picture(slot);
    if (p.empty() || p.argb.size() != size_t(p.w) * size_t(p.h)) return nullptr;
    const jsize n = jsize(2 + p.argb.size());
    jintArray out = env->NewIntArray(n);
    if (!out) return nullptr;
    const jint size[2] = {p.w, p.h};
    env->SetIntArrayRegion(out, 0, 2, size);
    env->SetIntArrayRegion(out, 2, jsize(p.argb.size()), reinterpret_cast<const jint*>(p.argb.data()));
    return out;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetItemHold)(JNIEnv*, jclass, jint v) {
    ntr::pad::item_hold.store(v >= 0 && v <= 1 ? v : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetPadMap)(JNIEnv* env, jclass, jstring map) {
    const char* text = env->GetStringUTFChars(map, nullptr);
    {
        std::lock_guard<std::mutex> lock(ntr::pad::pad_map_mutex);
        ntr::pad::pad_map_text = text ? text : "";
    }
    if (text) env->ReleaseStringUTFChars(map, text);
    ntr::pad::pad_map_new = true;
}

// The vehicles' buttons (GameMenu: "train_map" / "boat_map", as in settings.ini). set: ntr::VehicleSet (0 train, 1 boat).
extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetVehicleMap)(JNIEnv* env, jclass, jint set, jstring map) {
    if (set < 0 || set > 1) return;
    const char* text = env->GetStringUTFChars(map, nullptr);
    {
        std::lock_guard<std::mutex> lock(ntr::pad::pad_map_mutex);
        ntr::pad::vehicle_map_text[set] = text ? text : "";
    }
    if (text) env->ReleaseStringUTFChars(map, text);
    ntr::pad::vehicle_map_new[set] = true;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetFps)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::fps.store(on != JNI_FALSE);
}

extern "C" JNIEXPORT jfloat JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeGameFps)(JNIEnv*, jclass) {
    return jfloat(ntr::pad::game_fps10.load()) / 10.0f;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSaveState)(JNIEnv*, jclass, jint slot) {
    ntr::pad::state_save.store(int(slot));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeLoadState)(JNIEnv*, jclass, jint slot) {
    ntr::pad::state_load.store(int(slot));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetVideo)(JNIEnv*, jclass, jboolean gpu, jint scale) {
    ntr::pad::video.store((gpu != JNI_FALSE ? 1 << 8 : 0) | (int(scale) & 0xFF));
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeGpuFailed)(JNIEnv*, jclass) {
    return ntr::pad::gpu_failed.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetFpsCorner)(JNIEnv*, jclass, jint corner) {
    ntr::pad::fps_corner.store(int(corner) & 3);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetUnpaced)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::unpaced.store(on != JNI_FALSE);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetStick)(JNIEnv*, jclass, jfloat x, jfloat y) {
    ntr::pad::stick_x.store(int(x * 1000.0f));
    ntr::pad::stick_y.store(int(y * 1000.0f));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetCompute)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::compute.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeComputeFailed)(JNIEnv*, jclass) {
    return ntr::pad::compute_failed.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetTextures)(JNIEnv*, jclass, jint mode) {
    ntr::pad::textures.store(int(mode));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetInterpolate)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::interpolate.store(on ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetWide)(JNIEnv*, jclass, jint mode) {
    ntr::pad::wide_mode.store(std::clamp(int(mode), 0, 3));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetStickMode)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::stick_mode.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeRequestResume)(JNIEnv*, jclass) {
    ntr::pad::resume_done.store(false);
    ntr::pad::resume_request.store(true);
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeFluteActive)(JNIEnv*, jclass) {
    return ntr::pad::flute_active.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetFlutePipe)(JNIEnv*, jclass, jint pipe) {
    ntr::pad::flute_pipe.store(pipe >= 0 && pipe < 6 ? int(pipe) : -1);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativePlayFluteSong)(JNIEnv*, jclass, jint song) {
    ntr::pad::flute_song.store(song >= 0 && song < 5 ? int(song) : -1);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetFluteSingleScreen)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::flute_single.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetFluteAutoDuet)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::flute_auto_duet.store(on != JNI_FALSE);
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeResumeDone)(JNIEnv*, jclass) {
    return ntr::pad::resume_done.load() && !ntr::pad::resume_request.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeAchievementsData)(JNIEnv* env, jclass) {
    std::string out;
    if (ntr::AchievementsSnapshot snap; ntr::game::achievements(snap)) {
        out.reserve(snap.items.size() * 120);
        out += std::to_string(snap.unlocked_count) + "\t" + std::to_string(snap.total_count) + "\t" +
               std::to_string(snap.unlocked_points) + "\t" + std::to_string(snap.total_points) + "\n";
        for (const auto& a : snap.items) {
            out += std::to_string(a.number) + "\t" + a.id + "\t" + a.title + "\t" + a.description + "\t" +
                   std::to_string(a.points) + "\t" + a.category + "\t" +
                   (a.unlocked ? "1" : "0") + "\t" + std::to_string(a.progress_cur) + "\t" +
                   std::to_string(a.progress_max) + "\n";
        }
    }
    return env->NewStringUTF(out.c_str());
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeResetAchievements)(JNIEnv*, jclass) {
    ntr::game::reset_achievements();
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetFixes)(JNIEnv*, jclass, jint fixes) {
    ntr::pad::fixes.store(std::clamp(int(fixes), 0, 3));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetKeyMap)(JNIEnv* env, jclass, jstring map) {
    const char* text = map ? env->GetStringUTFChars(map, nullptr) : nullptr;
    {
        std::lock_guard<std::mutex> lock(ntr::pad::key_map_mutex);
        ntr::pad::key_map_text = text ? text : "";
    }
    if (text) env->ReleaseStringUTFChars(map, text);
    ntr::pad::key_map_new = true;
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeIsDevEnabled)(JNIEnv*, jclass) {
    return ntr::pad::dev_enabled.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDebugOverlay)(JNIEnv*, jclass) {
    return ntr::pad::debug_overlay_state.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetDebugOverlay)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::debug_overlay_req.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT jint JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDebugSpeed)(JNIEnv*, jclass) {
    return jint(ntr::pad::debug_speed_state.load());
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetDebugSpeed)(JNIEnv*, jclass, jint idx) {
    ntr::pad::debug_speed_req.store(std::clamp(int(idx), 0, 3));
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDebugHold)(JNIEnv*, jclass) {
    return ntr::pad::debug_hold_state.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetDebugHold)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::debug_hold_req.store(on != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDebugStep)(JNIEnv*, jclass) {
    ntr::pad::debug_step_req.fetch_add(1);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDebugSave)(JNIEnv*, jclass) {
    ntr::pad::debug_save_req.store(true);
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDebugLoad)(JNIEnv*, jclass) {
    ntr::pad::debug_load_req.store(true);
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSandbox)(JNIEnv*, jclass) {
    return ntr::pad::sandbox_state.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSandboxAvailable)(JNIEnv*, jclass) {
    return ntr::pad::sandbox_available.load() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSetSandbox)(JNIEnv*, jclass, jboolean on) {
    ntr::pad::sandbox_req.store(on != JNI_FALSE ? 1 : 2);
}

extern "C" JNIEXPORT jint JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDevStates)(JNIEnv*, jclass) {
    return jint(ntr::pad::dev_states_count.load());
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeDevQuickState)(JNIEnv*, jclass, jboolean load) {
    ntr::pad::dev_state_req.store(load != JNI_FALSE ? 2 : 1);
}

extern "C" JNIEXPORT jobjectArray JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeTestStates)(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
    jclass strCls = env->FindClass("java/lang/String");
    jobjectArray arr = env->NewObjectArray(jsize(ntr::pad::test_states_list.size()), strCls, nullptr);
    for (size_t i = 0; i < ntr::pad::test_states_list.size(); i++) {
        jstring s = env->NewStringUTF(ntr::pad::test_states_list[i].c_str());
        env->SetObjectArrayElement(arr, jsize(i), s);
        env->DeleteLocalRef(s);
    }
    return arr;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeLoadTestState)(JNIEnv* env, jclass, jstring name) {
    const char* text = name ? env->GetStringUTFChars(name, nullptr) : nullptr;
    {
        std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
        ntr::pad::load_test_state_req = text ? text : "";
    }
    if (text) env->ReleaseStringUTFChars(name, text);
}

// The dev sandbox's story saves (dev/saves/): their labels, and starting the sandbox on one (by its place in the list).
extern "C" JNIEXPORT jobjectArray JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeSandboxSaves)(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
    jclass strCls = env->FindClass("java/lang/String");
    jobjectArray arr = env->NewObjectArray(jsize(ntr::pad::sandbox_saves_list.size()), strCls, nullptr);
    for (size_t i = 0; i < ntr::pad::sandbox_saves_list.size(); i++) {
        jstring s = env->NewStringUTF(ntr::pad::sandbox_saves_list[i].c_str());
        env->SetObjectArrayElement(arr, jsize(i), s);
        env->DeleteLocalRef(s);
    }
    return arr;
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeLoadSandboxSave)(JNIEnv*, jclass, jint index) {
    std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
    ntr::pad::load_sandbox_save_req = int(index);
}

extern "C" JNIEXPORT jobjectArray JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeWarpCourses)(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
    jclass strCls = env->FindClass("java/lang/String");
    jobjectArray arr = env->NewObjectArray(jsize(ntr::pad::warp_courses_list.size()), strCls, nullptr);
    for (size_t i = 0; i < ntr::pad::warp_courses_list.size(); i++) {
        jstring s = env->NewStringUTF(ntr::pad::warp_courses_list[i].c_str());
        env->SetObjectArrayElement(arr, jsize(i), s);
        env->DeleteLocalRef(s);
    }
    return arr;
}

extern "C" JNIEXPORT jstring JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeWarpWhere)(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
    return env->NewStringUTF(ntr::pad::warp_where_text.c_str());
}

extern "C" JNIEXPORT jstring JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeWarpArmed)(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lock(ntr::pad::dev_data_mutex);
    return env->NewStringUTF(ntr::pad::warp_armed_text.c_str());
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeWarpArm)(JNIEnv*, jclass, jint course, jint exitIdx) {
    ntr::pad::warp_arm_exit_req.store(int(exitIdx));
    ntr::pad::warp_arm_course_req.store(int(course));
}

extern "C" JNIEXPORT void JNICALL NTR_JNI(NTR_INPUT_CLASS, nativeWarpCancel)(JNIEnv*, jclass) {
    ntr::pad::warp_cancel_req.store(true);
}

#endif
