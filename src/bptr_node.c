/*----------------------------- Private Includes -----------------------------*/
#include "bptr_node.h"
#include "bptr_internal.h"
#include "bptr_io.h"
#include "bptr_cache.h"
#include "bptr_utils.h"
#include <string.h>
/*--------------------------- Private Includes END ---------------------------*/


/*------------------------------ Private Macro -------------------------------*/
#define iter_write(iter, src, size) do \
{ \
   memcpy((iter), (src), (size)); \
   (iter) = (char*)(iter) + (size); \
} while (0)

#define buf_tc_write(buf, val, type) do \
{ \
   type _val_tc = (val); \
   memcpy((buf), &_val_tc, sizeof(_val_tc)); \
} while (0)

#define iter_tc_write(iter, val, type) do \
{ \
   buf_tc_write((iter), (val), type); \
   (iter) = (char*)(iter) + sizeof(type); \
} while (0)


#define iter_read(iter, dst, size) do \
{ \
   memcpy((dst), (iter), (size)); \
   (iter) = (char*)(iter) + (size); \
} while (0)

#define buf_tc_read(buf, dst, type) do \
{ \
   type val; \
   memcpy(&val, (buf), sizeof(val)); \
   (dst) = val; \
} while (0)

#define iter_tc_read(iter, dst, type) do \
{ \
   buf_tc_read((iter), (dst), type); \
   (iter) += sizeof(type); \
} while (0)

#define _node_val_size(self, node) \
   ((node)->level == 0 ? (self)->value_size \
                       : ((self)->is_lite ? BPTR_LITE_PTR_BYTE \
                                          : BPTR_NORM_PTR_BYTE))
#define _node_val_arr_size(self, node) \
   ((node)->level == 0 \
    ? (self)->value_size * (node)->key_count \
    : ((self)->is_lite ? BPTR_LITE_PTR_BYTE : BPTR_NORM_PTR_BYTE) \
      * ((node)->key_count + 1))

#define _node_at_min(self, node) \
   (((node)->key_count - 1) == \
    ((node)->is_leaf ? \
      (self)->node_bound.leaf.low : (self)->node_bound.brch.low))
/*---------------------------- Private Macro END -----------------------------*/


/*---------------------- Private Function Declarations -----------------------*/
/**
 * @brief   Marshal node data from struct to self->fbuf
 *
 * @param[in,out] self  bptr obj.
 * @param[in]     node  node obj. to be serialized.
 *
 * @note    Serialization should be a more accurate name, but marshal is
 *          adopted as it's shorter.
 */
static inline
void bptr_node_marshal(struct bptr *self, struct bptr_node *node);
/**
 * @brief   Deserialize node data from self->fbuf to node struct.
 *
 * @param[in,out] self  bptr obj.
 * @param[out]    node  node obj. to hold the deserialized data
 *
 * @note       Deserialization should be a more accurate name, but unmarshal is
 *             adopted as it's shorter.
 */
static inline
void bptr_node_unmarshal(struct bptr *self, struct bptr_node *node);
/**
 * @brief   preallocate node-sized space in file
 *
 * This function reserves a free node-sized block in self->file and returns a
 * node index (not direct file offset) referring to that block.
 *
 * @param   self  bptr obj.
 * @return  the node index that's allocated.
 * @retval  0     failure; bptr_errno is set.
 *
 * @remark  the return value is node indx. This means the actual file offset is
 *          calculated thru. `ret * self->node_size`.
 */
static inline
bptr_node_t bptr_node_prealloc(struct bptr *self);
/**
 * @brief   Vacate the file space occupied by the node.
 *
 * This function releases the file space allocated for the node (identified by
 * @c node->node_idx ) and returns it back to internal free list.
 *
 * @param[in,out] self     bptr obj. Only @c fbuf and @c free_list fields will
 *                         be modified.
 * @param[in]     node_idx node to which the file space is allocated
 * @return  status_code
 * @retval  0           success
 * @retval  non-0       failed during io flush. Returns what
 *                      @c bptr_io_flush_node returns.
 */
static inline
int bptr_node_vacate(struct bptr *self, bptr_node_t node_idx);
/**
 * @brief   Insert a key into keys
 *
 * @param[in]     self  @c bptr object.
 * @param[in,out] node  node
 * @param[in]     key   value of key to be copied into @c node->keys
 * @param[in]     idx   index at which the key is inserted
 *
 * @warning It's caller's responsibility to check it's valid to insert into the
 *          node.
 *
 * @remark  This function does not increment @c node->key_count . Caller should
 *          perform such operation themselves, if needed.
 * @note    This function assumes correct @c node->key_count . It causes
 *          undefined behavior if such assumption is not fulfilled.
 */
static inline
void _node_key_insert(struct bptr *self, struct bptr_node *node,
                      const void *key, uint_fast32_t idx);
/**
 * @brief   Insert a val into vals
 *
 * @param[in]     self  @c bptr object.
 * @param[in,out] node  node
 * @param[in]     val   value of val to be copied into @c node .
 * @param[in]     idx   index at which the val is inserted
 *
 * @warning It's caller's responsibility to check it's valid to insert into the
 *          node.
 *
 * @remark  This function does not increment @c node->key_count . Caller should
 *          perform such operation themselves, if needed.
 * @note    This function assumes correct @c node->key_count . It causes
 *          undefined behavior if such assumption is not fulfilled.
 */
static inline
void _node_val_insert(struct bptr *self, struct bptr_node *node,
                      const void *val, uint_fast32_t idx);
/**
 * @brief   Erase a Key from @c node->keys
 *
 * @param[in]     self  @c bptr object.
 * @param[in,out] node  node
 * @param[in]     idx   index of the key to be erased
 *
 * @warning It's caller's responsibility to check it's valid to insert into the
 *          node.
 *
 * @remark  This function does not modify @c node->key_count . Caller should
 *          perform such operation themselves, if needed.
 * @note    This function assumes correct @c node->key_count . It causes
 *          undefined behavior if such assumption is not fulfilled.
 */
