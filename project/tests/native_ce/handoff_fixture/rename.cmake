# Rename both definitions and cross-unit references, leaving runtime imports alone.
file(MAKE_DIRECTORY "${out}")
execute_process(COMMAND "${nm}" --defined-only --extern-only --just-symbol-name ${objects}
    OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL "\\?func_[0-9A-Fa-f]+@@YAXPEAUppu_context@@@Z" names "${symbols}")
if(NOT names OR NOT symbols MATCHES "function_table_count")
    message(FATAL_ERROR "Unexpected R1 frontend lift ABI")
endif()
string(REGEX REPLACE "\\?func_([0-9A-Fa-f]+)@@YAXPEAUppu_context@@@Z"
    "?func_\\1@@YAXPEAUppu_context@@@Z ?menu_func_\\1@@YAXPEAUppu_context@@@Z" pairs "${names}")
string(REPLACE ";" "\n" pairs "${pairs}")
file(WRITE "${out}/symbols.txt" "function_table menu_function_table\nfunction_table_count menu_function_table_count\n${pairs}\n")
foreach(object IN LISTS objects)
    get_filename_component(name "${object}" NAME)
    execute_process(COMMAND "${objcopy}" "--redefine-syms=${out}/symbols.txt"
        "${object}" "${out}/${name}" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
