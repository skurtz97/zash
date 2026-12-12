/**
 * @file bytecode.h
 * @brief Binary IR (.zashc) serialization, loading, and disassembly.
 *
 * A `.zashc` file is a pre-parsed, endian-independent binary representation
 * of a shell script's AST (magic `\x1bZBC`, version 1, string pool, and flat
 * tagged node/word/cond/redir records).  `zashc` writes it; `zash` detects
 * the magic bytes when opening a script and executes directly with zero
 * lexing or parsing.
 */
#ifndef ZASH_ZBC_H
#define ZASH_ZBC_H

#include "ast.h"

/** @brief 4-byte `.zashc` magic header: ESC 'Z' 'B' 'C'. */
static constexpr unsigned char ZBC_MAGIC[4] = {0x1b, 'Z', 'B', 'C'};
static constexpr uint8_t ZBC_VERSION = 1;
static constexpr size_t ZBC_HEADER_LEN = 16;

/** @brief Does @p buf (of at least 4 bytes) start with the `.zashc` magic? */
static inline bool zbc_is_magic(const unsigned char *buf, size_t len) {
    return len >= 4 && buf[0] == ZBC_MAGIC[0] && buf[1] == ZBC_MAGIC[1] &&
           buf[2] == ZBC_MAGIC[2] && buf[3] == ZBC_MAGIC[3];
}

/** @brief Encoding flags for zbc_encode(). */
enum : unsigned {
    ZBC_STRIP = 1u << 0, /**< strip line numbers (-s, like luac -s) */
};

/**
 * @brief Serialize @p ncmds parsed command trees into a `.zashc` buffer.
 * @param cmds     Array of top-level command nodes.
 * @param ncmds    Number of commands.
 * @param flags    Bitmask of ZBC_* encoding flags.
 * @param out_len  Receives the byte length of the returned buffer.
 * @return Heap-allocated `.zashc` image (caller frees), or nullptr on error.
 */
[[nodiscard]] unsigned char *zbc_encode(node *const *cmds, size_t ncmds,
                                        unsigned flags, size_t *out_len);

/**
 * @brief Read an entire `.zashc` file from @p fd (bounded to 16 MiB).
 * @return Heap-allocated bytes (caller frees), or nullptr on I/O/size error.
 */
[[nodiscard]] unsigned char *zbc_read_fd(int fd, size_t *out_len);

/**
 * @brief Deserialize a `.zashc` buffer into @p a.
 * @param buf     Input bytes.
 * @param len     Byte length of @p buf.
 * @param a       Arena receiving the top-level AST nodes (function bodies get
 *                their own arena, matching parser.c).
 * @param out     Receives a scratch/arena-allocated array of top-level nodes.
 * @param ncmds   Receives the number of top-level nodes.
 * @return true on success, false if @p buf is corrupt, truncated, or wrong
 *         version.
 */
[[nodiscard]] bool zbc_decode(const unsigned char *buf, size_t len, arena *a,
                              node ***out, size_t *ncmds);

/**
 * @brief Disassemble a list of AST nodes to `out1` (for `zashc -l`).
 */
void zbc_disasm(node *const *cmds, size_t ncmds);

/**
 * @brief Drop the decoder's reference to each function arena in a decoded
 *        program, once the caller has finished with the tree. Functions the
 *        program defined keep theirs through func_define()'s reference.
 */
void zbc_free_funcs(node *const *cmds, size_t ncmds);

#endif