static inline
void _node_key_erase(struct bptr *self, struct bptr_node *node,
                     uint_fast32_t idx);
/**
 * @brief   Erase a val from @c node
 *
 * @param[in]     self  @c bptr object.
 * @param[in,out] node  node
 * @param[in]     idx   index of the val to be erased
 *
 * @warning It's caller's responsibility to check it's valid to erase from the
 *          node.
 *
 * @remark  This function does not modify @c node->key_count . Caller should
 *          perform such operation themselves, if needed.
 * @note    This function assumes correct @c node->key_count . It causes
 *          undefined behavior if such assumption is not fulfilled.
 */
static inline
void _node_val_erase(struct bptr *self, struct bptr_node *node,
                     uint_fast32_t idx);
/**
 * @brief   Promote a key-node(reference) pair into a parent node
 *
 * Inserts the promoted key and child pointer of @p prm_n into @p par_n .
 * If @p par_n is already full, a recursive split is triggered via
 * @c bptr_node_split .
 *
 * @param[in]     self  @c bptr object.
 * @param[in,out] par_n parent node to receive the promoted key and child.
 * @param[in]     prm_n node being promoted into @p par_n .
 * @param[in]     key   key to promote.
 *
 * @return  error code
 * @retval  0     success
 * @retval  200   parent node was full and split failed
 */
static inline
int _node_promote(struct bptr *self, struct bptr_node *par_n,
                  struct bptr_node *prm_n, const void *key);


/**
 * @brief   Free a node and Drop all changes
 *
 * @param[in,out] self  bptr obj.
 * @param[in.out] node  target node to be droped.
 *
 * @return  error code
 */
static inline
int _node_drop(struct bptr *self, struct bptr_node *node);


/**
 * @brief   Split a full B+tree node around a new key–value pair
 *
 * Splits @p node (which must be at maximum capacity) into two nodes by
 * distributing its existing keys and values along with the incoming
 * @p key / @p val .  A new sibling node is allocated, the leaf-level
 * doubly-linked list is stitched to place it immediately after the original
 * node, and the separator key together with the new child pointer are
 * inserted into the parent.  If the parent is already full the split
 * cascades upward via a recursive call.
 *
 * When @p node has no parent (i.e., it is the root) a fresh parent is
 * created and @c self->height is incremented; the original node becomes
 * the leftmost child.
 *
 * **Leaf-split specifics.**
 * The new node receives @c node_md[1].up / 2 keys (the higher half), while the
 * original node keeps the lower half.  After the data are moved, the first
 * key of the new node is used as the separator and is promoted into the
 * parent together with the new node's pointer.  @c self->record_cnt is
 * incremented to account for the newly inserted record.
 *
 * **Internal-node specifics.**
 * One key is promoted to the parent via @c _node_promote ; the keys and
 * child pointers are then distributed so that the original node keeps the
 * keys strictly left of the promotion point and the new node receives the
 * keys strictly right of it.  After distribution every child pointer owned
 * by the new node has its @c parent field rewritten to point to the new
 * node.
 *
 * @param[in,out] self  bptr object.  @c node_cnt is incremented for the
 *                      new sibling (and for a new parent, if one is
 *                      created).  For leaf splits @c record_cnt is also
 *                      incremented.  @c height and @c root_idx may be
 *                      updated when splitting the root.
 * @param[in,out] node  the full node to split.  Its @c key_count , keys,
 *                      vals, @c next , and (if it was the root) @c parent
 *                      are modified.
 * @param[in]     key   new key to insert during the split.
 * @param[in]     val   new value to insert during the split.  For internal
 *                      nodes this is a child pointer.
 *
 * @return  node index of the newly created sibling.
 * @retval  >0   success; the returned value is the index of the new
 *               sibling node. @c bptr_errno holds garbage value and should
 *               accordingly be ignored.
 * @retval  0    failure; @c bptr_errno is set and all side effects are
 *               rolled back — the new sibling (and any freshly created
 *               parent) are dropped, @c key_count is restored, and
 *               @c record_cnt / @c height / @c root_idx are reverted
 *               where applicable.
 *
 * @pre  @p node must be at maximum capacity (@c node->key_count equals
 *       the applicable @c node_md up bound minus one).  Calling this
 *       function on a non-full node sets @c bptr_errno to
 *       @c BPTR_E_FN_INPUT and returns 0.
 * @pre  @p key must not already exist in @p node ; a duplicate key causes
 *       the same early-exit behaviour.
 *
 * @note  The forward declaration carries @c BPTR_STATIC because
 *        @c _node_promote (defined earlier) may call this function
 *        recursively, creating a mutual recursion between the two.
 */
BPTR_STATIC
bptr_node_t bptr_node_split(struct bptr *self, struct bptr_node *node,
                            const void *key, const void *val);

/**
 * @brief   Synchronize an ancestor separator with a node's 0th key
 *
 * If @p node has no previous sibling, no separator is updated. Otherwise,
 * this function walks up the parent chain until the child index is nonzero,
 * copies the first key of @p node into the preceding separator of that
 * parent, and marks the parent dirty.
 *
 * @param[in,out] self  @c bptr object used to fetch and unload nodes.
 * @param[in]     node  node  whose first key is used as the separator.
 *
 * @return  status code
 * @retval  0                    success, including when no update is needed
 * @retval  BPTR_E_ITRNL_STATE   child index was not found
 * @retval  other                node fetch failed; returns @c bptr_errno set
 *                               by fetch function
 *
 * @note    The caller must provide a node with a valid and updated 0th key and
 *          parent chain when an update is needed.
 */
static inline
int _node_sync_separator(struct bptr *self, struct bptr_node *node);

/**
 * @brief   Find a child reference in a branch node
 *
 * Searches the @c node->key_count + 1 child references for @p val .
 *
 * @param[in]  self     @c bptr object.
 * @param[in]  node     branch node to search.
 * @param[in]  val      child node index to find.
 * @param[out] result   index of the matching reference, if found.
 *
 * @retval  1  reference found; @p result is set.
 * @retval  0  reference not found; @p result is unchanged.
 */
