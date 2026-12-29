# Include before adding the SDK. Older CE game build directories cache OFF;
# those builds deliver callbacks and silent PCM even beside the correct DLLs.
if(R1_NATIVE_CE_GAME)
    set(PS3RECOMP_FFMPEG_RUNTIME ON CACHE BOOL "Decode R1 H.264 and AC-3 at runtime" FORCE)
    set(PS3RECOMP_FFMPEG_INCLUDE_DIR "${sdk}/../ffmpeg/include" CACHE PATH "R1 FFmpeg headers")
endif()
