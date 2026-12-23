# B+Tree Header Binary Layout

The header occupies block 0 of the file. Each subsequent block holds a
[node](node_bin_layout.md). All offsets are in bytes. Paired offsets give
the lite / normal positions, respectively.

## Layout

| Offset | Type    | Field           | Description |
| ------ | ------- | --------------- | ----------- |
| 0      | char[4] | magic string    | Four bytes `BPTR` |
| 4      | u32     | version         | Bits 0–6 encode the version (mask `0x7f`). Bit 7 (`0x80`) selects lite mode when set. |
| 8      | u32     | node size       | Block size in bytes, including the 64-byte metadata area in each node |
| 12     | u16     | key size        | Key size in bytes |
| 14     | u16     | value size      | Value size in bytes |
| 16     | u64     | record count    | Total number of records in the tree |
| 24     | u32     | tree height     | Number of levels, or 0 for an empty tree |
| 28     | uptr    | root index      | Index of root node, or 0 for an empty tree |
| 32/36  | uptr    | free list head  | Index of first vacant node, or 0 for an empty free list |
| 36/44  | uptr    | free list count | Number of vacant nodes in the free list |
| 40/52  | uptr    | node count      | Number of valid nodes in the tree |

### Size of Node Index (`uptr`)

The same width applies to the header's `uptr` fields, node links and child indices.

| Mode | Bytes | Size macro | Type macro |
| ---- | ----- | ---------- | ---------- |
| Lite | 4 | `BPTR_LITE_PTR_BYTE` | `BPTR_LITE_PTR_TYPE` (`uint32_t`) |
| Normal | 8 | `BPTR_NORM_PTR_BYTE` | `BPTR_NORM_PTR_TYPE` (`uint64_t`) |

After reading the header, `bptr_load` calls
[`_bptr_node_md_set`](../src/bptr_node.h) to derive node capacities and
in-memory offsets from the sizes and mode. These fields exist only in memory.
If this step fails, `bptr_load` returns `NULL` with `bptr_errno` set to
`BPTR_E_ITRNL_STATE` before initializing the cache.