static inline
_Bool _brch_val_search(struct bptr *self, struct bptr_node *node,
                       bptr_node_t val, bptr_node_ki_t *result);
/*-------------------- Private Function Declarations END ---------------------*/


/*----------------------------- Public Functions -----------------------------*/
// node->{prev, next} are left uninitialized; the
// caller is responsible to write that
// if parent == 0, self->height is incremented
// checksum is also uninitialized
// self->node_cnt is NOT updated
struct bptr_node *bptr_node_new
 (struct bptr *self, bptr_node_t parent)
{
   _Bool has_set_err = 0;
   bptr_node_t file_slot;
   struct bptr_node *node, *parent_n;

   file_slot = bptr_node_prealloc(self);
   if (file_slot == 0) goto PREALLOC_ERR;

   node = bptr_cache_alloc(self, file_slot);
   if (node == NULL) goto CACHE_ALLOC_ERR;

   if (parent)
    {
      parent_n = bptr_node_fetch(self, parent);
      if (parent_n == NULL) goto PARENT_LOAD_ERR;
      node->level = parent_n->level - 1;
      bptr_node_unload(self, parent_n);
    }
   else
      // if parent == 0, root split
      node->level = self->height++;

   node->flags = BPTR_NODE_FLAG_VALID;
   node->is_dirty = 1;
   node->key_count = 0;
   node->parent = parent;

   return node;

   /*-------------------------- Error Handling Zone --------------------------*/
   int err_code;

PARENT_LOAD_ERR:  _set_err_code(bptr_errno);
bptr_cache_reclaim(self, node);
CACHE_ALLOC_ERR:  _set_err_code(bptr_errno);
                  if (bptr_node_vacate(self, file_slot))
                     perror("`bptr_node_new' error zone: `bptr_node_vacate': flush failure");
PREALLOC_ERR:  _set_err_code(bptr_errno);

               bptr_errno = err_code;
   return NULL;
}


void bptr_node_unload(struct bptr *self, struct bptr_node *node)
{ bptr_cache_release(self, node); }


int bptr_node_load
 (struct bptr *self, bptr_node_t node_idx, struct bptr_node *node)
{
   _Bool has_set_err = 0;

   if (node == NULL)
      goto INVALID_NODE;

   // Read into fbuf
   if (bptr_io_fread_node(self, node_idx))
      goto FREAD_NODE_ERR;

   bptr_node_unmarshal(self, node);
   node->node_idx = node_idx;

   return 0;

   /*-------------------------- Error Handling Area --------------------------*/
   int err_code;

FREAD_NODE_ERR:   _set_err_code(BPTR_E_FACCESS);
INVALID_NODE:     _set_err_code(BPTR_E_FN_INPUT);
   return err_code;
}


int bptr_node_flush(struct bptr *self, struct bptr_node *node)
{
   _Bool has_set_err = 0;
   int fn_err;

   bptr_node_marshal(self, node);
   fn_err = bptr_io_flush_node(self, node->node_idx);
   if (fn_err) goto FLUSH_ERR;
   node->is_dirty = 0;

   return 0;

   /*-------------------------- Error Handling Area --------------------------*/
   int err_code;

FLUSH_ERR:  _set_err_code(fn_err);
   return err_code;
}


int bptr_node_insert
 (struct bptr *self, struct bptr_node *node, bptr_node_ki_t idx,
  const void *key, const void *value)
{
   // node full
   if (node->key_count + 1 == self->node_md[1].up)
    {
      if (bptr_node_split(self, node, key, value) == 0)
         return bptr_errno;   // split should set bptr_errno
      return 0;
    }

   _node_key_insert(self, node, key, idx);
   _node_val_insert(self, node, value, idx);
   node->key_count++;
   node->is_dirty = 1;
   self->record_cnt++;
   return 0;
}


int bptr_node_erase(struct bptr *self, struct bptr_node *node,
                    bptr_node_ki_t key_idx)
{
   int err_code; _Bool has_set_err = 0;

   // check underflow
   if (_node_at_min(self, node) && node->parent != 0)
      /* TODO: try redistro else merge */;

   if (node->is_leaf)
    {
      _node_key_erase(self, node, key_idx);
      _node_val_erase(self, node, key_idx);
      // modify the 0th key of a leaf
      if (key_idx == 0 && (err_code = _node_sync_separator(self, node)))
         goto SYNC_SEP_ERR;
      self->record_cnt--;
    }
   else
    {
      _node_key_erase(self, node, key_idx);
      _node_val_erase(self, node, key_idx + 1);
    }
   node->is_dirty = 1;
   node->key_count--;

   return 0;
   /*-------------------------- Error Handling Zone --------------------------*/
SYNC_SEP_ERR:  has_set_err = 1;
   return err_code;
}


int bptr_node_root_drop(struct bptr *self, struct bptr_node *node)
{
   int err_code = _node_drop(self, node);
   if (err_code) return err_code;
   self->root_idx = 0;
   self->height = self->record_cnt = self->node_cnt = 0;
   return 0;
}
/*--------------------------- Public Functions END ---------------------------*/



/*---------------------------- Private Functions -----------------------------*/
static inline
void bptr_node_marshal(struct bptr *self, struct bptr_node *node)
{
   void *buf_it = self->fbuf;

   iter_write(buf_it, &node->flags, 2);
   iter_write(buf_it, &node->level, 2);
   iter_write(buf_it, &node->key_count, 4);
   iter_write(buf_it, &node->checksum, 4);
#define _WRITE_FIELDS(type) do { \
      iter_tc_write(buf_it, node->parent, type); \
      iter_tc_write(buf_it, node->next, type); \
} while (0)
   if (self->is_lite)   _WRITE_FIELDS(BPTR_LITE_PTR_TYPE);
   else                 _WRITE_FIELDS(BPTR_NORM_PTR_TYPE);
#undef _WRITE_FIELDS
   buf_it = (char*)self->fbuf + BPTR_NODE_METADATA_BYTE;

   iter_write(buf_it, node->keys,
             self->key_size * node->key_count);
   iter_write(buf_it, bptr_node_vals(self, node), _node_val_arr_size(self, node));
}


