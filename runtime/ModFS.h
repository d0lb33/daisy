/* Shared by the PE32 and PE32+ path translators and their FindFirst/Next handles. */
#pragma once
#include <dirent.h>
#include <sys/stat.h>
#ifdef DAISY_MODS
typedef struct DaisyModDir DaisyModDir;
char *daisy_mod_path(const char *path); /* owned, NULL for the ordinary host path */
DaisyModDir *daisy_mod_open(const char *dir);
struct dirent *daisy_mod_next(DaisyModDir *dir);
void daisy_mod_close(DaisyModDir *dir);
int daisy_mod_stat(const char *path, struct stat *st);
#else
typedef DIR DaisyModDir;
#define daisy_mod_open opendir
#define daisy_mod_next readdir
#define daisy_mod_close closedir
#define daisy_mod_stat stat
#endif
