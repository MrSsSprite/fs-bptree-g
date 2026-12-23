#ifndef BPTR_NODE_H
#define BPTR_NODE_H


/*----------------------------- Public Includes ------------------------------*/
#include "../bptree.h"
#include "bptr_internal.h"
#include <stddef.h>
#include "bptr_utils.h"
/*--------------------------- Public Includes END ----------------------------*/


/*------------------------------ Public Defines ------------------------------*/
#define BPTR_NODE_FLAG_VALID     (0x0001u)      // 0：削除済み／空き、1：有効
/*---------------------------- Public Defines END ----------------------------*/


/*------------------------------ Public Macros -------------------------------*/
#define bptr_node_vals(self, node) \
   ((char*)(node) + (self)->node_md[*(uint16_t*)(node) == 0].vals_off)
#define bptr_leaf_vali(self, node, i) \
   ((char*)(node) + (self)->node_md[1].vals_off \
    + (size_t)(i) * (self)->value_size)
#define bptr_brch_vals(self, node, T) \
   ((T*)((char*)(node) + (self)->node_md[0].vals_off))

#define _node_brch_vals_get(self, node, idx) \
   ((self)->is_lite \
       ? bptr_brch_vals((self), (node), BPTR_LITE_PTR_TYPE)[(idx)] \
       : bptr_brch_vals((self), (node), BPTR_NORM_PTR_TYPE)[(idx)])

#define _node_val_cnt(node) \
   ((node)->level == 0 ? (node)->key_count : (node)->key_count + 1)
/*---------------------------- Public Macros END -----------------------------*/


/*----------------------------- Public Typedefs ------------------------------*/
/*--------------------------- Public Typedefs END ----------------------------*/


/*------------------------------ Public Structs ------------------------------*/
struct bptr_node
{
   uint16_t level;
   uint16_t flags;
   _Bool is_dirty;
   bptr_node_t node_idx;   // node index in block size; 0 if not yet in file
   uint32_t key_count, checksum;
   bptr_node_t parent, next;
   _Alignas(max_align_t) char keys[];
};
/*---------------------------- Public Structs END ----------------------------*/


/*----------------------------- Public Functions -----------------------------*/
struct bptr_node *bptr_node_new
 (struct bptr *self, bptr_node_t parent);
 
int bptr_node_erase(struct bptr *self, struct bptr_node *node,
                    bptr_node_ki_t idx);
int bptr_node_load
 (struct bptr *self, bptr_node_t node_idx, struct bptr_node *node);
/**
 * @brief   unload a bptr node
 *
 * Calling this function claims that a node is no longer needed, and the
 * program can hence opt to free it at any time.
 *
 * @param   self  bptr obj.
 * @param   node  the node to be unloaded
 *
 * @note    The node may still be cached depending on the implementation.
 * @note    The library is responsible for flushing, when necessary. Thus,
 *          user is not (though allowed) responsible to flush the node.
 */
void bptr_node_unload(struct bptr *self, struct bptr_node *node);
/**
 * @brief   flush a bptr node to file.
 * @param   self  bptr obj.
 * @param   node  the node to be flushed
 * @return  same as if bptr_io_flush_node is called (bptr_io_flush_node sets
 *          @c bptr_errno on failure).
 * @return  0           Success
 * @return  BPTR_E_...  Corresponding type of failure
 * @see     bptr_io_flush_node
 */
int bptr_node_flush(struct bptr *self, struct bptr_node *node);
struct bptr_node *bptr_node_fetch(struct bptr *self, bptr_node_t node_idx);
/**
 * @brief   Search for a key within a node's key array
 *
 * Performs a binary search to locate the first key in @p node that is not less
 * than @p key . This index serves as the exact match or the potential insertion
 * point.
 *
 * @param[in]  self     B+Tree instance.
 * @param[in]  node     node to be searched.
 * @param[in]  key      target key to locate.
 * @param[out] result   Index of insertion point found by the function. (i.e.,
 *                      the index of the lower bound of @p key)
 *                      If the key is found, this is the index of the match.
 *                      If not found, this is the insertion point (the index of
 *                      the smallest key greater than @p key , or @c
 *                      node->key_count if @p key is the largest).
 *
 * @retval  1        @p key is found in the B+Tree.
 * @retval  0        @p key is not found in the B+Tree.
 */
static inline
_Bool bptr_node_key_search(struct bptr *self, struct bptr_node *node,
                           const void *key, bptr_node_ki_t *result)
{
   uint_fast32_t lo, md, hi;
   // Edge Case: empty (i.e., key_count == 0)
   int cmp_res = -1;

   for (lo = 0, hi = node->key_count, md = hi / 2;
        lo != hi; md = lo + (hi - lo) / 2)
    {
      cmp_res = self->compare(key, node->keys + md * self->key_size);
      if (cmp_res < 0)
         hi = md;
      else if (cmp_res > 0)
         lo = md + 1;
      else
         break;
    }

   *result = md;
   if (cmp_res == 0) return 1;
   else              return 0;
}