static inline
void bptr_node_unmarshal(struct bptr *self, struct bptr_node *node)
{
   void *buf_it = self->fbuf;

   iter_read(buf_it, &node->flags, 2);
   iter_read(buf_it, &node->level, 2);
   iter_read(buf_it, &node->key_count, 4);
   iter_read(buf_it, &node->checksum, 4);
#define _READ_FIELDS(type) do { \
      iter_tc_read(buf_it, node->parent, type); \
      iter_tc_read(buf_it, node->next, type); \
} while (0)
   if (self->is_lite)   _READ_FIELDS(uint32_t);
   else                 _READ_FIELDS(uint64_t);
#undef _READ_FIELDS
   buf_it = (char*)self->fbuf + BPTR_NODE_METADATA_BYTE;

   node->is_dirty = 0;
   iter_read(buf_it, node->keys,
            self->key_size * node->key_count);
   iter_read(buf_it, bptr_node_vals(self, node), _node_val_arr_size(self, node));
}

BPTR_STATIC
bptr_node_t bptr_node_prealloc (struct bptr *self)
{
   bptr_node_t ret;

   if (self->free_list.cnt)
    {
      ret = self->free_list.head;
      if (bptr_io_fread_node(self, self->free_list.head))
       { bptr_errno = -1; return 0; }
      if (self->is_lite)
         buf_tc_read((char*)self->fbuf + 2, self->free_list.head,
                     BPTR_LITE_PTR_TYPE);
      else
         buf_tc_read((char*)self->fbuf + 2, self->free_list.head,
                     BPTR_NORM_PTR_TYPE);
      self->free_list.cnt--;
    }
   else
    {
      static const char dummy = 0;
      bptr_off_t offset;

      if (fseek64(self->file, 0, SEEK_END))
       { bptr_errno = -1; return 0; }
      offset = ftell64(self->file);
      if (offset == -1)
       { bptr_errno = -1; return 0; }
      if (fseek64(self->file, self->node_size - 1, SEEK_CUR))
       { bptr_errno = -1; return 0; }
      if (fwrite(&dummy, 1, 1, self->file) != 1)
       { bptr_errno = -1; return 0; }
      if (fflush(self->file))
       { bptr_errno = -1; return 0; }
      ret = offset / self->node_size;
    }
   return ret;
}


static inline
int bptr_node_vacate(struct bptr *self, bptr_node_t node_idx)
#define _WRITE_FL_HEAD(T) do \
{ \
      T head = self->free_list.head; \
      memcpy(buf_it, &head, sizeof(head)); \
} while (0)
{
   uint16_t flags = 0;
   void *buf_it = self->fbuf;
   int fn_err;

   iter_write(buf_it, &flags, 2);

   if (self->is_lite)
      _WRITE_FL_HEAD(BPTR_LITE_PTR_TYPE);
   else
      _WRITE_FL_HEAD(BPTR_NORM_PTR_TYPE);
#undef _WRITE_FL_HEAD

   fn_err = bptr_io_flush_node(self, node_idx);
   if (fn_err) return fn_err;

   self->free_list.head = node_idx;
   self->free_list.cnt++;
   return 0;
}


static inline
void _node_key_insert(struct bptr *self, struct bptr_node *node,
                      const void *key, uint_fast32_t idx)
{
   uint_fast32_t idx_plus1 = idx + 1,
                 /* up is max_SIZE + 1; max_INDEX is max_SIZE - 1 */
                 ed = self->node_md[node->level == 0].up - 1;
   char *tar_p = (char*)node->keys + idx * self->key_size;

   // insert idx is not last element
   if (idx_plus1 != ed)
      // reserve slot
      memmove(tar_p + self->key_size, tar_p,
              (node->key_count - idx) * self->key_size);
   // copy into slot
   memcpy(tar_p, key, self->key_size);
}


static inline
void _node_val_insert(struct bptr *self, struct bptr_node *node,
                      const void *val, uint_fast32_t idx)
{
   uint_fast32_t idx_plus1 = idx + 1,
                 /* up is max_SIZE + 1; max_INDEX is max_SIZE - 1
                  * leaf: val_cnt == key_cnt; branch: val_cnt == key_cnt + 1 */
                 ed = self->node_md[node->level == 0].up - (node->level == 0);
   uint_fast16_t val_sz = _node_val_size(self, node);
   char *tar_p = bptr_node_vals(self, node) + idx * val_sz;

   // insert idx is not last element
   if (idx_plus1 != ed)
      // reserve slot
      memmove(tar_p + val_sz, tar_p,
              (_node_val_cnt(node) - idx) * val_sz);
   // copy into slot
   memcpy(tar_p, val, val_sz);
}


static inline
void _node_child_insert(struct bptr *self, struct bptr_node *parent_n,
                        bptr_node_t child_ptr, uint_fast32_t idx)
{
   if (self->is_lite)
    {
      BPTR_LITE_PTR_TYPE n_idx = child_ptr;
      _node_val_insert(self, parent_n, &n_idx, idx);
    }
   else
    {
      BPTR_NORM_PTR_TYPE n_idx = child_ptr;
      _node_val_insert(self, parent_n, &n_idx, idx);
    }
}



static inline
void _node_key_erase(struct bptr *self, struct bptr_node *node,
                     uint_fast32_t idx)
{
   uint_fast32_t idx_plus1 = idx + 1;

   memmove(node->keys + idx * self->key_size,
           node->keys + idx_plus1 * self->key_size,
           (node->key_count - idx_plus1) * self->key_size);
}


static inline
void _node_val_erase(struct bptr *self, struct bptr_node *node,
                     uint_fast32_t idx)
{
   uint_fast32_t idx_plus1 = idx + 1,
                 val_cnt = _node_val_cnt(node),
                 val_size = _node_val_size(self, node);

   memmove(bptr_node_vals(self, node) + idx * val_size,
           bptr_node_vals(self, node) + idx_plus1 * val_size,
           (val_cnt - idx_plus1) * val_size);
}


