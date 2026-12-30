cmake_minimum_required(VERSION 3.22)
project(R1Bucketer LANGUAGES C)
# Native IGG::SpuBucketer (project/rfom_bucketer.h) against the lifted SPU job:
#   cmake -G Ninja -DCMAKE_C_COMPILER=clang-cl -DR1_CE_ROOT=<ce> -DR1_CE_SPU_RELIFT=<spu_regen/r1> <this dir>
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(R1_CE_SPU_RELIFT "" CACHE PATH "Plain R1 SPU relift (spu_regen/r1)")
set(R1_CE_SPU_ABI "${CMAKE_CURRENT_SOURCE_DIR}/../r1_ce_spu_abi_admit.h" CACHE FILEPATH "spu_context layout guard")
set(image jobmod_2c35198139bb_eD50)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/gen.py"
    "${R1_CE_SPU_RELIFT}/${image}/spu_recomp.c" "${R1_CE_SPU_RELIFT}/_work/${image}/p.elf")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gen.py"
    "${R1_CE_SPU_RELIFT}" ${image} "${CMAKE_CURRENT_BINARY_DIR}/funcs.inc" COMMAND_ERROR_IS_FATAL ANY)
set(spu "${R1_CE_ROOT}/runtime/spu")
add_executable(test_bucketer test_bucketer.c)
target_compile_features(test_bucketer PRIVATE c_std_17)
target_compile_options(test_bucketer PRIVATE -fno-strict-aliasing -fwrapv /arch:AVX2
    /clang:-ffp-contract=off /O2 "/FI${R1_CE_SPU_ABI}")
target_compile_definitions(test_bucketer PRIVATE SPU_LS_NO_DBG SPU_LS_PROBES=0 PORT_REQUIRE_X86_64_V3=1
    _CRT_SECURE_NO_WARNINGS)
target_include_directories(test_bucketer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../../.."
    "${CMAKE_CURRENT_SOURCE_DIR}/.." "${spu}" "${R1_CE_ROOT}/runtime" "${R1_CE_ROOT}/include"
    "${R1_CE_ROOT}/runtime/platform")
enable_testing()
add_test(NAME r1_bucketer COMMAND test_bucketer)
set_tests_properties(r1_bucketer PROPERTIES TIMEOUT 300)
