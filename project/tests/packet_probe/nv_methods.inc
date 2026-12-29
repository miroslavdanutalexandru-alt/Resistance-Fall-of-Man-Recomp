int fixture_memory(void)
{
    return vm_init() == CELL_OK &&
           vm_commit(VM_HLE_INJECT_BASE,VM_HLE_INJECT_SIZE) == CELL_OK &&
           vm_commit(0xc0000000u,0x1000000) == CELL_OK &&
           cellGcm_syscall_bringup(0x1000000) == 0xc0000000u;
}

// Synthetic horizontal 2:1 resolve using R1's recorded offsets and tile pitches.
int fixture_blit(u32 src, u32 dst, u32 w, u32 h, u32 x, u32 fmt)
{
    const u32 sentinel = 0x11223344;
    vm_write32(0xc0000000u + src, sentinel);
    vm_write32(0xc0000000u + dst + x*4, 0);
    gcm_2d_method(3,0x184,0xfeed0000);
    gcm_2d_method(3,0x300,0xa);
    gcm_2d_method(3,0x304,5120u << 16);
    gcm_2d_method(3,0x30c,dst);
    gcm_2d_method(6,0x184,0xfeed0000);
    gcm_2d_method(6,0x300,fmt);
    gcm_2d_method(6,0x308,0);
    gcm_2d_method(6,0x30c,(720u << 16) | 1280);
    gcm_2d_method(6,0x310,x);
    gcm_2d_method(6,0x314,(h << 16) | w);
    gcm_2d_method(6,0x318,0x200000);
    gcm_2d_method(6,0x31c,0x100000);
    gcm_2d_method(6,0x400,(720u << 16) | 2560);
    gcm_2d_method(6,0x404,10240);
    gcm_2d_method(6,0x408,src);
    gcm_2d_method(6,0x40c,0);
    return vm_read32(0xc0000000u + dst + x*4) == (fmt == 3 ? sentinel : 0);
}
