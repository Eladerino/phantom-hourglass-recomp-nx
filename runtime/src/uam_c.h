/* C view of the vendored uam (runtime/third_party/uam, uam_api.h): GLSL in, DKSH out. One thread only, with
 * a large stack (8 MB): deko_renderer.cpp's compile worker. (Vendored from mkdd-nx switch/uam_c.h;
 * only this header comment changed for the fork's paths.) */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
void uamc_init(void);
/* Compiles one stage (fragment or vertex). On success *dksh is a malloc'd DKSH file of *size bytes.
 * log (may be NULL) receives uam's messages, truncated to logn. */
bool uamc_compile(bool fragment, const char *glsl, uint8_t **dksh, size_t *size, char *log, size_t logn);
#ifdef __cplusplus
}
#endif
