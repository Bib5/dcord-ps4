// SPDX-License-Identifier: AGPL-3.0-or-later
// OpenOrbis' own malloc, the very code that goes into the app, loaded here from its libc.a and used by several
// threads at once. As it is shipped it never locks (nobody tells it that there are threads), and the memory is
// soon damaged; with the counter that once.cpp sets, it holds. Built for x86_64: the Mac runs it with Rosetta.
// Usage: malloc_test malloc.lo expand_heap.lo __wait.lo libc.lo
#include <elf.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

enum { FILES = 8, SECTIONS = 64, THREADS = 8, HELD = 200, ROUNDS = 200000 };
static struct { char *file; char *at[SECTIONS]; } objects[FILES];
static int object_count;
enum { PART = 1 << 19 };
static char *memory, *code, *data; // apart: Rosetta translates code again whenever its page is written to

static void *sys_mmap(void *p, size_t n, int prot, int flags, int fd, off_t off) { (void)flags, (void)fd, (void)off; return mmap(p, n, prot, MAP_PRIVATE | MAP_ANON, -1, 0); }
static int sys_madvise(void *p, size_t n, int what) { (void)p, (void)n, (void)what; return 0; }
static void *sys_mremap(void *p, size_t a, size_t b, int f) { (void)p, (void)a, (void)b, (void)f; return MAP_FAILED; }
static const struct { const char *name; void *at; } outside[] = {
    {"___errno_location", __error}, {"__errno_location", __error}, {"__madvise", sys_madvise}, {"__mmap", sys_mmap}, {"mmap", sys_mmap},
    {"__munmap", munmap}, {"__mremap", sys_mremap}, {"memcpy", memcpy}, {"memset", memset}};

static char *symbol(const char *name)
{
    for (int o = 0; o < object_count; o++) {
        const Elf64_Ehdr *h = (void *)objects[o].file;
        const Elf64_Shdr *s = (void *)(objects[o].file + h->e_shoff);
        for (int i = 0; i < h->e_shnum; i++) {
            if (s[i].sh_type != SHT_SYMTAB) continue;
            const Elf64_Sym *y = (void *)(objects[o].file + s[i].sh_offset);
            for (size_t k = 0; k < s[i].sh_size / sizeof *y; k++)
                if (y[k].st_shndx && y[k].st_shndx < SECTIONS && ELF64_ST_BIND(y[k].st_info) != STB_LOCAL &&
                    !strcmp(objects[o].file + s[s[i].sh_link].sh_offset + y[k].st_name, name))
                    return objects[o].at[y[k].st_shndx] + y[k].st_value;
        }
    }
    for (size_t i = 0; i < sizeof outside / sizeof *outside; i++)
        if (!strcmp(outside[i].name, name)) { // a jump close enough for 32 bits
            unsigned char *jump = (unsigned char *)code;
            memcpy(jump, "\xff\x25\0\0\0\0", 6), memcpy(jump + 6, &outside[i].at, 8);
            return code += 16, (char *)jump;
        }
    fprintf(stderr, "nobody has %s\n", name), exit(2);
}
static void load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) fprintf(stderr, "cannot read %s\n", path), exit(2);
    char *file = calloc(1, 1 << 20);
    if (!fread(file, 1, 1 << 20, f)) exit(2);
    fclose(f);
    const Elf64_Ehdr *h = (void *)file;
    const Elf64_Shdr *s = (void *)(file + h->e_shoff);
    objects[object_count].file = file;
    for (int i = 0; i < h->e_shnum && i < SECTIONS; i++) {
        if (!(s[i].sh_flags & SHF_ALLOC)) continue;
        char **to = s[i].sh_flags & SHF_EXECINSTR ? &code : &data;
        *to = (char *)(((uintptr_t)*to + 63) & ~63ul);
        if (s[i].sh_type != SHT_NOBITS) memcpy(*to, file + s[i].sh_offset, s[i].sh_size);
        objects[object_count].at[i] = *to, *to += s[i].sh_size;
    }
    object_count++;
}
static void relocate(void)
{
    for (int o = 0; o < object_count; o++) {
        const char *file = objects[o].file;
        const Elf64_Ehdr *h = (void *)file;
        const Elf64_Shdr *s = (void *)(file + h->e_shoff);
        for (int i = 0; i < h->e_shnum; i++) {
            if (s[i].sh_type != SHT_RELA || !objects[o].at[s[i].sh_info]) continue;
            const Elf64_Rela *r = (void *)(file + s[i].sh_offset);
            const Elf64_Sym *y = (void *)(file + s[s[i].sh_link].sh_offset);
            const char *names = file + s[s[s[i].sh_link].sh_link].sh_offset;
            for (size_t k = 0; k < s[i].sh_size / sizeof *r; k++) {
                const Elf64_Sym *to = &y[ELF64_R_SYM(r[k].r_info)];
                char *where = objects[o].at[s[i].sh_info] + r[k].r_offset;
                char *target = to->st_shndx ? objects[o].at[to->st_shndx] + to->st_value : symbol(names + to->st_name);
                const uint32_t type = ELF64_R_TYPE(r[k].r_info);
                if (type != R_X86_64_PC32 && type != R_X86_64_PLT32) fprintf(stderr, "relocation %u\n", type), exit(2);
                const int32_t v = (int32_t)(target + r[k].r_addend - where);
                memcpy(where, &v, 4);
            }
        }
    }
}