static inline
int _node_split_update_children(struct bptr *self, struct bptr_node *new_n,
                                bptr_node_ki_t *new_i)
{
   for (*new_i = 0; *new_i <= new_n->key_count; ++*new_i)
    {
      struct bptr_node *child_n =
         bptr_node_fetch(self, _node_brch_vals_get(self, new_n, *new_i));
      if (child_n == NULL) return 1;
      child_n->parent = new_n->node_idx;
      child_n->is_dirty = 1;
      bptr_node_unload(self, child_n);
    }

   return 0;
}


BPTR_STATIC
bptr_node_t bptr_node_split(struct bptr *self, struct bptr_node *node,
                            const void *key, const void *val)
{
   _Bool has_set_err = 0;
   // TODO: replace error codes magic # with manifest constant
   struct bptr_node *new_n, *parent_n;
   _Bool has_new_parent;
   const uint_fast32_t max_sz = self->node_md[node->level == 0].up - 1;
   bptr_node_ki_t new_elem_idx, new_i;
   bptr_node_t ret;

   // Check full; error if not already full
   if (node->key_count != max_sz) goto PRE_WORK_ERR;

   /*{--------------- Pre-Work: Find low bound of new element ----------------*/
   // newly inserted element should not match with another existing element
   if (bptr_node_key_search(self, node, key, &new_elem_idx))
      goto PRE_WORK_ERR;
   /*}--------------- Pre-Work: Find low bound of new element ----------------*/

   /*{--------------------- Pre-Work: Load Parent Node -----------------------*/
   if (node->parent == 0)
    {
      parent_n = bptr_node_new(self, 0);
      if (parent_n == NULL) goto PAR_N_LOAD_ERR;

      has_new_parent = 1;
      // node was root as it has no parent
      parent_n->next = 0;
      // add orig. node into child list of parent_n in advance
      _node_child_insert(self, parent_n, node->node_idx, 0);
      node->parent = parent_n->node_idx;
      self->root_idx = parent_n->node_idx;
      self->node_cnt++;
    }
   else
    {
      has_new_parent = 0;
      parent_n = bptr_node_fetch(self, node->parent);
      if (parent_n == NULL) goto PAR_N_LOAD_ERR;
    }
   /*}--------------------- Pre-Work: Load Parent Node -----------------------*/

   /*{-------------------- Pre-work: Init new empty node ---------------------*/
   new_n = bptr_node_new(self, node->parent);
   if (new_n == NULL) goto NEW_N_MALLOC_ERR;
   /*}-------------------- Pre-work: Init new empty node ---------------------*/

   /*{--------------------- Pre-Work: Update prev, next ----------------------*/
   new_n->next = node->next;
   new_n->is_dirty = 1;
   node->next = new_n->node_idx;
   node->is_dirty = 1;
   /*}--------------------- Pre-Work: Update prev, next ----------------------*/

   /*{------------------------ Main-Work: Split node -------------------------*/
   if (node->level == 0)
    {
      // new node gets up_bound / 2 keys; orig node retains other
      new_n->key_count = self->node_md[1].up / 2;
      // total # of elem == up because one new elem is adding in
      node->key_count = self->node_md[1].up - new_n->key_count;
      self->record_cnt++;

      // move elems to new node
      // because is_leaf, symmetric structure on keys & vals
      if (new_elem_idx < node->key_count)
       {
         // src_st = orig_n->key_cnt - 1
         memcpy(new_n->keys,
                (char*)node->keys + self->key_size * (node->key_count - 1),
                (size_t)self->key_size * new_n->key_count);
         memcpy(bptr_leaf_vali(self, new_n, 0),
                bptr_leaf_vali(self, node, node->key_count - 1),
                (size_t)self->value_size * new_n->key_count);

         node->key_count--;
         _node_key_insert(self, node, key, new_elem_idx);
         _node_val_insert(self, node, val, new_elem_idx);
         node->key_count++;
       }
      else  // new elem in right part
       {
         uint_fast32_t cnt = new_elem_idx - node->key_count;
         // before new elem
         memcpy(new_n->keys,
                (char*)node->keys + self->key_size * node->key_count,
                (size_t)self->key_size * cnt);
         memcpy(bptr_leaf_vali(self, new_n, 0),
                bptr_leaf_vali(self, node, node->key_count),
                (size_t)self->value_size * cnt);
         // new elem
         memcpy((char*)new_n->keys + self->key_size * cnt,
                key, self->key_size);
         memcpy(bptr_leaf_vali(self, new_n, cnt),
                val, self->value_size);
         cnt++;
         // after new elem
         memcpy((char*)new_n->keys + self->key_size * cnt,
                (char*)node->keys + self->key_size * new_elem_idx,
                (size_t)self->key_size * (max_sz - new_elem_idx));
         memcpy(bptr_leaf_vali(self, new_n, cnt),
                bptr_leaf_vali(self, node, new_elem_idx),
                (size_t)self->value_size * (max_sz - new_elem_idx));
       }

      // Update parent
      if (parent_n->key_count == self->node_md[0].up - 1)
       { // Split parent if it's already full
         if (self->is_lite)
          {
            BPTR_LITE_PTR_TYPE n_idx = new_n->node_idx;
            if (bptr_node_split(self, parent_n, new_n->keys, &n_idx) == 0)
             {
               if (new_elem_idx < node->key_count) goto LEAF_PAR_SP_ERR_MOD;
               else                                goto LEAF_PAR_SP_ERR;
             }
          }
         else
          {
            BPTR_NORM_PTR_TYPE n_idx = new_n->node_idx;
            if (bptr_node_split(self, parent_n, new_n->keys, &n_idx) == 0)
             {
               if (new_elem_idx < node->key_count) goto LEAF_PAR_SP_ERR_MOD;
               else                                goto LEAF_PAR_SP_ERR;
             }
          }
       }
      else
       {
         bptr_node_ki_t idx;
         bptr_node_key_search(self, parent_n, new_n->keys, &idx);
         _node_key_insert(self, parent_n, new_n->keys, idx);
         _node_child_insert(self, parent_n, new_n->node_idx, idx + 1);
         parent_n->key_count++;
         parent_n->is_dirty = 1;
       }
    }
   else  // internal node
    {
      node->key_count = self->node_md[0].up / 2;
      new_n->key_count = self->node_md[0].up - node->key_count - 1;

      if (new_elem_idx < node->key_count)
       {
         memcpy(new_n->keys,
                (char*)node->keys + self->key_size * node->key_count,
                (size_t)self->key_size * new_n->key_count);
         // cp (up - new_val_cnt), nvc
         // nvc = new_key_cnt + 1 = (up - old_key_cnt - 1) + 1 = up - okc
         // => okc = up - nvc
         // cp okc, nvc
         memcpy(bptr_brch_vals(self, new_n, void),
                bptr_brch_vals(self, node, char)
                   + BPTR_PTR_SIZE * node->key_count,
                (size_t)BPTR_PTR_SIZE * (new_n->key_count + 1));

         // update parent member of children that are reassigned to new_n
         if (_node_split_update_children(self, new_n, &new_i))
            goto CHILD_N_UPDATE_ERR;

         if (_node_promote(self, parent_n, new_n,
               (char*)node->keys + self->key_size * (node->key_count - 1)))
            goto BRCH_PAR_SP_ERR;

         node->key_count--;
         _node_key_insert(self, node, key, new_elem_idx);
         _node_val_insert(self, node, val, new_elem_idx + 1);
         node->key_count++;
       }
      else if (new_elem_idx > node->key_count)
       {
         char *kdst = new_n->keys, *vdst = bptr_brch_vals(self, new_n, char);
         size_t cnt, cnt_b, offset, offset_b;

         // Before new elem
         offset = node->key_count + 1;
         cnt = new_elem_idx - offset;
         offset_b = offset * self->key_size;
         cnt_b = cnt * self->key_size;
         memcpy(kdst, (char*)node->keys + offset_b, cnt_b);
         kdst += cnt_b;
         // offset unchanged as keys has prm as buffer
         offset_b = offset * BPTR_PTR_SIZE;
         // cnt_val = (nei + 1) - (okc + 1) = cnt_key + 1
         cnt_b = ++cnt * BPTR_PTR_SIZE;
         memcpy(vdst, bptr_brch_vals(self, node, char) + offset_b, cnt_b);
         vdst += cnt_b;

         // New elem
         memcpy(kdst, key, self->key_size);
         kdst += self->key_size;
         memcpy(vdst, val, BPTR_PTR_SIZE);
         vdst += BPTR_PTR_SIZE;

         // After new elem
         offset = new_elem_idx;
         cnt = max_sz - offset;
         offset_b = offset * self->key_size;
         cnt_b = cnt * self->key_size;
         memcpy(kdst, (char*)node->keys + offset_b, cnt_b);
         // nei_v = nei_k + 1
         offset = new_elem_idx + 1;
         // cnt_v = mx_v - offset = (mx_k + 1) - (nei_k + 1) = mx - nei
         cnt = max_sz - new_elem_idx;
         offset_b = offset * BPTR_PTR_SIZE;
         cnt_b = cnt * BPTR_PTR_SIZE;
         memcpy(vdst, bptr_brch_vals(self, node, char) + offset_b, cnt_b);

         // update parent member of children that are reassigned to new_n
         if (_node_split_update_children(self, new_n, &new_i))
            goto CHILD_N_UPDATE_ERR;

         if (_node_promote(self, parent_n, new_n,
               (char*)node->keys + self->key_size * node->key_count))
            goto BRCH_PAR_SP_ERR;
       }
      else
       { // new_elem_idx == okc
         memcpy(new_n->keys,
                (char*)node->keys + new_elem_idx * self->key_size,
                (size_t)self->key_size * new_n->key_count);

         memcpy(bptr_brch_vals(self, new_n, void), val, BPTR_PTR_SIZE);
         // nei_v = nei_k + 1
         memcpy(bptr_brch_vals(self, new_n, char) + BPTR_PTR_SIZE,
                bptr_brch_vals(self, node, char)
                   + (new_elem_idx + 1) * BPTR_PTR_SIZE,
                (size_t)BPTR_PTR_SIZE * new_n->key_count);
         // update parent member of children that are reassigned to new_n
         if (_node_split_update_children(self, new_n, &new_i))
            goto CHILD_N_UPDATE_ERR;

         if (_node_promote(self, parent_n, new_n, key))
            goto BRCH_PAR_SP_ERR;
       }
    }
   /*}------------------------ Main-Work: Split node -------------------------*/

   bptr_node_unload(self, parent_n);
   ret = new_n->node_idx;
   bptr_node_unload(self, new_n);
   self->node_cnt++;
   return ret;

/*--------------------------- Error Handling Zone ----------------------------*/
LEAF_PAR_SP_ERR_MOD: ///< Node modified before split
   _node_key_erase(self, node, new_elem_idx);
   _node_val_erase(self, node, new_elem_idx);
   memcpy(node->keys + (node->key_count - 1) * self->key_size,
          new_n->keys, self->key_size);
   memcpy(bptr_leaf_vali(self, node, node->key_count - 1),
          bptr_leaf_vali(self, new_n, 0), self->value_size);
   goto LEAF_PAR_SP_ERR;

// restore back to the state before fn call on error
// Only enters from brch node case
BRCH_PAR_SP_ERR:     has_set_err = 1;
CHILD_N_UPDATE_ERR:  has_set_err = 1;
   int _tmp_errno = bptr_errno;
   // children point back to old node
   while (new_i--)
    {
      struct bptr_node *child_n =
         bptr_node_fetch(self, _node_brch_vals_get(self, new_n, new_i));
      if (child_n == NULL) exit(bptr_errno); // fatal error
      child_n->parent = node->node_idx;
      child_n->is_dirty = 1;
      bptr_node_unload(self, child_n);
    }
   bptr_errno = _tmp_errno;

LEAF_PAR_SP_ERR:       has_set_err = 1;
   if (node->level == 0) self->record_cnt--;
   node->key_count = max_sz;
   node->next = new_n->next;
   _node_drop(self, new_n);
NEW_N_MALLOC_ERR:    has_set_err = 1;
   if (has_new_parent)
    {
      _node_drop(self, parent_n);
      self->height--;
      self->node_cnt--;
      node->parent = 0;
      self->root_idx = node->node_idx;
    }
   else
      bptr_node_unload(self, parent_n);
PAR_N_LOAD_ERR:   has_set_err = 1;
PRE_WORK_ERR:     _set_errno(BPTR_E_FN_INPUT);
   return 0;
}


