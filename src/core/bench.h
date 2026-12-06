/* Headless CPU benchmarks (terrain generation, meshing, physics). */
#ifndef HM_BENCH_H
#define HM_BENCH_H

#include <stdint.h>

/* Prints timings to stdout; returns the process exit code (0). */
int bench_run(uint32_t seed);

#endif
