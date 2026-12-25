/* w64/dxbc.c */
#pragma once
#include <stddef.h>
/* Metal source and bindings (JSON) of a Direct3D 11 shader, both to be freed. 0: not converted, and why says the reason.
   With a geometry shader gs that only names a slice, code is a vertex shader and becomes the form gs needs. Such a geometry
   shader by itself has no source: *metal is 0. */
int daisy_dxbc(const void *code, size_t n, const char *name, const void *gs, size_t gn, char **metal, char **bind, char *why, size_t room);
