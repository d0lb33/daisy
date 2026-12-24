/* Large game files that stay inside the game zip (ios/zip_stream.m). Each has a placeholder on disk: an empty file of the
 * right size, so listing, renaming and deleting need nothing special. Only its contents come from the zip.
 *
 * Include this after the system headers in a file that opens files for the game. Its calls then read either kind. Code
 * that hands a path to a system framework calls daisy_zip_unpack first: the placeholder itself reads as zeros. */
#pragma once
#include <copyfile.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef DAISY_ZIP
int daisy_zip_open(const char *path, int flags, ...);   /* opening for writing puts the real file on disk first */
FILE *daisy_zip_fopen(const char *path, const char *mode);
FILE *daisy_zip_fdopen(int fd, const char *mode);
ssize_t daisy_zip_read(int fd, void *to, size_t n);
ssize_t daisy_zip_pread(int fd, void *to, size_t n, off_t at);
off_t daisy_zip_lseek(int fd, off_t at, int from);
int daisy_zip_dup(int fd);                              /* shares its position, as dup does */
int daisy_zip_dup2(int fd, int to);
int daisy_zip_close(int fd);
int daisy_zip_map(int fd);                              /* a descriptor to mmap: a file the game maps is unpacked */
int daisy_zip_copy(const char *from, const char *to, copyfile_state_t state, copyfile_flags_t flags);
int daisy_zip_unpack(const char *path);                 /* 0 once path holds its contents; an ordinary file already does */
#ifndef DAISY_ZIP_PLAIN
#define open(...) daisy_zip_open(__VA_ARGS__)
#define fopen(path, mode) daisy_zip_fopen(path, mode)
#define fdopen(fd, mode) daisy_zip_fdopen(fd, mode)
#define read(fd, to, n) daisy_zip_read(fd, to, n)
#define pread(fd, to, n, at) daisy_zip_pread(fd, to, n, at)
#define lseek(fd, at, from) daisy_zip_lseek(fd, at, from)
#define dup(fd) daisy_zip_dup(fd)
#define dup2(fd, to) daisy_zip_dup2(fd, to)
#define close(fd) daisy_zip_close(fd)
#define copyfile(from, to, state, flags) daisy_zip_copy(from, to, state, flags)
#endif
#else
#define daisy_zip_map(fd) dup(fd)
#define daisy_zip_unpack(path) 0
#endif
