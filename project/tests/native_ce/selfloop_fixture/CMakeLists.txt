cmake_minimum_required(VERSION 3.22)
project(R1SpuSelfLoop LANGUAGES C)
# Differential test of tools/spu_selfloop_ce.py on the hot York loop functions:
#   cmake -G Ninja -DCMAKE_C_COMPILER=clang-cl -DR1_CE_ROOT=<ce> -DR1_CE_SPU_RELIFT=<spu_regen/r1>
#         <this dir>
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(R1_CE_SPU_RELIFT "" CACHE PATH "Plain R1 SPU relift (spu_regen/r1)")
set(R1_CE_SPU_ABI "${CMAKE_CURRENT_SOURCE_DIR}/../r1_ce_spu_abi_admit.h" CACHE FILEPATH "spu_context layout guard")
# Loop tops of the York-hot eC080 / eC400 jobs (their bi goes back to a label the
# lifter also emits as a function, so steady state is that function to itself).
set(picks jobmod_6b0a3f8a0aee_eC080:12940 jobmod_6b0a3f8a0aee_eC080:12200 jobmod_d9df1fae6681_eC400:12F40)
set(tool "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/spu_selfloop_ce.py")
set(inputs "${tool}" "${CMAKE_CURRENT_SOURCE_DIR}/extract.py")
foreach(pick IN LISTS picks)
    string(REGEX REPLACE ":.*" "" image "${pick}")
    list(APPEND inputs "${R1_CE_SPU_RELIFT}/${image}/spu_recomp.c")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${inputs})
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/extract.py"
    "${R1_CE_SPU_RELIFT}" "${CMAKE_CURRENT_BINARY_DIR}/cases.inc" ${picks} COMMAND_ERROR_IS_FATAL ANY)
set(spu "${R1_CE_ROOT}/runtime/spu")
add_executable(test_selfloop test_selfloop.c)
target_compile_features(test_selfloop PRIVATE c_std_17)
target_compile_options(test_selfloop PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
    /clang:-ffp-contract=off /O2 "/FI${R1_CE_SPU_ABI}")
target_compile_definitions(test_selfloop PRIVATE SPU_INLINE_CH SPU_LS_NO_DBG SPU_USE_DISPATCH_MT
    SPU_XF_NO_EXACT SPU_XF_RZ_TRUST PORT_REQUIRE_X86_64_V3=1 _CRT_SECURE_NO_WARNINGS)
target_include_directories(test_selfloop PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/platform")
enable_testing()
add_test(NAME spu_selfloop COMMAND test_selfloop)
set_tests_properties(spu_selfloop PROPERTIES TIMEOUT 120 ENVIRONMENT_MODIFICATION "SPU_SELFLOOP=unset:")

# Native kernels (tools/r1_native_jobs.py, R1_NATIVE_JOBS bits): lifted vs the
# self-loop + native kernel, full LS / registers / pc / steps / ring compared.
set(nj_picks jobmod_6b0a3f8a0aee_eC080:12940:0 jobmod_6b0a3f8a0aee_eC080:12200:1
    jobmod_d9df1fae6681_eC400:12F40:2 jobmod_6b0a3f8a0aee_eC080:11F80:3 jobmod_6b0a3f8a0aee_eC080:12700:4
    jobmod_6b0a3f8a0aee_eC080:12780:5 jobmod_6b0a3f8a0aee_eC080:12BC0:6 jobmod_6b0a3f8a0aee_eC080:12F98:7)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/r1_native_jobs.py")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/nj")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/extract.py" --native
    "${R1_CE_SPU_RELIFT}" "${CMAKE_CURRENT_BINARY_DIR}/nj/cases.inc" ${nj_picks} COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_r1_native_jobs test_selfloop.c)
target_compile_features(test_r1_native_jobs PRIVATE c_std_17)
target_compile_options(test_r1_native_jobs PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
    /clang:-ffp-contract=off /O2 "/FI${R1_CE_SPU_ABI}")
target_compile_definitions(test_r1_native_jobs PRIVATE R1NJ_TEST SPU_INLINE_CH SPU_LS_NO_DBG SPU_USE_DISPATCH_MT
    SPU_XF_NO_EXACT SPU_XF_RZ_TRUST PORT_REQUIRE_X86_64_V3=1 _CRT_SECURE_NO_WARNINGS)
