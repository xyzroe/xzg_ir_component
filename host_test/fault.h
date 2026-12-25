#pragma once
// Included in front of ir_store.c: every step that changes the flash can be the last one (power cut) or fail (full)
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>
size_t t_fwrite(const void *p, size_t s, size_t n, FILE *f);
int t_fsync(int fd);
int t_rename(const char *a, const char *b);
int t_unlink(const char *p);
int t_mkdir(const char *p, mode_t m);
#define fwrite t_fwrite
#define fsync t_fsync
#define rename t_rename
#define unlink t_unlink
#define mkdir t_mkdir
