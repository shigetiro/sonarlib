/* Built with -char unsigned, then -char signed: the last one wins. */
#include <limits.h>

int sl_decomp_signed_char_is_signed(void);
int sl_decomp_signed_char_version(void);
int sl_decomp_signed_char_must_match(void);

int sl_decomp_signed_char_is_signed(void) { return CHAR_MIN < 0; }
int sl_decomp_signed_char_version(void) { return VERSION; }

#ifdef MUST_MATCH
int sl_decomp_signed_char_must_match(void) { return 1; }
#else
int sl_decomp_signed_char_must_match(void) { return 0; }
#endif
