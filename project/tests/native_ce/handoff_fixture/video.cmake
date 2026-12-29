include("${CMAKE_CURRENT_LIST_DIR}/../source_hook.cmake")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${video}/rsx_vulkan_engine.c")
file(READ "${video}/rsx_vulkan_engine.c" host_video)
r1_hook(host_video "static HWND eng_create_window(u32 width, u32 height, const char* title)\n{"
    [=[static HWND eng_create_window(u32 width, u32 height, const char* title)
{
    const char* background = getenv("RSX_START_BACKGROUND");
    const DWORD visible = background && !strcmp(background, "1") ? 0 : WS_VISIBLE;]=])
foreach(style IN ITEMS WS_POPUP WS_OVERLAPPEDWINDOW)
    r1_hook(host_video "${style} | WS_VISIBLE," "${style} | visible,")
endforeach()
r1_hook(host_video "#include \"rsx_vulkan_encode.inc\""
    "#include \"rsx_vulkan_encode.inc\"\n#include \"${CMAKE_CURRENT_LIST_DIR}/video_session.inc\"")
file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_engine.c" CONTENT "@host_video@" @ONLY)
