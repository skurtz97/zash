/**
 * @file charset.h
 * @brief ASCII control characters used by the parser and line editor.
 *
 * zash is built in ASCII mode on all platforms (including z/OS via
 * `-fzos-le-char-mode=ascii`); MVS data-set and control-block bytes are
 * converted at the boundary in mvsfmt.c / sys_zos.c.
 */
#ifndef ZASH_CHARSET_H
#define ZASH_CHARSET_H

#if 'A' != 0x41
#error "zash requires an ASCII build (-fzos-le-char-mode=ascii on z/OS)"
#endif

enum : int {
    CH_ESC = 0x1b,
    CH_DEL = 0x7f, /* what most terminals send for Backspace */
    CH_CTRL_A = 0x01,
    CH_CTRL_B = 0x02,
    CH_CTRL_C = 0x03,
    CH_CTRL_D = 0x04,
    CH_CTRL_E = 0x05,
    CH_CTRL_F = 0x06,
    CH_CTRL_G = 0x07,
    CH_CTRL_H = 0x08,
    CH_CTRL_K = 0x0b,
    CH_CTRL_L = 0x0c,
    CH_CTRL_N = 0x0e,
    CH_CTRL_P = 0x10,
    CH_CTRL_R = 0x12,
    CH_CTRL_T = 0x14,
    CH_CTRL_U = 0x15,
    CH_CTRL_V = 0x16,
    CH_CTRL_W = 0x17,
    CH_CTRL_X = 0x18,
    CH_CTRL_Y = 0x19,
    CH_CTRL_Z = 0x1a,
};

#endif
