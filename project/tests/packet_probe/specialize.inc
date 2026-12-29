        // Restrict lookahead to the acquired 128-byte line (also one mapped IO page).
        if (w == 0x0008181Cu && view && last_subch == 1 && max - n >= 4 &&
            !(off & 3u) && (off & 127u) <= 92u && put >= off && put - off >= 36u &&
            (s_pos_flip_io == GCM_NO_POS_FLIP || s_pos_flip_io >= off + 36u) &&
            !klass[0x181C >> 2] && !klass[0x1820 >> 2] &&
            s_walk_next[0x181C >> 2] >= (0x1824 >> 2) &&
            s_walk_next[0x1824 >> 2] > (0x1824 >> 2) &&
            s_walk_next[0x1808 >> 2] > (0x1808 >> 2) &&
            read_be(p + 12) == 0x00041808u && read_be(p + 20) == 0x40041824u &&
            read_be(p + 28) == 0x00041808u) {
            ++hits;
            record_header(off, w);
            regs[0x181C >> 2] = read_be(p + 4);
            regs[0x1820 >> 2] = read_be(p + 8);
            s_fifo_getoff = off + 12;
            record_header(off + 12, 0x00041808u);
            rsx_draw_engine_method_run(0x1808, 4, 1, p + 16);
            s_fifo_getoff = off + 20;
            record_header(off + 20, 0x40041824u);
            rsx_draw_engine_method_run(0x1824, 0, 1, p + 24);
            s_fifo_getoff = off + 28;
            record_header(off + 28, 0x00041808u);
            rsx_draw_engine_method_run(0x1808, 4, 1, p + 32);
            off += 36;
            s_fifo_getoff = off;
            n += 4;
            if (off == put || off == s_pos_flip_io) break;
            continue;
        }
