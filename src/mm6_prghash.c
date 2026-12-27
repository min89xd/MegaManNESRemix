/* The cartridge's checksum, in every save state. The engine works it out anew each time once a mod has touched the cartridge, and
 * the remix's has 14.8 MB: 20 to 30 ms, more than a frame, for every rewind snapshot (each fourth frame) and replay checkpoint.
 * The cartridge only changes through the calls below (cyc_mod_prg_data_rw's users here read it), so the sum is kept until one of
 * them runs. It is the same number: states made before still load. The linker puts these in the engine's way (--wrap, see
 * CMakeLists.txt); where it cannot, this file is not built and the engine's own is used. */
#include "cyc_mod.h"
#include "cyc_core.h"

uint32_t __real_cyc_prg_hash(void);
bool __real_cyc_mod_expand_prg(const uint8_t *data, size_t len);
bool __real_cyc_mod_apply_cart_payload(const uint8_t *payload, size_t size);
bool __real_cyc_mod_apply_cart_data_payload(const uint8_t *payload, size_t size);
bool __real_cyc_mod_apply_cart_payload_guarded(const uint8_t *expected, const uint8_t *payload, size_t size);

static uint32_t s_hash;
static size_t s_size;                                          /* 0: not known */

uint32_t __wrap_cyc_prg_hash(void)
{
    const size_t size = cyc_mod_prg_size();
    if (size == cyc_mod_prg_base_size()) { s_size = 0; return __real_cyc_prg_hash(); }   /* (not the remix's cartridge yet) */
    if (s_size != size) { s_hash = __real_cyc_prg_hash(); s_size = size; }
    return s_hash;
}
bool __wrap_cyc_mod_expand_prg(const uint8_t *data, size_t len) { s_size = 0; return __real_cyc_mod_expand_prg(data, len); }
bool __wrap_cyc_mod_apply_cart_payload(const uint8_t *payload, size_t size) { s_size = 0; return __real_cyc_mod_apply_cart_payload(payload, size); }
bool __wrap_cyc_mod_apply_cart_data_payload(const uint8_t *payload, size_t size) { s_size = 0; return __real_cyc_mod_apply_cart_data_payload(payload, size); }
bool __wrap_cyc_mod_apply_cart_payload_guarded(const uint8_t *expected, const uint8_t *payload, size_t size)
{
    s_size = 0;
    return __real_cyc_mod_apply_cart_payload_guarded(expected, payload, size);
}