static inline
int _node_promote(struct bptr *self, struct bptr_node *par_n,
                  struct bptr_node *prm_n, const void *key)
{
   if (par_n->key_count == self->node_md[0].up - 1)
    {
#define _node_prm_split_par(type) do \
{ \
   type n_idx = prm_n->node_idx; \
   if (bptr_node_split(self, par_n, key, &n_idx) == 0) return bptr_errno; \
} while (0)

      if (self->is_lite)
         _node_prm_split_par(BPTR_LITE_PTR_TYPE);
      else
         _node_prm_split_par(BPTR_NORM_PTR_TYPE);

#undef _node_prm_split_par
    }
   else
    {
      // find insertion point
      bptr_node_ki_t idx;
      bptr_node_key_search(self, par_n, key, &idx);
      _node_key_insert(self, par_n, key, idx);
      _node_child_insert(self, par_n, prm_n->node_idx, idx + 1);
      par_n->key_count++;
      par_n->is_dirty = 1;
    }
   return 0;
}


static inline
int _node_drop(struct bptr *self, struct bptr_node *node)
{
   int err_code = bptr_node_vacate(self, node->node_idx);
   bptr_cache_reclaim(self, node);
   return err_code;
}


static inline
_Bool _brch_val_search(struct bptr *self, struct bptr_node *node,
                       bptr_node_t val, bptr_node_ki_t *result)
{
   for (uint_fast32_t i = 0; i <= node->key_count; i++)
      if (_node_brch_vals_get(self, node, i) == val)
       { *result = i; return 1; }
   return 0;
}


