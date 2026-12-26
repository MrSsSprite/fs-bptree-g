#ifndef BPTR_UTILS_H
#define BPTR_UTILS_H

/*----------------------------- Public Includes ------------------------------*/
#include <stddef.h>
/*--------------------------- Public Includes END ----------------------------*/

/*------------------------------ Public Macros -------------------------------*/
#define CEIL_DIV(num, dno) (((num) + (dno) - 1) / (dno))

#define _set_errno_(has_set_e, e_code) do \
{ if (!(has_set_e)) { bptr_errno = e_code; has_set_e = 1; } } while (0)
#define _set_errno(err_code) _set_errno_(has_set_err, err_code)

#define _set_err_code_(has_set_e, e_code_var, e_code) do \
{ if (!(has_set_e)) { (e_code_var) = (e_code); (has_set_e) = 1; } } while (0)
#define _set_err_code(e_code) _set_err_code_(has_set_err, err_code, e_code)
/*---------------------------- Public Macros END -----------------------------*/


/*----------------------------- Public Functions -----------------------------*/
/**
 * @brief   Round up @p buffsz to fit @p alignment
 *
 * @param[in]  buffsz      the given size
 * @param[in]  alignment   alignment requirement. MUST be non-0 power of 2!
 * @return  properly aligned @p buffsz
 */
static inline
size_t _bptr_util_bfsz_rdup(size_t buffsz, size_t alignment)
{
   size_t mask = alignment - 1;
   return (buffsz + mask) & ~mask;
}
/*--------------------------- Public Functions END ---------------------------*/

#endif