target_include_directories(test_r1_native_jobs PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/nj" "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/platform")
add_test(NAME r1_native_jobs COMMAND test_r1_native_jobs)
set_tests_properties(r1_native_jobs PROPERTIES TIMEOUT 300 ENVIRONMENT_MODIFICATION "SPU_SELFLOOP=unset:;R1_NATIVE_JOBS=unset:")

# The same differential built like the game's R1_CE_SPU_FAST images (LS probes
# compiled out, /GS-): the ungated lifted bodies must still match the kernels.
add_executable(test_r1_native_jobs_fast test_selfloop.c)
target_compile_features(test_r1_native_jobs_fast PRIVATE c_std_17)
target_compile_options(test_r1_native_jobs_fast PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
    /clang:-ffp-contract=off /O2 /GS- "/FI${R1_CE_SPU_ABI}")
target_compile_definitions(test_r1_native_jobs_fast PRIVATE R1NJ_TEST SPU_LS_PROBES=0 SPU_INLINE_CH SPU_LS_NO_DBG SPU_USE_DISPATCH_MT
    SPU_XF_NO_EXACT SPU_XF_RZ_TRUST PORT_REQUIRE_X86_64_V3=1 _CRT_SECURE_NO_WARNINGS)
target_include_directories(test_r1_native_jobs_fast PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/nj" "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/platform")
add_test(NAME r1_native_jobs_fast COMMAND test_r1_native_jobs_fast)
set_tests_properties(r1_native_jobs_fast PROPERTIES TIMEOUT 300 ENVIRONMENT_MODIFICATION "SPU_SELFLOOP=unset:;R1_NATIVE_JOBS=unset:")

# Direct-goto job loops (tools/r1_native_jobs.py goto kind): lifted vs gated
# native kernel, normal and R1_CE_SPU_FAST flags.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/njg")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/extract.py" --native
    "${R1_CE_SPU_RELIFT}" "${CMAKE_CURRENT_BINARY_DIR}/njg/cases.inc" jobmod_d9df1fae6681_eC400:CC78:8:goto
    COMMAND_ERROR_IS_FATAL ANY)
foreach(v IN ITEMS "" _fast)
    add_executable(test_r1_native_goto${v} test_gotoloop.c)
    target_compile_features(test_r1_native_goto${v} PRIVATE c_std_17)
    target_compile_options(test_r1_native_goto${v} PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
        /clang:-ffp-contract=off /O2 "/FI${R1_CE_SPU_ABI}")
    target_compile_definitions(test_r1_native_goto${v} PRIVATE R1NJ_TEST SPU_INLINE_CH SPU_LS_NO_DBG SPU_USE_DISPATCH_MT
        SPU_XF_NO_EXACT SPU_XF_RZ_TRUST PORT_REQUIRE_X86_64_V3=1 _CRT_SECURE_NO_WARNINGS)
    if(v)
        target_compile_options(test_r1_native_goto${v} PRIVATE /GS-)
        target_compile_definitions(test_r1_native_goto${v} PRIVATE SPU_LS_PROBES=0)
    endif()
    target_include_directories(test_r1_native_goto${v} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/njg" "${CMAKE_CURRENT_SOURCE_DIR}/.."
        "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/platform")
    add_test(NAME r1_native_goto${v} COMMAND test_r1_native_goto${v})
    set_tests_properties(r1_native_goto${v} PROPERTIES TIMEOUT 300)
endforeach()

# Flow job loops (tools/r1_native_jobs.py flow kind; igGeomCullClip 6dc2): lifted
# function + forwarder vs gated native kernel, normal and R1_CE_SPU_FAST flags.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/njf")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/extract.py" --native
    "${R1_CE_SPU_RELIFT}" "${CMAKE_CURRENT_BINARY_DIR}/njf/cases.inc"
    jobmod_6dc227fd2bd4_e3378:42C8:9:flow:r1gc_42C8_bulk jobmod_6dc227fd2bd4_e3378:4410:10:flow:r1gc_4410_bulk@45F0 COMMAND_ERROR_IS_FATAL ANY)
foreach(v IN ITEMS "" _fast)
    add_executable(test_r1_native_flow${v} test_flowloop.c)
    target_compile_features(test_r1_native_flow${v} PRIVATE c_std_17)
    target_compile_options(test_r1_native_flow${v} PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
        /clang:-ffp-contract=off /O2 "/FI${R1_CE_SPU_ABI}")
    target_compile_definitions(test_r1_native_flow${v} PRIVATE R1NJ_TEST SPU_INLINE_CH SPU_LS_NO_DBG SPU_USE_DISPATCH_MT
        SPU_XF_NO_EXACT SPU_XF_RZ_TRUST PORT_REQUIRE_X86_64_V3=1 _CRT_SECURE_NO_WARNINGS)
    if(v)
        target_compile_options(test_r1_native_flow${v} PRIVATE /GS-)
        target_compile_definitions(test_r1_native_flow${v} PRIVATE SPU_LS_PROBES=0)
    endif()
    target_include_directories(test_r1_native_flow${v} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/njf" "${CMAKE_CURRENT_SOURCE_DIR}/.."
        "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/platform")
    add_test(NAME r1_native_flow${v} COMMAND test_r1_native_flow${v})
    set_tests_properties(r1_native_flow${v} PROPERTIES TIMEOUT 300)
