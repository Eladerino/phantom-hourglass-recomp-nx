#pragma once
// The game programs packed into PhantomTracks.exe (the one-file Windows release; tools/embed_runtimes.cmake).
namespace ntr {
struct RuntimePackEntry {
    const char* name;  // e.g. "PhantomHourglass.exe"
    const unsigned char* begin;
    const unsigned char* end;
};
extern const RuntimePackEntry kRuntimePack[];
extern const int kRuntimePackCount;
}  // namespace ntr