static void *(*their_malloc)(size_t);
static void (*their_free)(void *);
static void damaged(int number) { _exit(number == SIGALRM ? 6 : 3); }
static void *use(void *arg)
{
    uint32_t seed = (uint32_t)(uintptr_t)arg * 7919 + 1;
    struct { unsigned char *p; size_t n; } held[HELD] = {{0}};
    for (int i = 0; i < ROUNDS; i++) {
        seed = seed * 1103515245 + 12345;
        const int k = (seed >> 8) % HELD;
        if (held[k].p) {
            for (size_t j = 0; j < held[k].n; j++)
                if (held[k].p[j] != (unsigned char)k + (unsigned char)(uintptr_t)arg) _exit(4); // someone else wrote here
            their_free(held[k].p);
        }
        held[k].n = 8 + (seed >> 16) % 600;
        if (!(held[k].p = their_malloc(held[k].n))) _exit(5);
        memset(held[k].p, (unsigned char)k + (unsigned char)(uintptr_t)arg, held[k].n);
    }
    return NULL;
}
static int run(int counter) // in a process of its own: how it ended
{
    const pid_t child = fork();
    if (child == 0) {
        signal(SIGSEGV, damaged), signal(SIGBUS, damaged), signal(SIGILL, damaged), signal(SIGTRAP, damaged), signal(SIGALRM, damaged);
        alarm(20);
        ((int *)symbol("__libc"))[3] = counter; // can_do_threads, threaded, secure, threads_minus_1
        their_malloc = (void *(*)(size_t))symbol("malloc"), their_free = (void (*)(void *))symbol("free");
        pthread_t t[THREADS];
        for (uintptr_t i = 0; i < THREADS; i++) pthread_create(&t[i], NULL, use, (void *)(i + 1));
        for (int i = 0; i < THREADS; i++) pthread_join(t[i], NULL);
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 100 + WTERMSIG(status);
}

int main(int argc, char **argv)
{
    memory = mmap(NULL, 2 * PART, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (memory == MAP_FAILED) return perror("mmap"), 2;
    code = memory, data = memory + PART;
    for (int i = 1; i < argc && object_count < FILES; i++) load(argv[i]);
    relocate();
    if (mprotect(memory, PART, PROT_READ | PROT_EXEC)) return perror("mprotect"), 2;
    const int shipped = run(0), counted = run(1); // 3: crashed, 4: another thread wrote in our block, 6: too slow
    printf("     as it is shipped: %s (%d)\n", shipped ? "damaged" : "whole this time", shipped);
    printf("%s with the counter set, %d threads and %d blocks each leave it whole (%d)\n", counted ? "FAIL" : "OK  ", THREADS, ROUNDS, counted);
    return counted != 0;
}