static inline
int _node_sync_separator(struct bptr *self, struct bptr_node *node)
{
   int err_code; _Bool has_set_err = 0;
   struct bptr_node *it_n, *par_n;

   // if root is leaf, it's the only node and node->prev must be 0
   if (node->prev == 0) return 0;

   it_n = bptr_node_fetch(self, node->node_idx);
   if (it_n == NULL) goto PIN_NODE_ERR;

   // The following loop never fetches root's parent (UB) even if there is no
   // explicit guard as it should logically terminate at latest when reaching
   // the root since the only exception (leftmost leaf) is handled above
   // (early return).
   while (1)
    {
      bptr_node_ki_t idx;

      par_n = bptr_node_fetch(self, it_n->parent);
      if (par_n == NULL) goto PAR_N_FETCH_ERR;

      if (_brch_val_search(self, par_n, it_n->node_idx, &idx) == 0)
         goto IDX_NOT_FOUND_ERR;
      if (idx != 0)
       {
         memcpy(par_n->keys + (idx - 1) * self->key_size,
                node->keys, self->key_size);
         par_n->is_dirty = 1;
         bptr_node_unload(self, par_n);
         bptr_node_unload(self, it_n);
         break;
       }

      bptr_node_unload(self, it_n);
      it_n = par_n;
    }

   return 0;
   /*-------------------------- Error Handling Zone --------------------------*/

if (0) {
IDX_NOT_FOUND_ERR:_set_err_code(BPTR_E_ITRNL_STATE);
   bptr_node_unload(self, par_n);
PAR_N_FETCH_ERR:  _set_err_code(bptr_errno);
   bptr_node_unload(self, it_n);
 }
PIN_NODE_ERR:     _set_err_code(bptr_errno);
   return err_code;
}