/**
 * @brief   Insert a key–value pair into a leaf node at a given index
 *
 * Inserts @p key and @p value into @p node at position @p idx , shifting
 * existing entries rightward to make room.  If @p node is already at maximum
 * capacity (@c node->key_count equals `node_md[1].up - 1` ), the insertion is
 * delegated to @c bptr_node_split , which splits the node and may cascade
 * upward.
 *
 * @param[in,out] self  bptr object.  @c record_cnt is incremented on success.
 * @param[in,out] node  target leaf node.  Its @c keys , @c vals , and
 *                      @c key_count are modified.  If the node is full, a
 *                      split may also update @c node->parent , @c node->next ,
 *                      and global tree state (@c root_idx , @c height ,
 *                      @c node_cnt ).
 * @param[in]     idx   insertion index (0-based), typically obtained from
 *                      @c _node_key_search .  Must be in the range
 *                      @c [0, node->key_count] .
 * @param[in]     key   pointer to the key to copy into @c node .
 * @param[in]     value pointer to the value to copy into @c node .
 *
 * @return  error code
 * @retval  0           success; the key–value pair was inserted (possibly
 *                      via a split).
 * @retval  non-zero    failure; @c bptr_errno is set.  This only occurs when
 *                      the node was full and @c bptr_node_split failed.  In
 *                      that case @p node is left unmodified ( @c key_count
 *                      is restored by the split's rollback).
 *
 * @warning  This function is designed for leaf nodes.  Calling it on an
 *           internal (branch) node with a full key count causes the split
 *           path to misbehave because the capacity check compares against
 *           @c node_md[1].up rather than @c node_md[0].up .
 * @warning  It is the caller's responsibility to ensure @p idx is valid
 *           (0 ≤ @p idx ≤ @c node->key_count ) and that @p key does not
 *           already exist in @p node .  Neither condition is checked
 *           here — violating them results in undefined behaviour.
 */
int bptr_node_insert
 (struct bptr *self, struct bptr_node *node, bptr_node_ki_t idx,
  const void *key, const void *value);
/**
 * @brief   Drop the root node and reset the tree to an empty state
 *
 * Frees the file space occupied by @p node (which must be the current root)
 * via @c _node_drop and resets all tree-level counters (@c root_idx ,
 * @c height , @c record_cnt , @c node_cnt ) to zero, leaving the tree in
 * its pristine, just-created state.
 *
 * @param[in,out] self  bptr object.  @c root_idx , @c height ,
 *                      @c record_cnt , and @c node_cnt are zeroed.
 * @param[in,out] node  root node to drop.  Its file space is vacated and
 *                      its cache entry is reclaimed.
 *
 * @return  error code
 * @retval  0     success; the tree is now empty.
 * @retval  !=0   failure from @c _node_drop ( @c bptr_errno is set by
 *                @c bptr_node_vacate ).  Tree state is NOT modified on
 *                failure — @c self 's counters remain unchanged.
 *
 * @warning  Use ONLY when @p node is the sole node in the tree (i.e., the
 *           root with no children).  Calling this on a root that still has
 *           children leaks those child nodes and leaves the tree in an
 *           inconsistent state.
 */
int bptr_node_root_drop(struct bptr *self, struct bptr_node *node);


static inline
int _bptr_node_md_set(struct bptr *self)
{
   size_t keys_end, alignment;

   /* t >= (rem_sz / kv_sz + 1) / 2 */
   uint_fast32_t rem_sz = self->node_size - BPTR_NODE_METADATA_BYTE;
   self->node_md[0].up =
      (rem_sz - BPTR_PTR_SIZE) / (self->key_size + BPTR_PTR_SIZE) + 1;
   if (self->node_md[0].up < 3) return BPTR_E_FN_INPUT;
   self->node_md[0].low = CEIL_DIV(self->node_md[0].up, 2) - 2;

   keys_end = offsetof(struct bptr_node, keys)
              + ((size_t)(self->node_md[0].up - 1) * self->key_size);
   alignment = self->is_lite ? _Alignof(BPTR_LITE_PTR_TYPE)
                             : _Alignof(BPTR_NORM_PTR_TYPE);
   self->node_md[0].vals_off = _bptr_util_bfsz_rdup(keys_end, alignment);
   /* should be B/(K + V) + 1; +1 is detained so that B/(K+V) can be used for
    * temporary storage.
    */
   self->node_md[1].up = rem_sz / (self->key_size + self->value_size);
   if (self->node_md[1].up < 1) return BPTR_E_FN_INPUT;
   self->node_md[1].low = CEIL_DIV(self->node_md[1].up, 2) - 1;
   self->node_md[1].up += 1;

   keys_end = offsetof(struct bptr_node, keys)
              + ((size_t)(self->node_md[1].up - 1) * self->key_size);
   self->node_md[1].vals_off =
      _bptr_util_bfsz_rdup(keys_end, _Alignof(max_align_t));

   return 0;
}
/*--------------------------- Public Functions END ---------------------------*/


/*------------------------------ Static Asserts ------------------------------*/
_Static_assert(offsetof(struct bptr_node, level) == 0,
               "level member has to be at the beginning to distinguish leaf "
               "and internal nodes");
/*---------------------------- Static Asserts END ----------------------------*/


#endif