endforeach()

# RenderMatsUpdate (jobmod 96bc func_4650, R1_NATIVE_JOBS bit 11; flow kind with no
# interrupt check in the lift): lifted vs gated native kernel, also across SPU_FLOAT_RZ.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/njr")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/extract.py" --native
    "${R1_CE_SPU_RELIFT}" "${CMAKE_CURRENT_BINARY_DIR}/njr/cases.inc" jobmod_96bc5b6d77ac_e9B0:4650:11:flow
    COMMAND_ERROR_IS_FATAL ANY)
foreach(v IN ITEMS "" _fast)
    add_executable(test_r1_native_rmats${v} test_rmats.c)
    target_compile_features(test_r1_native_rmats${v} PRIVATE c_std_17)
    target_compile_options(test_r1_native_rmats${v} PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
        /clang:-ffp-contract=off /O2 "/FI${R1_CE_SPU_ABI}")
    target_compile_definitions(test_r1_native_rmats${v} PRIVATE R1NJ_TEST SPU_INLINE_CH SPU_LS_NO_DBG SPU_USE_DISPATCH_MT
        SPU_XF_NO_EXACT SPU_XF_RZ_TRUST PORT_REQUIRE_X86_64_V3=1 _CRT_SECURE_NO_WARNINGS)
    if(v)
        target_compile_options(test_r1_native_rmats${v} PRIVATE /GS-)
        target_compile_definitions(test_r1_native_rmats${v} PRIVATE SPU_LS_PROBES=0)
    endif()
    target_include_directories(test_r1_native_rmats${v} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/njr" "${CMAKE_CURRENT_SOURCE_DIR}/.."
        "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/platform")
    add_test(NAME r1_native_rmats${v} COMMAND test_r1_native_rmats${v})
    set_tests_properties(r1_native_rmats${v} PROPERTIES TIMEOUT 300)
endforeach()

# RFOM_LS_FILL (tools/r1_ls_fill.py, r1_ls_fill.h): every patched eC400 16-byte fill loop, lifted vs
# patched text, registers + whole LS compared; normal and R1_CE_SPU_FAST flags, fast path on and off.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lsfill_extract.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../../tools/r1_ls_fill.py")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lsf")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/lsfill_extract.py"
    "${R1_CE_SPU_RELIFT}" "${CMAKE_CURRENT_BINARY_DIR}/lsf/lsfill.inc" 32 COMMAND_ERROR_IS_FATAL ANY)
foreach(v IN ITEMS "" _fast)
    add_executable(test_r1_ls_fill${v} test_lsfill.c)
    target_compile_features(test_r1_ls_fill${v} PRIVATE c_std_17)
    target_compile_options(test_r1_ls_fill${v} PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
        /clang:-ffp-contract=off /O2 "/FI${R1_CE_SPU_ABI}")
    target_compile_definitions(test_r1_ls_fill${v} PRIVATE SPU_INLINE_CH SPU_LS_NO_DBG SPU_USE_DISPATCH_MT
        SPU_XF_NO_EXACT SPU_XF_RZ_TRUST PORT_REQUIRE_X86_64_V3=1 _CRT_SECURE_NO_WARNINGS)
    if(v)
        target_compile_options(test_r1_ls_fill${v} PRIVATE /GS-)
        target_compile_definitions(test_r1_ls_fill${v} PRIVATE SPU_LS_PROBES=0)
    endif()
    target_include_directories(test_r1_ls_fill${v} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/lsf" "${CMAKE_CURRENT_SOURCE_DIR}/.."
        "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/platform")
    add_test(NAME r1_ls_fill${v} COMMAND test_r1_ls_fill${v})
    add_test(NAME r1_ls_fill${v}_off COMMAND test_r1_ls_fill${v} off)
    set_tests_properties(r1_ls_fill${v} r1_ls_fill${v}_off PROPERTIES TIMEOUT 120)
endforeach()