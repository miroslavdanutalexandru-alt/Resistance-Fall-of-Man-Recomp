function(r1_ce_netctl output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(old "${sdk}/libs/network/cellNetCtl.c")
    set(src "${R1_CE_ROOT}/libs/network/cellNetCtl.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${old}" "${src}")
    file(READ "${old}" title)
    file(READ "${src}" body)
    r1_hook(body "../../runtime/ppu/ppu_memory.h" "${sdk}/runtime/ppu/ppu_memory.h")
    r1_hook(body "\"np_psnr.h\"" "\"${sdk}/libs/network/np_psnr.h\"")
    r1_hook(body "np_psnr_identity" "np_psnr_identity_key")

    # Preserve the opt-in title route and DNS override, but use CE connection
    # state for both the start dialog and sysutil's EULA callback pump.
    set(marker "/* Try to get the host machine's IP address */")
    string(FIND "${title}" "/* PORT_ONLINE (port_online.c)" first)
    string(FIND "${title}" "${marker}" last)
    if(first LESS 0 OR last LESS_EQUAL first)
        message(FATAL_ERROR "Missing title network settings")
    endif()
    math(EXPR length "${last} - ${first}")
    string(SUBSTRING "${title}" ${first} ${length} helpers)
    r1_hook(body "${marker}" "${helpers}${marker}")
    r1_hook(body "        netctl_get_host_ip(info->ip_address, sizeof(info->ip_address));"
        "        if (!netctl_online() || !netctl_get_route_ip(info->ip_address, sizeof(info->ip_address)))
            netctl_get_host_ip(info->ip_address, sizeof(info->ip_address));")
    r1_hook(body "        strncpy(info->primary_dns, \"8.8.8.8\", sizeof(info->primary_dns) - 1);"
        "        if (g_netctl_dns_override) {
            const unsigned char* d = (const unsigned char*)&g_netctl_dns_override;
            snprintf(info->primary_dns, sizeof(info->primary_dns), \"%u.%u.%u.%u\", d[0], d[1], d[2], d[3]);
        } else {
            strncpy(info->primary_dns, \"8.8.8.8\", sizeof(info->primary_dns) - 1);
        }")
    set(path "${CMAKE_CURRENT_BINARY_DIR}/ce_netctl/cellNetCtl.c")
    file(CONFIGURE OUTPUT "${path}" CONTENT "@body@" @ONLY)
    set_property(SOURCE "${path}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
        INCLUDE_DIRECTORIES "${R1_CE_ROOT}/libs/network" "${R1_CE_ROOT}/libs/system" "${R1_CE_ROOT}/include")
    set(${output} "${path}" PARENT_SCOPE)
endfunction()