// This function must be called on an underflowed node
// This function only accepts branch node. Nevertheless, whether node is not
// leaf is not checked as it's considered caller's responsibility.
static inline
int _brch_try_redistribute(struct bptr *self, struct bptr_node *node)
{
   int err_code; _Bool has_set_err = 0;
   struct bptr_node *sib_n, *par_n;
   uint_fast8_t ptr_sz = BPTR_PTR_SIZE;
   bptr_node_ki_t par_v_nodei; ///< index # of node in par_n->vals
   const bptr_node_ki_t kc_threshold = (self->node_bound.brch.low + 1) * 2;

   par_n = bptr_node_fetch(self, node->parent);
   if (par_n == NULL) goto PAR_N_FETCH_ERR;
   if (_brch_val_search(self, par_n, node->node_idx, &par_v_nodei) == 0)
      goto NODE_NF_IN_PAR_ERR;

   if (par_v_nodei != 0)
    {
      bptr_node_ki_t nkc,        ///< New keys Count of node
                     par_sepki,  ///< index of separator key in par_n
                     kc_sum, it_st, i, i_ed;

      // fetch sib_n and ensure it's possible to redistribute
      sib_n = bptr_node_fetch(self, node->prev);
      if (sib_n == NULL) goto SIB_FETCH_ERR;
      kc_sum = node->key_count + sib_n->key_count;
      if (kc_sum < kc_threshold) goto PREV_SIZE_FAILURE;

      nkc = kc_sum / 2;
      it_st = nkc - node->key_count;
      sib_n->key_count = kc_sum - nkc;
      par_sepki = par_v_nodei - 1;

      // point children to node as new parent
      for (i = sib_n->key_count + 1, i_ed = i + it_st; i < i_ed; i++)
       {
         struct bptr_node *child_n =
            bptr_node_fetch(self, _node_brch_vals_get(self, sib_n, i));
         if (child_n == NULL) goto PREV_CHILD_FETCH_ERR;
         child_n->parent = node->node_idx;
         child_n->is_dirty = 1;
         bptr_node_unload(self, child_n);
       }
      // reserve space for insert
      memmove(node->keys + it_st * self->key_size, node->keys,
              node->key_count * self->key_size);
      memmove(node->vals + it_st * ptr_sz, node->vals,
              (node->key_count + 1) * ptr_sz);
      node->key_count = nkc;
      // take vals from sib_n; do NOT reorder as it_st changes in next statement
      memcpy(node->vals,
             sib_n->vals + (sib_n->key_count + 1) * ptr_sz,
             it_st * ptr_sz);
      // take parent separator key
      memcpy(node->keys + --it_st * self->key_size,
             par_n->keys + par_sepki * self->key_size,
             self->key_size);
      // take keys from sib_n
      memcpy(node->keys, sib_n->keys + (sib_n->key_count + 1) * self->key_size,
             it_st * self->key_size);
      // get parent separator key from sib_n
      memcpy(par_n->keys + par_sepki * self->key_size,
             sib_n->keys + sib_n->key_count * self->key_size, self->key_size);

      node->is_dirty = sib_n->is_dirty = par_n->is_dirty = 1;
      bptr_node_unload(self, sib_n);
      goto SUCCESS_ZONE;
      /*---------------------------- Failure Zone ----------------------------*/
PREV_CHILD_FETCH_ERR:   _set_err_code(bptr_errno);
      while (--i > sib_n->key_count)
       {
         struct bptr_node *child_n =
            bptr_node_fetch(self, _node_brch_vals_get(self, sib_n, i));
         if (child_n == NULL) { err_code = BPTR_E_FATAL; continue; }
         child_n->parent = sib_n->node_idx;
         child_n->is_dirty = 1;
         bptr_node_unload(self, child_n);
       }
      sib_n->key_count += it_st;
      goto CHILD_FETCH_ERR;
PREV_SIZE_FAILURE:
      bptr_node_unload(self, sib_n);
    }

   if (par_v_nodei < par_n->key_count)  // has right sibling
    {
      // index of separator key == par_v_nodei for right redistribution
      bptr_node_ki_t sib_nkc, ///< New keys Count of sib_n
                     bor_sz,  ///< # of kvs borrowed from sib_n
                     kc_sum, i;

      // fetch sib_n and ensure it's possible to redistribute
      sib_n = bptr_node_fetch(self, node->next);
      if (sib_n == NULL) goto SIB_FETCH_ERR;
      kc_sum = node->key_count + sib_n->key_count;
      if (kc_sum < kc_threshold) goto NEXT_SIZE_FAILURE;

      sib_nkc = kc_sum / 2;
      bor_sz = sib_n->key_count - sib_nkc;

      // borrow vals from sib_n
      // point children to node as new parent
      for (i = 0; i < bor_sz; i++)
       {
         struct bptr_node *child_n =
            bptr_node_fetch(self, _node_brch_vals_get(self, sib_n, i));
         if (child_n == NULL) goto NEXT_CHILD_FETCH_ERR;
         child_n->parent = node->node_idx;
         child_n->is_dirty = 1;
         bptr_node_unload(self, child_n);
       }
      memcpy(node->vals + (node->key_count + 1) * ptr_sz,
             sib_n->vals, bor_sz * ptr_sz);
      // take separator key from par_n
      memcpy(node->keys + node->key_count++ * self->key_size,
             par_n->keys + par_v_nodei * self->key_size,
             self->key_size);
      // borrow keys from sib_n
      memcpy(node->keys + node->key_count * self->key_size,
             sib_n->keys, (bor_sz - 1) * self->key_size);
      // rotate key to parent
      memcpy(par_n->keys + par_v_nodei * self->key_size,
             sib_n->keys + (bor_sz - 1) * self->key_size,
             self->key_size);
      // fill front of sib_n->{key,val}s
      memmove(sib_n->keys, sib_n->keys + bor_sz * self->key_size,
              sib_nkc * self->key_size);
      memmove(sib_n->vals, sib_n->vals + bor_sz * ptr_sz,
              (sib_nkc + 1) * ptr_sz);
      // update stats
      node->key_count = kc_sum - sib_nkc;
      sib_n->key_count = sib_nkc;

      node->is_dirty = sib_n->is_dirty = par_n->is_dirty = 1;
      bptr_node_unload(self, sib_n);
      goto SUCCESS_ZONE;
      /*---------------------------- Failure Zone ----------------------------*/
NEXT_CHILD_FETCH_ERR:   _set_err_code(bptr_errno);
      while (i-- > 0)
       {
         struct bptr_node *child_n =
            bptr_node_fetch(self, _node_brch_vals_get(self, sib_n, i));
         if (child_n == NULL) { err_code = BPTR_E_FATAL; continue; }
         child_n->parent = sib_n->node_idx;
         child_n->is_dirty = 1;
         bptr_node_unload(self, child_n);
       }
      goto CHILD_FETCH_ERR;
NEXT_SIZE_FAILURE:
      bptr_node_unload(self, sib_n);
    }

   bptr_node_unload(self, par_n);
   return BPTR_E_DECLINED;
   /*----------------------------- Success Zone ------------------------------*/
SUCCESS_ZONE:
   bptr_node_unload(self, par_n);
   return 0;
   /*-------------------------- Error Handling Zone --------------------------*/
CHILD_FETCH_ERR:
   bptr_node_unload(self, sib_n);
SIB_FETCH_ERR:       _set_err_code(bptr_errno);
NODE_NF_IN_PAR_ERR:  _set_err_code(BPTR_E_ITRNL_STATE);
   bptr_node_unload(self, par_n);
PAR_N_FETCH_ERR:     _set_err_code(bptr_errno);

   return err_code;
}
/*-------------------------- Private Functions END ---------------------------*/


/*------------------------------ Static Asserts ------------------------------*/
_Static_assert(_Alignof(struct bptr_node) <= _Alignof(max_align_t),
               "_Alignof(struct bptr_node) > _Alignof(max_align_t); malloc only"
               " guarantees `max_align_t` alignment");
/*---------------------------- Static Asserts END ----------------------------*/
