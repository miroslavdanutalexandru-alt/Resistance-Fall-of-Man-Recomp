function(r1_check_port relative expected)
    set(path "${R1_CE_PORT_ROOT}/${relative}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    file(SHA256 "${path}" actual)
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Unreviewed CE port module: ${relative}")
    endif()
endfunction()

r1_check_port(ce/port/online/port_online.c 14f25999f1ad113fc12187d850e521d44ee2e8bc63edcf387e0a66718cc33425)
r1_check_port(ce/port/online/port_online.h 472d75f41eb8927d3baa8a305def3cf416a68dd19348aeca26f7bdbfcb2130fa)
r1_check_port(libs/network/sceNp.c d166c251c348e3183b777ca1510efd7edb9f38a8257db762d7b62ef2d0c645eb)
# Keep the reviewed online module independent of unrelated port targets.
add_library(ce_port_online STATIC "${R1_CE_PORT_ROOT}/ce/port/online/port_online.c")
target_include_directories(ce_port_online PUBLIC "${R1_CE_PORT_ROOT}/ce/port/online"
    PRIVATE "${R1_CE_PORT_ROOT}/include" "${R1_CE_PORT_ROOT}/runtime"
    "${R1_CE_PORT_ROOT}/runtime/ppu" "${R1_CE_PORT_ROOT}/libs/network" "${R1_CE_PORT_ROOT}/libs/system")
target_link_libraries(ce_port_online PRIVATE ws2_32 secur32 crypt32)
target_link_libraries(ps3recomp_runtime PRIVATE ce_port_online)
list(REMOVE_ITEM units "${sdk}/libs/network/port_online.c" "${sdk}/libs/network/sceNp.c")
set(manager "${R1_CE_PORT_ROOT}/libs/network/sceNp.c")
set(bridge "${CMAKE_CURRENT_SOURCE_DIR}/ce_np_bridge.c")
list(APPEND migrated "${manager}" "${bridge}")
set_property(SOURCE "${manager}" "${bridge}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
    INCLUDE_DIRECTORIES "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/ppu"
    "${R1_CE_ROOT}/libs/network" "${R1_CE_PORT_ROOT}/ce/port/online")
set_property(SOURCE "${manager}" "${bridge}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
    COMPILE_DEFINITIONS SPU_COH_BITMAP_H spu_coh_line_reserved=spu_coh_is_reserved)

add_executable(test_ce_np_offline EXCLUDE_FROM_ALL test_ce_np_offline.c "${bridge}")
target_include_directories(test_ce_np_offline PRIVATE "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/ppu"
    "${R1_CE_ROOT}/libs/network" "${R1_CE_PORT_ROOT}/ce/port/online")
add_test(NAME r1_ce_np_offline COMMAND test_ce_np_offline)
