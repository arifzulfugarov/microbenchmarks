#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
  #include <windows.h>
  static uint64_t now_ns(void) {
    LARGE_INTEGER freq, t;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (uint64_t)((1e9 * (double)t.QuadPart) / (double)freq.QuadPart);
  }
#else
  #include <time.h>
  static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
  }
#endif

// Prevent compiler from optimizing away results
static volatile uint64_t sink_u64;

static void warmup_touch(int *a, size_t n) {
  for (size_t i = 0; i < n; i += 64/sizeof(int)) a[i] += 1;
}

static double bench_sequential(int *a, size_t n, int rounds) {
  uint64_t t0 = now_ns();
  uint64_t sum = 0;
  for (int r = 0; r < rounds; r++) {
    for (size_t i = 0; i < n; i++) sum += (uint32_t)a[i];
  }
  uint64_t t1 = now_ns();
  sink_u64 = sum;
  return (double)(t1 - t0);
}

static double bench_stride(int *a, size_t n, size_t stride, int rounds) {
  uint64_t t0 = now_ns();
  uint64_t sum = 0;
  for (int r = 0; r < rounds; r++) {
    for (size_t i = 0; i < n; i += stride) sum += (uint32_t)a[i];
  }
  uint64_t t1 = now_ns();
  sink_u64 = sum;
  return (double)(t1 - t0);
}

// Build a random cycle so each access depends on previous => latency benchmark
static void build_pointer_chase(uint32_t *next, size_t n) {
  for (size_t i = 0; i < n; i++) next[i] = (uint32_t)i;
  // Fisher-Yates shuffle
  for (size_t i = n - 1; i > 0; i--) {
    size_t j = (size_t)rand() % (i + 1);
    uint32_t tmp = next[i];
    next[i] = next[j];
    next[j] = tmp;
  }
  // Convert permutation into a single cycle: next[p[i]] = p[i+1]
  // After shuffle, interpret next[] as "p"
  uint32_t first = next[0];
  for (size_t i = 0; i + 1 < n; i++) next[next[i]] = next[i + 1];
  next[next[n - 1]] = first;
}

static double bench_pointer_chase(uint32_t *next, size_t n, uint64_t steps) {
  uint64_t t0 = now_ns();
  uint32_t idx = next[0];
  for (uint64_t i = 0; i < steps; i++) {
    idx = next[idx]; // dependent load
  }
  uint64_t t1 = now_ns();
  sink_u64 = idx;
  return (double)(t1 - t0);
}

int main(int argc, char **argv) {
  // Size in MB (default 64MB)
  size_t mb = (argc > 1) ? (size_t)atol(argv[1]) : 64;
  size_t bytes = mb * 1024ull * 1024ull;
  size_t n_int = bytes / sizeof(int);

  // Allocate aligned-ish memory
  int *a = (int*)malloc(n_int * sizeof(int));
  if (!a) { fprintf(stderr, "malloc failed\n"); return 1; }

  for (size_t i = 0; i < n_int; i++) a[i] = (int)(i * 2654435761u);

  warmup_touch(a, n_int);

  // Sequential: choose rounds so runtime is meaningful
  int rounds = 8;
  double ns_seq = bench_sequential(a, n_int, rounds);
  double bytes_seq = (double)n_int * sizeof(int) * rounds;
  printf("Sequential:  %.2f ms,  %.2f GB/s\n",
         ns_seq / 1e6, (bytes_seq / (ns_seq / 1e9)) / 1e9);

  // Stride benchmarks (stride in elements)
  size_t strides[] = {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
  printf("\nStride (elements):\n");
  for (size_t k = 0; k < sizeof(strides)/sizeof(strides[0]); k++) {
    size_t s = strides[k];
    // Keep total work roughly comparable by adjusting rounds
    int r = (int)(rounds * (s));
    double ns = bench_stride(a, n_int, s, r);
    double accesses = (double)((n_int + s - 1) / s) * r;
    double ns_per = ns / accesses;
    printf("  stride=%4zu -> %.2f ns/access\n", s, ns_per);
  }

  // Pointer chasing
  size_t n_u32 = bytes / sizeof(uint32_t);
  uint32_t *next = (uint32_t*)malloc(n_u32 * sizeof(uint32_t));
  if (!next) { fprintf(stderr, "malloc failed\n"); return 1; }

  srand(12345);
  build_pointer_chase(next, n_u32);

  // steps: large enough for stable average
  uint64_t steps = (uint64_t)n_u32 * 32ull;
  double ns_pc = bench_pointer_chase(next, n_u32, steps);
  double ns_per_step = ns_pc / (double)steps;
  printf("\nPointer-chase: %.2f ns/step (latency-ish)\n", ns_per_step);

  free(next);
  free(a);
  return 0;
}
