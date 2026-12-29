/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 */
/* CPU-only. Report useful bytes. No assumption about write allocation or DRAM.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <emmintrin.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static long long ns(clockid_t c) {
  struct timespec t;
  assert(!clock_gettime(c, &t));
  return t.tv_sec * 1000000000LL + t.tv_nsec;
}
static void *(*volatile copyblock)(void *, const void *, size_t) = memcpy;
static void *(*volatile setblock)(void *, int, size_t) = memset;
static unsigned char *p;
static size_t bytes;
enum mode { IDLE, READ, WRITE, COPY };
static __attribute__((noinline)) uint32_t work(enum mode op, unsigned pass) {
  if (op == READ) {
    const __m128i *v = (const __m128i *)p;
    __m128i a = _mm_setzero_si128(), b = a, c = a, d = a;
    for (size_t i = 0; i < bytes / 16; i += 4) {
      a = _mm_add_epi32(a, _mm_load_si128(v + i));
      b = _mm_add_epi32(b, _mm_load_si128(v + i + 1));
      c = _mm_add_epi32(c, _mm_load_si128(v + i + 2));
      d = _mm_add_epi32(d, _mm_load_si128(v + i + 3));
    }
    uint32_t values[4];
    _mm_storeu_si128((__m128i *)values,
                     _mm_add_epi32(_mm_add_epi32(a, b), _mm_add_epi32(c, d)));
    return values[0] + values[1] + values[2] + values[3];
  }
  size_t end = op == COPY ? bytes / 2 : bytes;
  for (size_t i = 0; i < end; i += 4096) {
    if (op == COPY)
      copyblock(p + i + end, p + i, 4096);
    else
      setblock(p + i, pass & 255, 4096);
  }
  return 0;
}
int main(int argc, char **argv) {
  assert(argc == 8 && !strcmp(argv[1], "window"));
  const char *name = argv[4];
  enum mode op = !strcmp(name, "read")    ? READ
                 : !strcmp(name, "write") ? WRITE
                 : !strcmp(name, "copy")  ? COPY
                                          : IDLE;
  unsigned kb = atoi(argv[5]), ms = atoi(argv[6]);
  assert(ms >= 2000 && ms <= 10000);
  assert((op == IDLE && !kb && !strcmp(name, "idle")) ||
         (op != IDLE && (kb == 8 || kb == 256 || kb == 16384 || kb == 32768)));
  bytes = kb * 1024u;
  uint32_t expect = 0;
  if (op != IDLE) {
    void *a = NULL;
    assert(!posix_memalign(&a, 4096, bytes));
    p = a;
    for (size_t i = 0; i < bytes / 4; i++) {
      uint32_t x = i * 179u + (i >> 4) + 71u;
      memcpy(p + 4 * i, &x, 4);
      expect += x;
    }
    if (op == COPY)
      memset(p + bytes / 2, 0, bytes / 2);
    work(op, 0);
  } else {
    struct timespec ts = {0, 350000000};
    assert(!nanosleep(&ts, NULL));
  }
  unsigned count = 0;
  uint32_t check = 0;
  long long cpu = ns(CLOCK_PROCESS_CPUTIME_ID), start = ns(CLOCK_MONOTONIC);
  if (op == IDLE) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    assert(!nanosleep(&ts, NULL));
    count = 1;
  } else
    do {
      check += work(op, ++count);
    } while (ns(CLOCK_MONOTONIC) - start < ms * 1000000LL);
  long long end = ns(CLOCK_MONOTONIC);
  cpu = ns(CLOCK_PROCESS_CPUTIME_ID) - cpu;
  if (op == READ)
    assert(check == expect * count);
  if (op == WRITE)
    for (size_t i = 0; i < bytes; i++)
      assert(p[i] == (count & 255));
  if (op == COPY)
    assert(!memcmp(p, p + bytes / 2, bytes / 2));
  unsigned long long total =
      (unsigned long long)count * (op == COPY ? bytes / 2 : bytes);
  printf("{\"t0\":%lld,\"t1\":%lld,\"passes\":%u,\"ms\":%.6f,\"cpu_ms\":%.6f,"
         "\"useful_bytes\":%llu,\"MB_s\":%.6f}\n",
         start, end, count, (end - start) / 1e6, cpu / 1e6, total,
         total * 1000.0 / (end - start));
  free(p);
  return 0;
}
