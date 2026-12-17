# Node Binary Layout

Node `i` starts at file offset `i * node_size`. Block 0 holds the
[tree header](header_bin_layout.md). All offsets below are byte offsets
within a node. Paired offsets give the lite / normal positions, respectively.

## Metadata

Each node reserves the first 64 bytes for metadata (`BPTR_NODE_METADATA_BYTE`).
The [node serializer](../src/bptr_node.c) skips unused metadata bytes. Their
contents are undefined.

## Flags

Every node starts with a 16-bit `flags` field. Only bit 0
(`BPTR_NODE_FLAG_VALID`, mask `0x0001`) is defined. A set bit identifies a
valid node. A clear bit identifies a vacant block on the free list.
For valid nodes, `level` alone determines whether the node is a leaf.

## Invalid Node (Vacant in free list)

| Offset | Type | Field         | Description |
| ------ | ---- | ------------- | ----------- |
| 0      | u16  | flags         | [Valid bit](#flags) clear |
| 2      | uptr | next free     | Index of next free block, or 0 at the end of the list |
| 6/10   | N/A  | End of fields | First unused byte of the vacant block |

## Valid Node

| Offset | Type | Field         | Description |
| ------ | ---- | ------------- | ----------- |
| 0      | u16  | flags         | [Valid bit](#flags) set |
| 2      | u16  | level         | 0 for a leaf, positive for an internal node |
| 4      | u32  | key count     | Number of keys stored in the node |
| 8      | u32  | checksum      | Reserved for a checksum, currently unused |
| 12     | uptr | parent        | Parent index, or 0 for the root |
| 16/20  | uptr | next          | Right sibling index, or 0 at the end of the level |
| 20/28  | N/A  | End of fields | First unused byte of the 64-byte metadata area |

Sibling links run only to the right. A split gives the new sibling the
original `next` index, then sets the original node's `next` to the new sibling.

### Payload

The serializer writes two consecutive arrays without alignment padding or
space for unused keys. Let `n = key_count` and `P` be the index width in bytes.

| Offset | Leaf | Internal node |
| ------ | ---- | ------------- |
| `64` | Sorted keys (`n * key_size` bytes) | Sorted keys (`n * key_size` bytes) |
| `64 + n * key_size` | `n` values (`n * value_size` bytes) | `n + 1` child indices (`(n + 1) * P` bytes) |

In memory, [`_bptr_node_md_set`](../src/bptr_node.h) computes an aligned
`vals_off` from the node's maximum key count. On disk, the second array
immediately follows the `n` stored keys.

### Size of Node Index (`uptr`)

The [header's lite flag](header_bin_layout.md#size-of-node-index-uptr)
selects 4-byte indices for a lite tree and 8-byte indices for a normal tree.
