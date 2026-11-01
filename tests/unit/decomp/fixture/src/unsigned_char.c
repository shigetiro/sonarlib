/* Built with -char unsigned; VERSION is defined, undefined, then defined again. */
#include <limits.h>
#include <string.h>

#define SL_STRING(x) SL_STRING_OF(x)
#define SL_STRING_OF(x) #x

int sl_decomp_unsigned_char_is_signed(void);
int sl_decomp_unsigned_char_version(void);
int sl_decomp_unsigned_char_greeting(void);

int sl_decomp_unsigned_char_is_signed(void) { return CHAR_MIN < 0; }
int sl_decomp_unsigned_char_version(void) { return VERSION; }
int sl_decomp_unsigned_char_greeting(void) { return strcmp(SL_STRING(GREETING), "hi there") == 0; }
